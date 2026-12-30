// Test real IOKit registration and the service's kqueue path. Only inject
// notifications into this test process. Never put the host Mac to sleep.
#define main service_main
#include "../core/service.c"
#undef main
#include "../core/power.c"
#include <assert.h>

static void transition(bool to_sleep) {
    unsigned previous=power_generation();
    dispatch_async(callbacks,^{
        if (to_sleep) notify(true);
        else power_message(NULL,0,kIOMessageSystemHasPoweredOn,NULL);
    });
    struct kevent event;
    struct timespec timeout={2,0};
    assert(kevent(queue,NULL,0,&event,1,&timeout)==1);
    assert(event.filter==EVFILT_USER && power_generation()==previous+1);
    sync_power();
    assert(sleeping==to_sleep);
    advance();
    dispatch_sync(callbacks,^{});
    if (!simulated) {
        assert(!strcmp(device_status(),sleeping?"disconnected":"ready"));
        puts(sleeping?"sleep":"awake");
        fflush(stdout);
        (void)getchar(); // External readback before continuing.
    }
}

int main(int argc,char **argv) {
    simulated=!(argc==2 && !strcmp(argv[1],"--usb"));
    assert(setenv("YK_NO_SOURCE","1",1)==0);
    queue=kqueue();
    assert(queue>=0 && pipe(events)==0 && !fcntl(events[0],F_SETFL,O_NONBLOCK));
    assert(power_start(queue));
    model_init(&model);
    if (!simulated) {
        assert(getenv("YK_HOME"));
        device_set_recovery_dir(getenv("YK_HOME"));
        assert(device_start(events[1]) && device_refresh());
    }
    model_event(&model,"test","running",NULL,millis());
    advance();
    assert(last.active && last.hue==model.lights[0].hue);
    for (int i=0;i<2;i++) {
        transition(true);
        power_message(NULL,0,kIOMessageSystemWillPowerOn,NULL);
        sync_power();
        assert(sleeping && advance()==INT64_MAX);
        transition(false);
        assert(last.active && last.hue==model.lights[0].hue && !reset_output);
    }
    if (!simulated) device_stop();
    power_stop();
    close(events[0]);
    close(events[1]);
    close(queue);
    puts("Power registration, early wake, repeated sleep and automatic wake passed.");
}
