#pragma once
#include <stdbool.h>

// Odd generations mean sleeping. The service thread owns all device access.
bool power_start(int kqueue_fd);
unsigned power_generation(void);
void power_prepared(unsigned generation);
void power_stop(void);
