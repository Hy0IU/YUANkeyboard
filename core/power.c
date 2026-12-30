#include "power.h"
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <stdatomic.h>
#include <sys/event.h>

static io_connect_t root;
static io_object_t notifier;
static IONotificationPortRef port;
static dispatch_queue_t callbacks;
static dispatch_semaphore_t prepared;
static atomic_uint generation, completed;
static int queue_fd;

unsigned power_generation(void) {
    return atomic_load(&generation);
}

void power_prepared(unsigned n) {
    atomic_store(&completed,n);
    dispatch_semaphore_signal(prepared);
}

// Independent of the Codex pipe: a burst of rollout records cannot drop a
// power transition. A coalesced sleep/wake pair still changes the generation.
static void notify(bool sleeping) {
    unsigned n=power_generation();
    if ((n&1)==sleeping) return;
    atomic_store(&generation,++n);
    struct kevent change;
    EV_SET(&change,1,EVFILT_USER,0,NOTE_TRIGGER,0,NULL);
    int result;
    do { result=kevent(queue_fd,&change,1,NULL,0,NULL); } while (result<0 && errno==EINTR);
    if (sleeping && !result) {
        // Never let a stalled USB device or disk hold up sleep indefinitely.
        dispatch_time_t end=dispatch_time(DISPATCH_TIME_NOW,600*NSEC_PER_MSEC);
        while (atomic_load(&completed)!=n && !dispatch_semaphore_wait(prepared,end)) {}
    }
}

static void power_message(void *context,io_service_t service,natural_t kind,void *token) {
    (void)context;
    (void)service;
    switch (kind) {
    case kIOMessageCanSystemSleep:
        IOAllowPowerChange(root,(long)token);
        break;
    case kIOMessageSystemWillSleep:
        notify(true);
        IOAllowPowerChange(root,(long)token);
        break;
    case kIOMessageSystemHasPoweredOn:
        notify(false);
        break;
    }
}

bool power_start(int kqueue_fd) {
    struct kevent change;
    queue_fd=kqueue_fd;
    EV_SET(&change,1,EVFILT_USER,EV_ADD|EV_CLEAR,0,0,NULL);
    if (kevent(queue_fd,&change,1,NULL,0,NULL)<0) return false;
    root=IORegisterForSystemPower(NULL,&port,power_message,&notifier);
    if (!root) {
        if (port) IONotificationPortDestroy(port);
        port=NULL;
        return false;
    }
    callbacks=dispatch_queue_create("keyboard.power",DISPATCH_QUEUE_SERIAL);
    prepared=dispatch_semaphore_create(0);
    IONotificationPortSetDispatchQueue(port,callbacks);
    return true;
}

void power_stop(void) {
    if (!root) return;
    IODeregisterForSystemPower(&notifier);
    IONotificationPortDestroy(port);
    dispatch_sync(callbacks,^{});
    IOServiceClose(root);
    root=0;
    dispatch_release(callbacks);
    dispatch_release(prepared);
}
