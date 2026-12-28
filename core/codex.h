#ifndef YUANKEYBOARD_CODEX_H
#define YUANKEYBOARD_CODEX_H

#include <stdbool.h>

/* Call start/stop on the owning thread. Keep both ends of the event pipe open
 * until stop returns. fd is the caller-owned nonblocking write end.
 *
 * The watcher emits "event ID STATUS [TURN]\n". At startup only open turns
 * and explicitly requested successful completions are restored. The optional
 * predicate runs synchronously during startup, before the event stream. */
typedef bool (*codex_restore_fn)(const char *id, const char *turn);
bool codex_start(const char *sessions_path, int fd, codex_restore_fn restore);
void codex_stop(void);

#endif
