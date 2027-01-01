#ifndef YUANKEYBOARD_CODEX_H
#define YUANKEYBOARD_CODEX_H

#include <stdbool.h>

/* Call start/stop on the owning thread. Keep both ends of the event pipe open
 * until stop returns. fd is the caller-owned nonblocking write end.
 *
 * The watcher emits "[cli-]event ID STATUS [TURN]\n". At startup only open turns
 * and explicitly requested successful completions are restored. The optional
 * predicate runs synchronously during startup, before the event stream. */
typedef bool (*codex_restore_fn)(const char *id, const char *turn);
bool codex_start(const char *sessions_path, int fd, codex_restore_fn restore);
// Keep file offsets, turns and unanswered questions while suspended. During
// resume, replay the missing events synchronously before rendering any lights.
typedef void (*codex_replay_fn)(const char *id, const char *state, const char *turn, bool cli, unsigned age_ms);
void codex_suspend(void);
bool codex_resume(codex_replay_fn replay);
void codex_stop(void);

#endif
