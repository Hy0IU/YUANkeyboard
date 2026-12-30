#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Call from the same thread. Keep both pipe ends open until device_stop(). */
void device_set_recovery_dir(const char *path);
bool device_start(int notify_fd);
bool device_refresh(void);
const char *device_status(void);
const char *device_issue(void);
bool device_apply(uint8_t hue, uint8_t sat, uint8_t brightness, uint8_t speed, bool solid);
bool device_restore(void);
void device_sleep(void);
void device_stop(void);
