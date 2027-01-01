#include "codex.h"

#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <fts.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { ID_MAX = 80, FILE_BUCKETS = 256, TEXT_CAP = 16384, MAX_STRING = 256, NESTED_CAP = 4096 };
enum state { IDLE, RUNNING, WAITING, DONE, ERROR, CANCEL };

struct question {
    struct question *next;
    bool async, single;
    uint64_t remaining;
    char call[ID_MAX + 1];
};

struct session {
    struct session *next;
    const struct rollout *owner;
    char id[ID_MAX + 1], turn[ID_MAX + 1];
    struct question *pending;
    uint64_t timestamp;
    enum state state, sent;
    bool dirty, plan_mode, cli;
};

struct rollout {
    struct rollout *next;
    struct session *session;
    dev_t dev;
    ino_t ino;
    time_t born;
    long born_nsec;
    off_t offset;
    bool baseline, ignored, skip_line, require_timestamp;
    bool independent, recovering, partial_at_start, cli, tui;
};

// FSEvents can defer an append notification until the writer closes its fd.
// Keep a bounded set of direct write watches for the most recent rollouts.
enum { WRITE_WATCHES = 64 };
struct write_watch {
    char *path;
    struct timespec modified;
    struct rollout *file;
    dispatch_source_t source;
};

struct watcher {
    struct write_watch writes[WRITE_WATCHES];
    char *root;
    int fd;
    struct timespec started;
    uint64_t timestamp;
    struct rollout *files[FILE_BUCKETS];
    struct session *sessions;
    FSEventStreamRef stream;
    dispatch_queue_t queue;
    dispatch_source_t retry;
    bool suspended;
    codex_replay_fn replay;
};

static struct watcher watch;

struct span { const char *begin, *end; };

static const char *skip_space(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *skip_string(const char *p, const char *end)
{
    for (p++; p < end; p++) {
        if (*p == '"') return p + 1;
        if (*p == '\\' && ++p == end) break;
    }
    return NULL;
}

/* Skip nested values without mistaking their keys for surrounding fields. */
static const char *skip_value(const char *p, const char *end)
{
    char closers[64];
    size_t depth = 0;

    if (p == end) return NULL;
    if (*p == '"') return skip_string(p, end);
    if (*p != '{' && *p != '[') {
        const char *begin = p;
        while (p < end && !strchr(",}] \t\r", *p)) p++;
        return p == begin ? NULL : p;
    }
    while (p < end) {
        switch (*p) {
        case '{': case '[':
            if (depth == sizeof closers) return NULL;
            closers[depth++] = *p++ == '{' ? '}' : ']';
            break;
        case '}': case ']':
            if (closers[--depth] != *p++) return NULL;
            if (!depth) return p;
            break;
        case '"':
            p = skip_string(p, end);
            if (!p) return NULL;
            break;
        default:
            p++;
        }
    }
    return NULL;
}

static bool literal(struct span value, const char *word)
{
    return value.begin && (size_t)(value.end - value.begin) == strlen(word) &&
           !memcmp(value.begin, word, strlen(word));
}

static bool string_is(struct span value, const char *word)
{
    size_t length = strlen(word);
    return value.begin && (size_t)(value.end - value.begin) == length + 2 &&
           *value.begin == '"' && value.end[-1] == '"' &&
           !memcmp(value.begin + 1, word, length);
}

static struct span member(struct span object, const char *key)
{
    const char *p = object.begin;
    if (!p || p == object.end || *p != '{') return (struct span){0};

    for (p++; (p = skip_space(p, object.end)) < object.end && *p == '"'; p++) {
        const char *key_end = skip_string(p, object.end);
        if (!key_end) break;
        bool matches = string_is((struct span){p, key_end}, key);
        p = skip_space(key_end, object.end);
        if (p == object.end || *p++ != ':') break;
        p = skip_space(p, object.end);
        const char *end = skip_value(p, object.end);
        if (!end) break;
        if (matches) return (struct span){p, end};
        p = skip_space(end, object.end);
        if (p == object.end || *p != ',') break;
    }
    return (struct span){0};
}

static bool read_id(struct span value, char id[ID_MAX + 1])
{
    id[0] = '\0';
    if (!value.begin || *value.begin != '"' || value.end[-1] != '"') return false;
    size_t length = (size_t)(value.end - value.begin) - 2;
    if (!length || length > ID_MAX) return false;
    for (const char *p = value.begin + 1; p < value.end - 1; p++) {
        char c = *p;
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '-' && c != '_' && c != '.') return false;
    }
    memcpy(id, value.begin + 1, length);
    id[length] = '\0';
    return true;
}

/* Pack UTC digits (including milliseconds) into a sortable integer. */
static uint64_t timestamp(const char *p, size_t len)
{
    if (len < 20 || p[len - 1] != 'Z') return 0;

    uint64_t result = 0;
    for (size_t i = 0; i < 19; i++) {
        char separator = i == 4 || i == 7 ? '-' : i == 10 ? 'T' :
                         i == 13 || i == 16 ? ':' : '\0';
        if (separator) {
            if (p[i] != separator) return 0;
        } else {
            if (p[i] < '0' || p[i] > '9') return 0;
            result = result * 10 + (uint64_t)(p[i] - '0');
        }
    }
    if (len == 20) return result * 1000;
    if (p[19] != '.') return 0;
    for (size_t i = 20; i < 23; i++) {
        result *= 10;
        if (i >= len - 1) continue;
        if (p[i] < '0' || p[i] > '9') return 0;
        result += (uint64_t)(p[i] - '0');
    }
    return result;
}

static bool older(struct timespec time, struct timespec reference)
{
    return time.tv_sec < reference.tv_sec ||
           (time.tv_sec == reference.tv_sec && time.tv_nsec < reference.tv_nsec);
}

static struct session *session_for(const char *id)
{
    for (struct session *s = watch.sessions; s; s = s->next)
        if (!strcmp(s->id, id)) return s;

    struct session *s = calloc(1, sizeof *s);
    if (s) {
        strcpy(s->id, id);
        s->next = watch.sessions;
        watch.sessions = s;
    }
    return s;
}

static void metadata(struct rollout *file, struct span type, struct span payload)
{
    char id[ID_MAX + 1];
    struct span originator = member(payload, "originator");
    struct span source = member(payload, "source");
    struct span thread_source = member(payload, "thread_source");
    // Current TUI logs can report the same "vscode" source as Desktop.
    // Legacy Rust clients used one originator for several front ends.
    file->tui = string_is(originator, "codex-tui");
    file->cli = file->tui || string_is(originator, "codex_exec") ||
        (string_is(originator, "codex_cli_rs") &&
         (string_is(source, "cli") || string_is(source, "exec")));
    // An independent desktop thread may have a parent turn. Internal workers
    // still use a structured source or a separate thread_source and stay out.
    file->independent = string_is(thread_source, "agent_created_thread");
    if (!string_is(type, "session_meta") || (!file->cli && !string_is(originator, "Codex Desktop")) ||
        (source.begin && *source.begin == '{') ||
        (thread_source.begin && !literal(thread_source, "null") &&
         !string_is(thread_source, "user") && !file->independent) ||
        !read_id(member(payload, "id"), id)) {
        file->ignored = true;
        return;
    }
    file->session = session_for(id);
}

static void flush(void *unused);

static void set_state(struct session *s, enum state state)
{
    if (s->state == state && s->state <= WAITING) return;
    s->state = state;
    s->dirty = true;
}

static void clear_questions(struct session *s)
{
    while (s->pending) {
        struct question *q = s->pending;
        s->pending = q->next;
        free(q);
    }
}

static void ask(struct session *s, const char *call, bool async, uint64_t remaining)
{
    for (struct question *q = s->pending; q; q = q->next)
        if (!strcmp(q->call, call)) return;
    struct question *q = malloc(sizeof *q);
    if (!q) return;
    *q = (struct question){.next = s->pending, .async = async, .remaining = remaining,
                           .single = remaining == 1};
    strcpy(q->call, call);
    s->pending = q;
    set_state(s, WAITING);
}

static void answer(struct session *s, const char *call, bool async, uint64_t answered)
{
    for (struct question **link = &s->pending; *link; link = &(*link)->next) {
        struct question *q = *link;
        if (q->async != async || strcmp(q->call, call)) continue;
        q->remaining &= ~answered;
        if (q->remaining) return;
        *link = q->next;
        free(q);
        if (!s->pending) set_state(s, RUNNING);
        return;
    }
}

#define QUESTIONS_PREFIX "\"{\\\"questions\\\""
#define REPLY_TAG "<send_user_message_question_reply>"

// Message text contains another JSON string: questionItemId -> [tool, call_id, index].
static struct span unquote(struct span string, char *out, size_t cap)
{
    if (!string.begin || *string.begin != '"') return (struct span){0};
    char *dst = out;
    for (const char *p = string.begin + 1; p < string.end - 1 && dst < out + cap; p++) {
        if (*p != '\\') { *dst++ = *p; continue; }
        if (++p >= string.end - 1) break;
        if (*p == 'n' || *p == 'r' || *p == 't') *dst++ = ' ';
        else if (*p == '"' || *p == '\\' || *p == '/') *dst++ = *p;
        else break;
    }
    return (struct span){out, dst};
}

// TUI can send a separate user message per question, in any order.
// Fall back to matching the call alone when the list is unavailable.
static uint64_t question_mask(struct span args)
{
    char body[NESTED_CAP];
    if (args.begin && *args.begin == '"') args = unquote(args, body, sizeof body);
    struct span list = member(args, "questions");
    if (!list.begin || *list.begin != '[') return 0;
    uint64_t mask = 0;
    const char *p = skip_space(list.begin + 1, list.end);
    while (p < list.end && *p == '{') {
        if (mask == UINT64_MAX) return 0;
        const char *end = skip_value(p, list.end);
        if (!end) return 0;
        mask = (mask << 1) | 1;
        p = skip_space(end, list.end);
        if (p == list.end || *p != ',') break;
        p = skip_space(p + 1, list.end);
    }
    return p < list.end && *p == ']' ? mask : 0;
}

static bool reply_call(struct span item, char call[ID_MAX + 1], uint64_t *bit)
{
    char tuple[MAX_STRING];
    struct span id = unquote(member(item, "questionItemId"), tuple, sizeof tuple);
    if (!id.begin || id.begin == id.end || *id.begin != '[') return false;
    const char *p = skip_space(id.begin + 1, id.end);
    const char *end = skip_value(p, id.end);
    if (!end || !string_is((struct span){p, end}, "request_user_input_async")) return false;
    p = skip_space(end, id.end);
    if (p == id.end || *p++ != ',') return false;
    p = skip_space(p, id.end);
    end = skip_value(p, id.end);
    if (!end || !read_id((struct span){p, end}, call)) return false;
    p = skip_space(end, id.end);
    if (p == id.end || *p++ != ',') return false;
    p = skip_space(p, id.end);
    if (p == id.end || *p < '0' || *p > '9') return false;
    unsigned index = 0;
    while (p < id.end && *p >= '0' && *p <= '9') {
        index = index * 10 + (*p++ - '0');
        if (index >= 64) return false;
    }
    *bit = UINT64_C(1) << index;
    p = skip_space(p, id.end);
    return p < id.end && *p++ == ']' && skip_space(p, id.end) == id.end;
}

static void receive_text(struct session *s, struct span text)
{
    if (!text.begin || text.end - text.begin < (ptrdiff_t)sizeof REPLY_TAG ||
        memcmp(text.begin, "\"" REPLY_TAG, sizeof REPLY_TAG)) return;
    char body[NESTED_CAP];
    struct span msg = unquote(text, body, sizeof body);
    const char *p = skip_space(msg.begin + sizeof REPLY_TAG - 1, msg.end);
    if (p == msg.end || *p++ != '[') return;
    while ((p = skip_space(p, msg.end)) < msg.end && *p == '{') {
        char call[ID_MAX + 1];
        uint64_t bit;
        if (reply_call((struct span){p, msg.end}, call, &bit)) answer(s, call, true, bit);
        if (!s->pending || !s->cli) break;
        const char *end = skip_value(p, msg.end);
        if (!end) break;
        p = skip_space(end, msg.end);
        if (p == msg.end || *p++ != ',') break;
    }
}

static void receive_replies(struct session *s, struct span content)
{
    if (!content.begin || *content.begin != '[') return;
    const char *p = content.begin + 1;
    while ((p = skip_space(p, content.end)) < content.end && *p == '{') {
        const char *end = skip_value(p, content.end);
        if (!end) return;
        struct span part = {p, end};
        if (string_is(member(part, "type"), "input_text"))
            receive_text(s, member(part, "text"));
        p = skip_space(end, content.end);
        if (p == content.end || *p++ != ',') return;
    }
}

static struct span only_item(struct span list)
{
    if (!list.begin || *list.begin != '[') return (struct span){0};
    const char *p = skip_space(list.begin + 1, list.end);
    const char *end = skip_value(p, list.end);
    if (!end || skip_space(end, list.end) != list.end - 1) return (struct span){0};
    return (struct span){p, end};
}

// Skipping a TUI prompt may leave only a normal user message, without a
// questionItemId. Infer dismissal only for one originally single-question
// call. Never treat an unmatched structured reply as free text.
static bool tui_followup(const struct session *s, struct span payload)
{
    const struct question *q = s->pending;
    if (!s->owner || !s->owner->tui || !s->turn[0] || q->next || !q->async || !q->single)
        return false;
    struct span meta = member(payload, "internal_chat_message_metadata_passthrough");
    if (!string_is(member(meta, "turn_id"), s->turn) ||
        !string_is(only_item(member(meta, "content_item_kinds")), "user.text")) return false;
    struct span part = only_item(member(payload, "content"));
    struct span text = member(part, "text");
    if (!string_is(member(part, "type"), "input_text") || !text.begin || *text.begin != '"')
        return false;
    const char *p = skip_space(text.begin + 1, text.end - 1);
    return p < text.end - 1 && *p != '<';
}

static void response(struct session *s, struct span payload, struct span kind)
{
    if (string_is(kind, "message")) {
        if (s->pending && string_is(member(payload, "role"), "user")) {
            if (tui_followup(s, payload)) answer(s, s->pending->call, true, UINT64_MAX);
            else receive_replies(s, member(payload, "content"));
        }
        return;
    }
    char call[ID_MAX + 1];
    if (!read_id(member(payload, "call_id"), call)) return;
    if (string_is(kind, "function_call_output")) {
        // Async output is a delivery receipt. Only explicit rejection clears it.
        answer(s, call, false, UINT64_MAX);
        if (s->pending) {
            char buffer[MAX_STRING];
            struct span output = member(payload, "output");
            if (output.begin && *output.begin == '"') output = unquote(output, buffer, sizeof buffer);
            if (literal(member(output, "accepted"), "false")) answer(s, call, true, UINT64_MAX);
        }
        return;
    }
    if (!string_is(kind, "function_call")) return;
    struct span ns = member(payload, "namespace");
    if (ns.begin && !literal(ns, "null") && !string_is(ns, "message_user") &&
        !string_is(ns, "functions")) return;
    struct span name = member(payload, "name");
    if (string_is(name, "request_user_input_async")) {
        if (!string_is(member(payload, "status"), "failed"))
            ask(s, call, true, s->cli ? question_mask(member(payload, "arguments")) : 0);
    } else if (s->plan_mode && string_is(name, "request_user_input")) ask(s, call, false, 0);
}

static void consume_line(struct rollout *file, const char *line, size_t len, bool header)
{
    const char *end = line + len;
    line = skip_space(line, end);
    if (line == end || *line != '{') return;
    const char *value_end = skip_value(line, end);
    if (!value_end || skip_space(value_end, end) != end) return;

    struct span object = {line, value_end};
    struct span type = member(object, "type");
    struct span payload = member(object, "payload");
    if (header) {
        metadata(file, type, payload);
        return;
    }

    struct session *s = file->session;
    if (!s) return;

    struct span at = member(object, "timestamp");
    uint64_t stamp = at.begin && *at.begin == '"' ?
        timestamp(at.begin + 1, (size_t)(at.end - at.begin) - 2) : 0;
    if ((!stamp && file->require_timestamp) || (stamp && stamp < s->timestamp) ||
        (!file->recovering && !file->partial_at_start && stamp && stamp < watch.timestamp)) return;

    struct span kind = member(payload, "type");
    if (string_is(type, "response_item")) {
        // A fresh async question can precede the first item_completed after startup.
        if (!file->recovering && s->state == IDLE && stamp && string_is(kind, "function_call")) {
            s->cli = file->cli;
            response(s, payload, kind);
            if (s->pending) {
                s->turn[0] = 0;
                s->owner = file;
                s->timestamp = stamp;
            }
        } else if (s->owner == file && (s->state == RUNNING || s->state == WAITING)) {
            response(s, payload, kind);
        }
        return;
    }

    if (!string_is(type, "event_msg")) return;
    char turn[ID_MAX + 1], root[ID_MAX + 1];
    read_id(member(payload, "turn_id"), turn);
    struct span thread = member(payload, "thread_id");
    if (thread.begin && !literal(thread, "null") && !string_is(thread, s->id)) return;
    // A cross-thread handoff starts a real turn in the receiving desktop thread.
    // Later records may omit its trigger but retain the sender's root ID.
    struct span attribution = member(payload, "turn_attribution");
    bool handoff = string_is(member(attribution, "turn_trigger"), "app_tool_send_message");
    bool current = *turn && s->owner == file && !strcmp(turn, s->turn);
    if (!file->independent && !handoff && !current) {
        if (read_id(member(payload, "root_turn_id"), root)) {
            if (*turn && strcmp(turn, root)) return;
            if (!*turn) strcpy(turn, root);
        }
        struct span parent = member(attribution, "parent_turn_id");
        if (parent.begin && !literal(parent, "null")) return;
    }

    // A fresh item can resume an active session. Historical items alone
    // cannot establish a live task when restoring the startup snapshot.
    bool resumed = !file->recovering && s->state == IDLE && *turn && stamp &&
        string_is(kind, "item_completed") && string_is(thread, s->id);
    if (resumed || string_is(kind, "task_started")) {
        if (*turn && !strcmp(s->turn, turn)) return;
        // Preserve a just-finished turn if the same write starts another.
        if (!file->recovering && s->dirty && s->state >= DONE) flush(NULL);
        s->sent = IDLE;
        s->dirty = true;
        s->owner = file;
        s->cli = file->cli;
        strcpy(s->turn, turn);
        clear_questions(s);
        s->plan_mode = string_is(member(payload, "collaboration_mode_kind"), "plan");
        if (stamp) s->timestamp = stamp;
        set_state(s, RUNNING);
        return;
    }

    if (s->state == RUNNING || s->state == WAITING) {
        if (*turn && *s->turn && strcmp(turn, s->turn)) return;
        if (!*turn && s->owner != file) return;
    }

    enum state next;
    struct span error = member(payload, "error");
    if (string_is(kind, "task_complete")) {
        next = error.begin && *error.begin == '{' ? ERROR : DONE;
    } else if (string_is(kind, "turn_aborted")) {
        struct span reason = member(payload, "reason");
        next = error.begin && *error.begin == '{' && !string_is(reason, "interrupted") &&
               !string_is(reason, "replaced") ? ERROR : CANCEL;
    } else if (string_is(kind, "request_user_input") && (s->state == RUNNING || s->state == WAITING) &&
               literal(member(payload, "is_blocking"), "true")) {
        char call[ID_MAX + 1];
        if (!read_id(member(payload, "call_id"), call))
            read_id(member(payload, "item_id"), call);
        ask(s, call, false, 0);
        return;
    } else {
        return;
    }
    if (s->state >= DONE && !strcmp(turn, s->turn)) return;
    if (!s->owner) s->cli = file->cli;
    s->owner = NULL;
    strcpy(s->turn, turn);
    clear_questions(s);
    if (stamp) s->timestamp = stamp;
    set_state(s, next);
}

// Both the question list and replies are JSON inside JSON strings. Shorten
// nested text without losing delimiters, indices or a trailing questionItemId.
struct nested_string {
    size_t limit, start;
    unsigned slashes;
    bool omitted;
};

static size_t compact_nested(struct nested_string *n, char *line, size_t used, char c)
{
    // A delimiter has one backslash plus zero or more twice-escaped pairs.
    if (c == '"' && n->slashes % 4 == 1) {
        if (n->omitted) {
            used = n->start;
            memcpy(line + used, "~\\\"", 3);
            used += 3;
            n->omitted = false;
        }
        n->start = n->start ? 0 : used;
    } else if (n->start && used - n->start > n->limit) {
        n->omitted = true;
        used = n->start;
    }
    n->slashes = c == '\\' ? n->slashes + 1 : 0;
    return used;
}

/* An irrelevant large JSON string (e.g. tool output) need not consume storage.
 * Replace it with a short sentinel while retaining the rest of the record. */
static off_t read_lines(struct rollout *file, int fd, off_t position, off_t size, bool header)
{
    char input[TEXT_CAP], line[TEXT_CAP];
    size_t used = 0, string_start = 0;
    bool in_string = false, escaped = false, elided = false, overflow = file->skip_line;
    struct nested_string nested = {0};
    off_t complete = position;

    while (position < size) {
        off_t remaining = size - position;
        size_t amount = remaining < (off_t)sizeof input ? (size_t)remaining : sizeof input;
        ssize_t count = pread(fd, input, amount, position);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;

        for (ssize_t i = 0; i < count; i++) {
            char character = input[i];
            if (character == '\n') {
                complete = position + i + 1;
                if (!overflow && !in_string) consume_line(file, line, used, header);
                file->skip_line = false;
                if (!header) file->partial_at_start = false;
                if (header || file->ignored) return complete;
                used = 0;
                in_string = escaped = elided = overflow = false;
                continue;
            }
            if (overflow) continue;
            if (!elided) {
                if (used == sizeof line) {
                    overflow = true;
                    continue;
                }
                line[used++] = character;
            }
            if (in_string) {
                if (!escaped && character == '"') {
                    if (elided) line[used++] = '"';
                    in_string = elided = false;
                } else if (elided) {
                    escaped = !escaped && character == '\\';
                } else {
                    size_t length = used - string_start;
                    if (length == sizeof REPLY_TAG &&
                        !memcmp(line + string_start, "\"" REPLY_TAG, sizeof REPLY_TAG))
                        nested.limit = MAX_STRING;
                    if (length == sizeof QUESTIONS_PREFIX - 1 && file->cli &&
                        !memcmp(line + string_start, QUESTIONS_PREFIX, length))
                        nested.limit = 32;
                    if (nested.limit) used = compact_nested(&nested, line, used, character);
                    if (used - string_start > (nested.limit ? NESTED_CAP : MAX_STRING)) {
                        if (nested.limit) {
                            used = string_start + NESTED_CAP;
                            while (line[used - 1] == '\\') used--;
                        } else {
                            used = string_start;
                            memcpy(line + used, "\"~", 2);
                            used += 2;
                        }
                        elided = true;
                    }
                    escaped = !escaped && character == '\\';
                }
            } else if (character == '"') {
                nested = (struct nested_string){0};
                string_start = used - 1;
                in_string = true;
            }
        }
        position += count;
    }
    return complete;
}

static struct rollout *rollout_for(const struct stat *st)
{
    size_t bucket = (st->st_ino ^ (ino_t)st->st_dev) % FILE_BUCKETS;
    for (struct rollout *r = watch.files[bucket]; r; r = r->next) {
        if (r->ino == st->st_ino && r->dev == st->st_dev &&
            r->born == st->st_birthtimespec.tv_sec &&
            r->born_nsec == st->st_birthtimespec.tv_nsec) return r;
    }
    struct rollout *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->ino = st->st_ino;
    r->dev = st->st_dev;
    r->born = st->st_birthtimespec.tv_sec;
    r->born_nsec = st->st_birthtimespec.tv_nsec;
    r->require_timestamp = older(st->st_birthtimespec, watch.started);
    r->next = watch.files[bucket];
    watch.files[bucket] = r;
    return r;
}

static bool rollout_name(const char *name)
{
    size_t len = strlen(name);
    return len > 14 && !memcmp(name, "rollout-", 8) &&
           !strcmp(name + len - 6, ".jsonl");
}

static void update_file(const char *, const struct stat *, bool);
static void flush(void *);

static void appended(void *context)
{
    struct write_watch *w = context;
    if (watch.suspended || !w->source) return;
    update_file(w->path, NULL, false);
    flush(NULL);
}

static void unwatch(struct write_watch *w)
{
    if (w->source) {
        dispatch_source_cancel(w->source);
        dispatch_release(w->source);
    }
    free(w->path);
    *w = (struct write_watch){0};
}

static void subscribe_file(struct write_watch *w)
{
    int fd = open(w->path, O_EVTONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return;
    w->source = dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE, fd,
        DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND, watch.queue);
    if (!w->source) { close(fd); return; }
    dispatch_set_context(w->source, w);
    dispatch_source_set_event_handler_f(w->source, appended);
    dispatch_source_set_cancel_handler(w->source, ^{ close(fd); });
    dispatch_activate(w->source);
}

static void track(const char *path, struct rollout *file, struct timespec modified, bool baseline)
{
    struct write_watch *slot = watch.writes;
    for (size_t i = 0; i < WRITE_WATCHES; i++) {
        struct write_watch *w = watch.writes+i;
        if (w->file == file && !strcmp(path, w->path)) {
            w->modified = modified;
            return;
        }
        if (older(w->modified, slot->modified)) slot = w;
    }
    if (older(modified, slot->modified)) return;
    char *name = strdup(path);
    if (!name) return;
    unwatch(slot);
    slot->path = name;
    slot->file = file;
    slot->modified = modified;
    if (!baseline) subscribe_file(slot);
}

// Read the tail of an existing rollout only at startup. Expand backwards
// until a task boundary is found. The parser buffers at most one record and
// no events are published until all files for the same thread are reconciled.
static void restore_thread(struct write_watch *w, codex_restore_fn restore)
{
    struct rollout *file = w->file;
    if (!file->baseline || !file->offset) return;
    int fd = open(w->path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) || st.st_dev != file->dev || st.st_ino != file->ino ||
        st.st_size < file->offset) goto done;
    off_t header = read_lines(file, fd, 0, file->offset, true);
    if (!header || !file->session || file->ignored || header == file->offset) goto done;

    struct session *live = file->session;
    struct session candidate = {0};
    strcpy(candidate.id, live->id);
    file->session = &candidate;
    file->recovering = true;
    off_t span = 64 * 1024, length = file->offset - header;
    off_t complete;
    for (;;) {
        off_t start = span >= length ? header : file->offset - span;
        file->skip_line = start != header;
        complete = read_lines(file, fd, start, file->offset, false);
        if (candidate.state != IDLE || start == header) break;
        span = span > length / 2 ? length : span * 2;
    }
    file->session = live;
    file->recovering = false;
    // Retry an incomplete last line when the writer finishes it.
    file->partial_at_start = complete < file->offset;
    file->offset = complete;
    file->baseline = false;
    file->skip_line = false;
    // A newer completed turn suppresses an older waiting turn without
    // replaying completion/error lights, even across edited rollout files.
    if (candidate.state != IDLE && candidate.timestamp >= live->timestamp) {
        if (candidate.state != RUNNING && candidate.state != WAITING &&
            !(candidate.state == DONE && restore && restore(candidate.id, candidate.turn))) {
            candidate.state = IDLE;
            candidate.dirty = false;
        }
        clear_questions(live);
        candidate.next = live->next;
        *live = candidate;
    } else {
        clear_questions(&candidate);
    }
done:
    close(fd);
}

static void update_file(const char *path, const struct stat *initial_stat, bool baseline)
{
    const char *slash = strrchr(path, '/');
    if (!rollout_name(slash ? slash + 1 : path)) return;

    struct stat st;
    if (!initial_stat) {
        if (lstat(path, &st) != 0) return;
        initial_stat = &st;
    }
    if (!S_ISREG(initial_stat->st_mode)) return;
    if (baseline && !older(initial_stat->st_mtimespec, watch.started)) return;

    struct rollout *r = rollout_for(initial_stat);
    if (!r) return;
    track(path, r, initial_stat->st_mtimespec, baseline);
    if (baseline) {
        r->baseline = true;
        r->offset = initial_stat->st_size;
        return;
    }
    if (r->offset == initial_stat->st_size) return;

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return;
    if (fstat(fd, &st) != 0 || st.st_dev != r->dev || st.st_ino != r->ino) goto done;
    if (st.st_size < r->offset) {
        r->offset = 0;
        r->baseline = r->ignored = r->skip_line = r->partial_at_start = false;
        r->session = NULL;
        r->require_timestamp = true;
    }
    if (r->ignored) {
        r->offset = st.st_size;
        goto done;
    }

    if (!r->session) {
        /* A newly opened existing file only needs its metadata from byte zero. */
        off_t header_end = read_lines(r, fd, 0, st.st_size, true);
        if (r->ignored) r->offset = st.st_size;
        if (!header_end || !r->session) goto done;
        if (r->offset < header_end) r->offset = header_end;
    }

    if (r->baseline && r->offset > 0) {
        char last;
        if (pread(fd, &last, 1, r->offset - 1) != 1) goto done;
        r->skip_line = last != '\n';
        r->baseline = false;
    }
    r->offset = read_lines(r, fd, r->offset, st.st_size, false);

done:
    close(fd);
}

static bool scan(char *path, bool baseline)
{
    char *paths[] = {path, NULL};
    FTS *tree = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
    if (!tree) return false;
    bool found = false;
    FTSENT *entry;
    while ((entry = fts_read(tree))) {
        if (entry->fts_level == 0 && entry->fts_info == FTS_DP) found = true;
        if (entry->fts_info == FTS_F) update_file(entry->fts_path, entry->fts_statp, baseline);
    }
    fts_close(tree);
    return found;
}

// A completion written while asleep must not start a fresh full timer on wake.
// Convert the packed UTC timestamp only for replayed terminal records.
static unsigned elapsed_ms(uint64_t stamp)
{
    if (!stamp) return 0;
    uint64_t utc = stamp / 1000;
    struct tm t = {
        .tm_year = (int)(utc / 10000000000ULL) - 1900,
        .tm_mon = (int)(utc / 100000000 % 100) - 1,
        .tm_mday = utc / 1000000 % 100, .tm_hour = utc / 10000 % 100,
        .tm_min = utc / 100 % 100, .tm_sec = utc % 100
    };
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t ms = (now.tv_sec - timegm(&t)) * 1000 + now.tv_nsec / 1000000 - (int64_t)(stamp % 1000);
    return ms < 0 ? 0 : ms > UINT_MAX ? UINT_MAX : (unsigned)ms;
}

static void flush(void *unused)
{
    (void)unused;
    if (watch.suspended) return;
    static const char *const names[] = {"", "running", "waiting", "done", "error", "cancel"};
    bool retry = false;
    for (struct session *s = watch.sessions; s; s = s->next) {
        if (!s->dirty) continue;
        if (s->state == s->sent && s->state <= WAITING) {
            s->dirty = false;
            continue;
        }

        char buffer[2 * ID_MAX + 24];
        bool has_turn = s->state != CANCEL && s->turn[0];
        if (watch.replay) {
            bool timed = s->state == DONE || s->state == ERROR;
            watch.replay(s->id, names[s->state], has_turn ? s->turn : NULL, s->cli,
                         timed ? elapsed_ms(s->timestamp) : 0);
            s->dirty = false;
            s->sent = s->state;
            continue;
        }
        int len = snprintf(buffer, sizeof buffer, "%sevent %s %s%s%s\n", s->cli ? "cli-" : "",
                           s->id, names[s->state],
                           has_turn ? " " : "", has_turn ? s->turn : "");
        ssize_t written;
        do {
            written = write(watch.fd, buffer, (size_t)len);
        } while (written < 0 && errno == EINTR);

        if (written < 0 && errno == EAGAIN) {
            retry = true;
            break;
        }
        s->dirty = false;
        if (written == len) s->sent = s->state;
    }

    dispatch_source_set_timer(watch.retry, retry ? dispatch_time(DISPATCH_TIME_NOW, 100000000) :
                              DISPATCH_TIME_FOREVER, DISPATCH_TIME_FOREVER, 20000000);
}

static void changes(ConstFSEventStreamRef stream, void *unused, size_t count, void *raw_paths,
                    const FSEventStreamEventFlags flags[], const FSEventStreamEventId ids[])
{
    (void)stream;
    (void)unused;
    (void)ids;
    if (watch.suspended) return;
    char **paths = raw_paths;
    const size_t len = strlen(watch.root);

    for (size_t i = 0; i < count; i++) {
        if (flags[i] & (kFSEventStreamEventFlagMustScanSubDirs |
                        kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagUserDropped)) {
            scan(watch.root, false);
            break;
        }
        if (flags[i] & kFSEventStreamEventFlagHistoryDone) continue;
        if (strncmp(paths[i], watch.root, len) || (paths[i][len] && paths[i][len] != '/'))
            continue;
        if (flags[i] & kFSEventStreamEventFlagItemIsFile) {
            update_file(paths[i], NULL, false);
        } else if ((flags[i] & kFSEventStreamEventFlagItemIsDir) &&
                   (flags[i] & (kFSEventStreamEventFlagItemCreated |
                                kFSEventStreamEventFlagItemRenamed))) {
            scan(paths[i], false);
        }
    }
    flush(NULL);
}

void codex_suspend(void)
{
    dispatch_sync(watch.queue, ^{
        watch.suspended = true;
        dispatch_source_set_timer(watch.retry, DISPATCH_TIME_FOREVER, DISPATCH_TIME_FOREVER, 0);
    });
}

bool codex_resume(codex_replay_fn replay)
{
    __block bool ready = false;
    dispatch_sync(watch.queue, ^{
        watch.suspended = false;
        watch.replay = replay;
        ready = scan(watch.root, false);
        flush(NULL);
        watch.replay = NULL;
        watch.suspended = !ready;
    });
    return ready;
}

static void stop_stream(void *unused)
{
    (void)unused;
    if (watch.stream) {
        FSEventStreamStop(watch.stream);
        FSEventStreamInvalidate(watch.stream);
        FSEventStreamRelease(watch.stream);
        watch.stream = NULL;
    }
    for (size_t i = 0; i < WRITE_WATCHES; i++) unwatch(watch.writes+i);
    if (watch.retry) dispatch_source_cancel(watch.retry);
}

void codex_stop(void)
{
    if (!watch.queue) return;
    dispatch_sync_f(watch.queue, NULL, stop_stream);
    if (watch.retry) dispatch_release(watch.retry);
    dispatch_release(watch.queue);
    for (size_t i = 0; i < FILE_BUCKETS; i++) {
        while (watch.files[i]) {
            struct rollout *r = watch.files[i];
            watch.files[i] = r->next;
            free(r);
        }
    }
    while (watch.sessions) {
        struct session *s = watch.sessions;
        watch.sessions = s->next;
        clear_questions(s);
        free(s);
    }
    free(watch.root);
    memset(&watch, 0, sizeof watch);
}

bool codex_start(const char *sessions_path, int fd, codex_restore_fn restore)
{
    if (watch.queue || !sessions_path || fd < 0) return false;

    char *root = realpath(sessions_path, NULL);
    struct stat st;
    if (!root || stat(root, &st) != 0 || !S_ISDIR(st.st_mode)) {
        free(root);
        return false;
    }

    watch.queue = dispatch_queue_create("keyboard.codex.events", DISPATCH_QUEUE_SERIAL);
    if (!watch.queue) {
        free(root);
        return false;
    }
    watch.root = root;
    watch.fd = fd;
    watch.retry = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, watch.queue);
    if (!watch.retry) goto failed;
    dispatch_source_set_event_handler_f(watch.retry, flush);
    dispatch_activate(watch.retry);

    FSEventStreamEventId since = FSEventsGetCurrentEventId();
    if (clock_gettime(CLOCK_REALTIME, &watch.started) != 0) goto failed;
    struct tm utc;
    char time[24];
    if (!gmtime_r(&watch.started.tv_sec, &utc) ||
        !strftime(time, sizeof time, "%Y-%m-%dT%H:%M:%S", &utc)) goto failed;
    snprintf(time + 19, sizeof time - 19, "Z");
    watch.timestamp = timestamp(time, 20) + (uint64_t)watch.started.tv_nsec / 1000000;

    scan(root, true);
    dispatch_sync(watch.queue, ^{
        for (size_t i = 0; i < WRITE_WATCHES; i++) {
            struct write_watch *w = watch.writes+i;
            if (!w->path) continue;
            subscribe_file(w);
            restore_thread(w, restore);
        }
        for (size_t i = 0; i < WRITE_WATCHES; i++) {
            struct write_watch *w = watch.writes+i;
            if (w->path) update_file(w->path, NULL, false);
        }
        flush(NULL);
    });

    CFStringRef directory = CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, root);
    if (!directory) goto failed;
    CFArrayRef paths = CFArrayCreate(kCFAllocatorDefault, (const void **)&directory, 1,
                                     &kCFTypeArrayCallBacks);
    CFRelease(directory);
    if (!paths) goto failed;

    watch.stream = FSEventStreamCreate(kCFAllocatorDefault, changes, NULL, paths, since, 0.2,
        kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer);
    CFRelease(paths);
    if (!watch.stream) goto failed;
    FSEventStreamSetDispatchQueue(watch.stream, watch.queue);
    if (!FSEventStreamStart(watch.stream)) goto failed;
    return true;

failed:
    codex_stop();
    return false;
}
