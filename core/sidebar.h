#pragma once
#include <stdbool.h>
#include "state.h"

// Resolve only unique, non-archived Codex titles. Never log a title or the click.
bool sidebar_resolve(const char *db, const char *name, char id[ID_LEN+1]);
bool sidebar_permitted(void);
void sidebar_request_access(void);
void sidebar_watch(bool enabled, const char *db, int events);
const char *sidebar_status(void);
