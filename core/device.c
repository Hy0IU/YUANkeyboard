#include "device.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#define report_mode CFSTR("YUANkeyboard.VIA")
#define recovery_name "device-recovery"
#define recovery_temp "device-recovery.tmp"

enum { report_size = 32, rgb_channel = 3, via_get = 8, via_set = 7 };
enum { field_brightness = 1, field_effect, field_speed, field_color };

typedef struct {
    uint8_t brightness, effect, speed, hue, sat;
} RGB;

typedef struct {
    uint64_t registry_id;
    char boot_uuid[40];
    char serial[64];
    RGB original;
    uint8_t version;
} Recovery;

static const char *status = "disconnected";
static const char *issue = "";

static bool failed(const char *reason) {
    status = "error";
    issue = reason;
    return false;
}

const char *device_issue(void) {
    return !strcmp(status, "error") ? issue : "";
}

static IOHIDDeviceRef keyboard;
static uint64_t registry_id;
static char serial[64];
static char boot_uuid[40];
static uint8_t input[report_size], reply[report_size], expected[4];
static size_t expected_size;
static bool received;
static uint64_t sleep_deadline;
static Recovery recovery;
static bool have_recovery, verified_scene;
static RGB current_scene;
static char recovery_dir[PATH_MAX];
static int recovery_fd = -1;

static IONotificationPortRef notification_port;
static io_iterator_t added, removed;
static dispatch_queue_t notification_queue;
/* The notification queue is the sole reader/writer of these two fields. */
static int notification_fd = -1;
static uintptr_t notification_generation;

static CFMutableDictionaryRef match_keyboard(void) CF_RETURNS_RETAINED;

static CFMutableDictionaryRef match_keyboard(void) {
    static const int values[] = {0x5594, 0x0005, 0xff60, 0x61, 32, 32};
    const char *keys[] = {kIOHIDVendorIDKey, kIOHIDProductIDKey, kIOHIDPrimaryUsagePageKey,
        kIOHIDPrimaryUsageKey, kIOHIDMaxInputReportSizeKey, kIOHIDMaxOutputReportSizeKey};
    CFMutableDictionaryRef match = IOServiceMatching(kIOHIDDeviceKey);
    CFMutableDictionaryRef props = CFDictionaryCreateMutable(NULL, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!match || !props) goto fail;
    for (size_t i = 0; i < sizeof(values) / sizeof(*values); ++i) {
        CFStringRef key = CFStringCreateWithCString(NULL, keys[i], kCFStringEncodingASCII);
        CFNumberRef val = CFNumberCreate(NULL, kCFNumberIntType, &values[i]);
        if (key && val) CFDictionarySetValue(props, key, val);
        if (key) CFRelease(key);
        if (val) CFRelease(val);
        if (!key || !val) goto fail;
    }
    CFDictionarySetValue(props, CFSTR(kIOHIDTransportKey), CFSTR("USB"));
    CFDictionarySetValue(match, CFSTR(kIOPropertyMatchKey), props);
    CFRelease(props);
    return match;

fail:
    if (props) CFRelease(props);
    if (match) CFRelease(match);
    return NULL;
}

static bool drain_iterator(io_iterator_t iterator) {
    bool changed = false;
    for (io_service_t service; (service = IOIteratorNext(iterator));) {
        changed = true;
        IOObjectRelease(service);
    }
    return changed;
}

static void hotplug(void *context, io_iterator_t iterator) {
    if (notification_fd < 0 || (uintptr_t)context != notification_generation) return;
    if (drain_iterator(iterator)) {
        ssize_t result;
        do {
            result = write(notification_fd, "device\n", 7);
        } while (result < 0 && errno == EINTR);
    }
}

typedef struct {
    int fd;
    uintptr_t generation;
} NotificationConfig;

static void set_notification_fd(void *context) {
    NotificationConfig *config = context;
    notification_fd = config->fd;
    config->generation = ++notification_generation;
}

static bool register_hotplug(const char *event, io_iterator_t *iterator, uintptr_t generation) {
    CFMutableDictionaryRef match = match_keyboard();
    if (!match) return false;
    kern_return_t result = IOServiceAddMatchingNotification(notification_port, event, match,
        hotplug, (void *)generation, iterator);
    if (result != KERN_SUCCESS) return false;
    drain_iterator(*iterator);
    return true;
}

static void on_report(void *context, IOReturn result, void *sender, IOHIDReportType type,
        uint32_t id, uint8_t *data, CFIndex size) {
    (void)context;
    (void)sender;
    if (expected_size && !received && result == kIOReturnSuccess &&
        type == kIOHIDReportTypeInput && id == 0 && size == report_size &&
        memcmp(data, expected, expected_size) == 0) {
        memcpy(reply, data, sizeof(reply));
        received = true;
    }
}

static bool exchange(uint8_t packet[report_size], size_t prefix_size) {
    if (sleep_deadline && clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)>=sleep_deadline) return false;
    CFRunLoopRunInMode(report_mode, 0, false);
    memcpy(expected, packet, prefix_size);
    expected_size = prefix_size;
    received = false;
    if (IOHIDDeviceSetReport(keyboard, kIOHIDReportTypeOutput, 0, packet, report_size) ==
        kIOReturnSuccess) {
        uint64_t deadline = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) + NSEC_PER_SEC;
        if (sleep_deadline && deadline>sleep_deadline) deadline=sleep_deadline;
        while (!received) {
            uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
            if (now >= deadline || CFRunLoopRunInMode(report_mode,
                (double)(deadline - now) / NSEC_PER_SEC, true) != kCFRunLoopRunHandledSource) break;
        }
    }
    expected_size = 0;
    return received;
}

static bool read_rgb(RGB *value) {
    uint8_t *fields[] = {&value->brightness, &value->effect, &value->speed, &value->hue};
    for (uint8_t i = 0; i < sizeof(fields) / sizeof(*fields); ++i) {
        uint8_t packet[report_size] = {via_get, rgb_channel, field_brightness + i};
        if (!exchange(packet, 3)) return false;
        *fields[i] = reply[3];
    }
    value->sat = reply[4];
    return true;
}

static bool set_rgb(uint8_t field, uint8_t value, uint8_t second) {
    uint8_t packet[report_size] = {via_set, rgb_channel, field, value, second};
    return exchange(packet, 3);
}

static bool write_rgb(RGB value) {
    if (verified_scene && current_scene.effect == value.effect) {
        return (current_scene.speed == value.speed || set_rgb(field_speed, value.speed, 0)) &&
            ((current_scene.hue == value.hue && current_scene.sat == value.sat) ||
             set_rgb(field_color, value.hue, value.sat)) &&
            (current_scene.brightness == value.brightness || set_rgb(field_brightness, value.brightness, 0));
    }
    return set_rgb(field_brightness, 0, 0) &&
        set_rgb(field_effect, value.effect, 0) &&
        set_rgb(field_speed, value.speed, 0) &&
        set_rgb(field_color, value.hue, value.sat) &&
        set_rgb(field_brightness, value.brightness, 0);
}

static bool same_color_effect(RGB a, RGB b) {
    return a.effect == b.effect && a.speed == b.speed && a.hue == b.hue && a.sat == b.sat;
}

static bool probe(void) {
    uint8_t version[report_size] = {1}, master[report_size] = {via_get, 5, 1, 0};
    if (!exchange(version, 1)) return failed("communication");
    if (reply[1] != 0 || reply[2] != 12) return failed("protocol");
    if (!exchange(master, 4)) return failed("communication");
    if (reply[4] > 1) return failed("protocol");
    status = reply[4] ? "ready" : "disabled";
    return true;
}

static void close_keyboard(void) {
    if (keyboard) {
        IOHIDDeviceUnscheduleFromRunLoop(keyboard, CFRunLoopGetCurrent(), report_mode);
        IOHIDDeviceClose(keyboard, kIOHIDOptionsTypeNone);
        CFRelease(keyboard);
        keyboard = NULL;
    }
    registry_id = 0;
    serial[0] = '\0';
    verified_scene = false;
}

static bool store_recovery(void) {
    if (recovery_fd < 0) return true;
    if (!serial[0]) return false;
    unlinkat(recovery_fd, recovery_temp, 0);
    int fd = openat(recovery_fd, recovery_temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = write(fd, &recovery, sizeof(recovery)) == sizeof(recovery) && fsync(fd) == 0;
    if (close(fd)) ok = false;
    if (ok) ok = renameat(recovery_fd, recovery_temp, recovery_fd, recovery_name) == 0;
    if (!ok) unlinkat(recovery_fd, recovery_temp, 0);
    return ok;
}

static bool load_recovery(void) {
    if (recovery_fd < 0) return true;
    int fd = openat(recovery_fd, recovery_name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT;
    struct stat info;
    bool ok = !fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
        info.st_size == sizeof(recovery) && read(fd, &recovery, sizeof(recovery)) == sizeof(recovery) &&
        recovery.version == 1 && recovery.original.effect <= 29 &&
        memchr(recovery.serial, '\0', sizeof(recovery.serial)) && recovery.serial[0] &&
        memchr(recovery.boot_uuid, '\0', sizeof(recovery.boot_uuid));
    close(fd);
    have_recovery = ok;
    return ok;
}

static bool clear_recovery(void) {
    if (recovery_fd >= 0 && unlinkat(recovery_fd, recovery_name, 0) && errno != ENOENT) return false;
    have_recovery = false;
    verified_scene = false;
    return true;
}

static bool recovery_matches(void) {
    return have_recovery && registry_id == recovery.registry_id &&
        strcmp(serial, recovery.serial) == 0 && strcmp(boot_uuid, recovery.boot_uuid) == 0;
}

static bool restore_rgb(void) {
    RGB original = recovery.original, actual;
    if (!read_rgb(&actual)) return false;
    if (!same_color_effect(original, actual) || actual.brightness != original.brightness) {
        /* A missing acknowledgement does not tell us whether its write took effect. */
        set_rgb(field_brightness, 0, 0);
        set_rgb(field_effect, original.effect, 0);
        set_rgb(field_speed, original.speed, 0);
        set_rgb(field_color, original.hue, original.sat);
        set_rgb(field_brightness, original.brightness, 0);
        if (!read_rgb(&actual)) return false;
    }
    if (!same_color_effect(original, actual)) return false;
    /* A previously observed hardware step can require a slightly higher input to restore. */
    for (unsigned delta = 1; actual.brightness < original.brightness && delta <= 2 &&
            original.brightness + delta <= UINT8_MAX; ++delta) {
        set_rgb(field_brightness, original.brightness + delta, 0);
        if (!read_rgb(&actual)) return false;
    }
    return same_color_effect(original, actual) && actual.brightness == original.brightness;
}

void device_set_recovery_dir(const char *path) {
    if (!notification_port) snprintf(recovery_dir, sizeof(recovery_dir), "%s", path ? path : "");
}

bool device_start(int notify_fd) {
    if (notification_port) return true;
    if (notify_fd < 0) goto fail;
    if (recovery_dir[0]) {
        size_t length = sizeof(boot_uuid);
        struct stat info;
        recovery_fd = open(recovery_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (recovery_fd < 0 || fstat(recovery_fd, &info) || info.st_uid != geteuid() ||
            (info.st_mode & 077) || sysctlbyname("kern.bootsessionuuid", boot_uuid, &length, NULL, 0) ||
            !load_recovery()) goto fail;
    }
    if (!notification_queue) notification_queue = dispatch_queue_create("YUANkeyboard.hotplug", NULL);
    if (!notification_queue) goto fail;
    notification_port = IONotificationPortCreate(kIOMainPortDefault);
    if (!notification_port) goto fail;
    NotificationConfig config = {.fd = notify_fd};
    dispatch_sync_f(notification_queue, &config, set_notification_fd);
    if (!register_hotplug(kIOFirstPublishNotification, &added, config.generation) ||
        !register_hotplug(kIOTerminatedNotification, &removed, config.generation)) goto fail;
    IONotificationPortSetDispatchQueue(notification_port, notification_queue);
    return true;

fail:
    device_stop();
    return failed("startup");
}

bool device_refresh(void) {
    if (!notification_port) return false;
    // A stale HID handle can survive sleep with an unchanged registry ID.
    // Keep the original scene snapshot until its device identity is checked.
    if (!strcmp(status, "error")) close_keyboard();
    CFMutableDictionaryRef match = match_keyboard();
    io_iterator_t iterator = 0;
    if (!match || IOServiceGetMatchingServices(kIOMainPortDefault, match, &iterator) != KERN_SUCCESS) {
        close_keyboard();
        return failed("discovery");
    }
    io_service_t service = IOIteratorNext(iterator);
    bool multiple = drain_iterator(iterator);
    IOObjectRelease(iterator);
    if (!service || multiple) {
        if (service) IOObjectRelease(service);
        close_keyboard();
        status = multiple ? "multiple" : "disconnected";
        return false;
    }

    uint64_t id = 0;
    IORegistryEntryGetRegistryEntryID(service, &id);
    if (keyboard && id == registry_id) {
        IOObjectRelease(service);
        if (verified_scene) return true;
    } else {
        close_keyboard();
        keyboard = id ? IOHIDDeviceCreate(NULL, service) : NULL;
        IOObjectRelease(service);
        if (!keyboard || IOHIDDeviceOpen(keyboard, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
            if (keyboard) CFRelease(keyboard);
            keyboard = NULL;
            return failed("open");
        }
        registry_id = id;
        CFTypeRef usb_serial = IOHIDDeviceGetProperty(keyboard, CFSTR(kIOHIDSerialNumberKey));
        if (usb_serial && CFGetTypeID(usb_serial) == CFStringGetTypeID() &&
            !CFStringGetCString(usb_serial, serial, sizeof(serial), kCFStringEncodingASCII)) serial[0] = '\0';
        IOHIDDeviceRegisterInputReportCallback(keyboard, input, sizeof(input), on_report, NULL);
        IOHIDDeviceScheduleWithRunLoop(keyboard, CFRunLoopGetCurrent(), report_mode);
    }
    if (!probe()) {
        close_keyboard();
        return false;
    }
    if (have_recovery && (!recovery_matches() ? !clear_recovery() : !device_restore())) {
        return failed("restore");
    }
    return strcmp(status, "ready") == 0;
}

const char *device_status(void) {
    return status;
}

bool device_apply(uint8_t hue, uint8_t sat, uint8_t brightness, uint8_t speed, bool solid) {
    if (!keyboard) return false;
    RGB value = {brightness, solid ? 1 : 5, speed, hue, sat};
    if (verified_scene && same_color_effect(value, current_scene) &&
        value.brightness == current_scene.brightness) return true;
    if (have_recovery && !verified_scene && !device_restore()) return false;
    if (!have_recovery) {
        if (!probe() || strcmp(status, "ready") != 0) return false;
        memset(&recovery, 0, sizeof(recovery));
        recovery.version = 1;
        recovery.registry_id = registry_id;
        memcpy(recovery.boot_uuid, boot_uuid, sizeof(boot_uuid));
        memcpy(recovery.serial, serial, sizeof(serial));
        if (!read_rgb(&recovery.original)) return failed("communication");
        if (recovery.original.effect > 29) return failed("protocol");
        if (!store_recovery()) return failed("snapshot");
        have_recovery = true;
    }
    RGB actual;
    bool exchanged = write_rgb(value) && read_rgb(&actual);
    if (exchanged && same_color_effect(value, actual) &&
        actual.brightness <= value.brightness && value.brightness - actual.brightness <= 2) {
        current_scene = value;
        verified_scene = true;
        status = "ready";
        return true;
    }
    if (!device_restore()) return false;
    return failed(exchanged ? "verification" : "communication");
}

bool device_restore(void) {
    if (!have_recovery) return true;
    if (!keyboard || !recovery_matches()) return false;
    verified_scene = false;
    if (!restore_rgb() || !clear_recovery()) {
        return failed("restore");
    }
    return true;
}

void device_sleep(void) {
    // Keep hotplug notifications and the on-disk recovery record if the USB
    // bus has already powered down. Revalidate the device identity on wake.
    sleep_deadline=clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)+400*NSEC_PER_MSEC;
    device_restore();
    sleep_deadline=0;
    close_keyboard();
    status="disconnected";
}

void device_stop(void) {
    device_restore();
    close_keyboard();
    if (notification_port) {
        NotificationConfig config = {.fd = -1};
        dispatch_sync_f(notification_queue, &config, set_notification_fd);
        if (added) IOObjectRelease(added);
        if (removed) IOObjectRelease(removed);
        added = removed = 0;
        IONotificationPortDestroy(notification_port);
        notification_port = NULL;
    }
    if (recovery_fd >= 0) close(recovery_fd);
    recovery_fd = -1;
    status = "disconnected";
}
