// Run the service scheduler against a fake HID backend. No USB or user data.
#define main service_main
#include "../core/service.c"
#undef main
#include <assert.h>

static const char *link_status="ready";
static int scans, writes, restores, hue_written;
static bool fail_scan, fail_write, fail_restore;
const char *device_status(void) { return link_status; }
const char *device_issue(void) { return !strcmp(link_status,"error")?"communication":""; }
void device_set_recovery_dir(const char *path) { (void)path; }
bool device_start(int fd) { (void)fd; return true; }
static int suspends;
void device_sleep(void) { suspends++; link_status="disconnected"; }
void device_stop(void) {}
bool device_refresh(void) {
    scans++;
    link_status=fail_scan?"error":"ready";
    return !fail_scan;
}
bool device_apply(uint8_t hue,uint8_t sat,uint8_t brightness,uint8_t speed,bool solid) {
    (void)sat; (void)brightness; (void)speed; (void)solid;
    if (strcmp(link_status,"ready")) return false;
    writes++;
    if (fail_write) {link_status="error";return false;}
    hue_written=hue;
    return true;
}
bool device_restore(void) {
    restores++;
    if (fail_restore) {link_status="error";return false;}
    return true;
}

int main(void) {
    model_init(&model);
    model_event(&model,"a","running",NULL,millis());
    fail_write=true;
    int64_t due=advance();
    assert(due!=INT64_MAX && due==reconnect_at && writes==1 && !last.active);
    assert(advance()==due && writes==1 && !scans);
    // Re-open fails too. Back off, then apply the same desired lighting.
    fail_write=false;
    fail_scan=true;
    reconnect_at=0;
    int64_t before=millis();
    due=advance();
    assert(due>=before+2000 && due!=INT64_MAX && scans==1 && writes==1);
    fail_scan=false;
    reconnect_at=0;
    assert(advance()==INT64_MAX && writes==2 && scans==2);
    assert(hue_written==model.lights[0].hue && reconnect_delay==1000);
    assert(advance()==INT64_MAX && writes==2 && scans==2);

    // A newer state must supersede a failed write during the retry interval.
    fail_write=true;
    model_event(&model,"b","waiting",NULL,millis());
    due=advance();
    assert(due!=INT64_MAX && writes==3);
    model_event(&model,"b","cancel",NULL,millis());
    assert(advance()==due && writes==3);
    fail_write=false;
    reconnect_at=0;
    assert(advance()==INT64_MAX && writes==4 && hue_written==model.lights[0].hue);

    // Restoration also retries, even with no active session left.
    model_event(&model,"a","cancel",NULL,millis());
    fail_restore=true;
    assert(advance()!=INT64_MAX && restores==1);
    fail_restore=false;
    reconnect_at=0;
    assert(advance()==INT64_MAX && restores==2 && writes==4);
    link_status="disconnected";
    reset_output=true;
    model_event(&model,"c","running",NULL,millis());
    assert(advance()==INT64_MAX && writes==4);
    refresh_device();
    assert(advance()==INT64_MAX && writes==5);
    // A USB outage must neither trigger retries in sleep nor suppress blue on wake.
    setenv("YK_NO_SOURCE","1",1);
    assert(pipe(events)==0 && fcntl(events[0],F_SETFL,O_NONBLOCK)==0);
    fail_write=true;
    reset_output=true;
    assert(advance()!=INT64_MAX && writes==6);
    int before_sleep=scans;
    suspend_service();
    suspend_service();
    assert(suspends==1 && advance()==INT64_MAX && scans==before_sleep && writes==6);
    fail_scan=true;
    fail_write=false;
    wake_service();
    assert(advance()!=INT64_MAX && scans==before_sleep+1 && writes==6);
    fail_scan=false;
    reconnect_at=0;
    assert(advance()==INT64_MAX && writes==7 && hue_written==model.lights[0].hue);
    suspend_service();
    wake_service();
    assert(advance()==INT64_MAX && writes==8);
    model.paused=true;
    suspend_service();
    wake_service();
    assert(advance()==INT64_MAX && model.paused && writes==8);
    close(events[0]);
    close(events[1]);
    puts("HID retry, backoff, latest state, restore and hotplug passed.");
}
