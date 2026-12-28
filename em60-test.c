// Temporary VIA RGB Matrix preview. No SAVE or writes outside channel 3.
#include "em60-hid.h"
#include <signal.h>
#include <unistd.h>

typedef struct { uint8_t brightness, effect, speed, hue, sat; } RGB;
static volatile sig_atomic_t interrupted;
static void stop(int sig) { interrupted = sig; }

static int read_rgb(IOHIDDeviceRef d, RGB *s, const char *label) {
    uint8_t *fields[] = { &s->brightness, &s->effect, &s->speed, &s->hue };
    for (int i=0; i<4; ++i) {
        uint8_t p[32] = {8,3,i+1};
        if (!exchange(d,"RGB read",p,3)) return 0;
        *fields[i] = reply[3];
    }
    s->sat = reply[4];
    printf("%s: brightness=%u effect=%u speed=%u hue=%u sat=%u\n",
           label,s->brightness,s->effect,s->speed,s->hue,s->sat);
    return 1;
}

static int set_rgb(IOHIDDeviceRef d, int field, uint8_t a, uint8_t b) {
    uint8_t p[32] = {7,3,field,a,b};
    return exchange(d,"RGB set",p,3);
}

static int apply(IOHIDDeviceRef d, RGB s) {
    // Attempt all fields even when one reply is missing during restoration.
    int ok = set_rgb(d,1,0,0);
    ok &= set_rgb(d,2,s.effect,0);
    ok &= set_rgb(d,3,s.speed,0);
    ok &= set_rgb(d,4,s.hue,s.sat);
    ok &= set_rgb(d,1,s.brightness,0);
    return ok;
}

static int same(RGB a, RGB b) {
    return a.brightness==b.brightness && a.effect==b.effect &&
           a.speed==b.speed && a.hue==b.hue && a.sat==b.sat;
}

static int preview(IOHIDDeviceRef d) {
    uint8_t version[32]={1}, master[32]={8,5,1,0};
    RGB old, actual;
    if (!exchange(d,"VIA",version,1) || reply[1]!=0 || reply[2]!=12 ||
        !exchange(d,"Master",master,4) || reply[4]!=1 ||
        !read_rgb(d,&old,"Original") || old.effect>29 || interrupted) return 0;
    enum { brightness = 255 * 60 / 100, seconds = 8 };
    const RGB scenes[] = {
        {brightness,9,105,170,255}, {brightness,11,105,170,255}, {brightness,18,105,170,255},
        {brightness,5,125,35,255}, {brightness,1,105,85,255}
    };
    const char *names[]={"1 Blue pinwheel","2 Blue spiral","3 Rainbow pinwheel",
                         "4 Yellow breathing","5 Green solid"};
    int ok=1;
    for (size_t i=0; i<sizeof(scenes)/sizeof(*scenes) && !interrupted; ++i) {
        RGB s=scenes[i];
        if (!apply(d,s) || !read_rgb(d,&actual,names[i]) ||
            actual.effect!=s.effect || !actual.brightness) {ok=0; break;}
        // Some firmware scales brightness through a smaller hardware range.
        if (actual.brightness <= s.brightness && s.brightness-actual.brightness <= 2)
            s.brightness = actual.brightness;
        if (!same(s,actual)) { puts("Readback differs from requested parameters"); ok=0; }
        for(int t=0;t<seconds*10 && !interrupted;++t) usleep(100000);
    }
    for (int i=0;i<3;i++) {
        apply(d,old);
        if (read_rgb(d,&actual,"Restore") && same(old,actual)) {
            puts("Restoration verified.");
            return ok && !interrupted;
        }
    }
    fprintf(stderr,"Restoration not verified!\n");
    return 0;
}

int main(void) {
    setbuf(stdout,NULL);
    signal(SIGINT,stop); signal(SIGTERM,stop); signal(SIGHUP,stop);
    return with_keyboard(preview);
}
