/* Read-only smoke check for USB matching and VIA readiness. */
#include "../core/device.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    int event[2];
    if (pipe(event) || fcntl(event[1], F_SETFL, O_NONBLOCK) < 0) {
        perror("device notification pipe");
        return 1;
    }
    if (device_start(event[1])) device_refresh();
    puts(device_status());
    int result = strcmp(device_status(), "ready") != 0;
    device_stop();
    close(event[0]);
    close(event[1]);
    return result;
}
