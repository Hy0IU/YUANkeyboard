// Identical event source for each harness. Only reads the parent's private pipe.
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <stdint.h>
#include <unistd.h>
static dispatch_source_t input;
static volatile unsigned char state;
static void receive(void *context) {
    (void)context;
    unsigned char next;
    if (read(STDIN_FILENO, &next, 1) <= 0) _exit(0);
    state = next;
    struct rusage r;
    if (getrusage(RUSAGE_SELF, &r)) _exit(1);
    int64_t micros = (r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1000000LL +
                     r.ru_utime.tv_usec + r.ru_stime.tv_usec;
    if (write(STDOUT_FILENO, &micros, sizeof(micros)) != sizeof(micros)) _exit(1);
}
void listenForState(void) {
    alarm(45);
    input = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, STDIN_FILENO, 0, dispatch_get_main_queue());
    if (!input) abort();
    dispatch_source_set_event_handler_f(input, receive);
    dispatch_resume(input);
}
#ifdef HEADLESS
int main(void) {
    listenForState();
    dispatch_main();
}
#endif
