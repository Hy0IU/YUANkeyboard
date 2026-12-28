#ifndef YUANKEYBOARD_CODEX_H
#define YUANKEYBOARD_CODEX_H

#include <stdbool.h>

/* Call start/stop on the owning thread. Keep both ends of the event pipe open
 * until stop returns. fd is the caller-owned nonblocking write end.
 *
 * The macOS watcher emits "event ID STATUS\n". Done and error include an
 * additional turn ID when present. It restores open turns in recent desktop
 * threads, then monitors new records without replaying past reminders. */
bool codex_start(const char *sessions_path, int fd);
void codex_stop(void);

#endif
