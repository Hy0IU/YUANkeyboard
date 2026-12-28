// macOS: clang em60-read.c -framework IOKit -framework CoreFoundation -o /tmp/em60-read
// Fixed VIA queries only. Never sends SET, SAVE, keyboard events or firmware commands.
#include "em60-hid.h"

static int query(IOHIDDeviceRef dev, const char *name, int channel, int field, int index) {
    uint8_t packet[32] = {channel ? 0x08 : 0x01, channel, field, index < 0 ? 0 : index};
    const size_t prefix = !channel ? 1 : index < 0 ? 3 : 4;
    if (!exchange(dev, name, packet, prefix)) return 0;
    printf("%-19s", name);
    for (size_t i = 0; i < prefix; ++i) printf("%02x ", packet[i]);
    printf("=> %u", reply[prefix]);
    if (!channel || (channel == 3 && field == 4)) printf(" %u", reply[prefix+1]);
    if (!channel) printf(" (0x%02x%02x)", reply[1], reply[2]);
    puts("");
    return 1;
}

static int read_settings(IOHIDDeviceRef dev) {
    return query(dev,"VIA version",0,0,-1) && reply[1] == 0 && reply[2] >= 11 &&
             query(dev,"Brightness",3,1,-1) && query(dev,"Effect",3,2,-1) &&
             query(dev,"Speed",3,3,-1) && query(dev,"Hue / saturation",3,4,-1) &&
             query(dev,"Master switch",5,1,0) && query(dev,"Timeout (min)",8,33,-1) &&
             query(dev,"Indicator override",6,1,-1) && query(dev,"Caps effect",6,3,1) &&
             query(dev,"Layer 0 effect",6,3,3);
}

int main(void) { return with_keyboard(read_settings); }
