#pragma once
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDManager.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t buffer[32], reply[32];
static int received;
static uint8_t expected[32];
static size_t expected_len;

static void on_report(void *context, IOReturn status, void *sender, IOHIDReportType type,
                      uint32_t id, uint8_t *data, CFIndex size) {
    (void)context; (void)sender;
    if (status == kIOReturnSuccess && type == kIOHIDReportTypeInput &&
        !id && size == sizeof(reply) && !received &&
        !memcmp(data, expected, expected_len)) {
        memcpy(reply, data, sizeof(reply));
        received = 1;
    }
}

static int exchange(IOHIDDeviceRef dev, const char *name, uint8_t packet[32], size_t prefix) {
    memcpy(expected, packet, prefix);
    expected_len = prefix;
    received = 0;
    IOReturn rc = IOHIDDeviceSetReport(dev, kIOHIDReportTypeOutput, 0, packet, 32);
    if (rc) { fprintf(stderr, "%s query failed (0x%x)\n", name, rc); return 0; }
    CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + 1;
    while (!received && CFAbsoluteTimeGetCurrent() < end)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
    if (!received || memcmp(packet, reply, prefix)) {
        fprintf(stderr, "%s: %s\n", name, !received ? "timeout" : "unexpected reply");
        return 0;
    }
    return 1;
}

static int with_keyboard(int (*run)(IOHIDDeviceRef)) {
    const void *keys[] = {CFSTR("VendorID"), CFSTR("ProductID"), CFSTR("PrimaryUsagePage"),
        CFSTR("PrimaryUsage"), CFSTR("MaxInputReportSize"), CFSTR("MaxOutputReportSize"), CFSTR("Transport")};
    int values[] = {0x5594, 0x0005, 0xff60, 0x61, 32, 32};
    const void *match[7];
    for (int i = 0; i < 6; ++i) match[i] = CFNumberCreate(NULL, kCFNumberIntType, &values[i]);
    match[6] = CFSTR("USB");
    CFDictionaryRef filter = CFDictionaryCreate(NULL, keys, match, 7, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    IOHIDManagerRef manager = IOHIDManagerCreate(NULL, 0);
    IOHIDManagerSetDeviceMatching(manager, filter);
    CFRelease(filter);
    for (int i = 0; i < 6; ++i) CFRelease(match[i]);
    CFSetRef devices = IOHIDManagerCopyDevices(manager);
    if (!devices || CFSetGetCount(devices) != 1) {
        fprintf(stderr, "Expected exactly one USB EC BM60 VIA interface.\n"); return 1;
    }
    const void *item;
    CFSetGetValues(devices, &item);
    IOHIDDeviceRef dev = (IOHIDDeviceRef)item;
    IOReturn rc = IOHIDDeviceOpen(dev, kIOHIDOptionsTypeNone);
    if (rc) { fprintf(stderr, "Cannot open VIA interface (0x%x)\n", rc); return 1; }
    IOHIDDeviceRegisterInputReportCallback(dev, buffer, sizeof(buffer), on_report, NULL);
    IOHIDDeviceScheduleWithRunLoop(dev, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    int ok = run(dev);
    IOHIDDeviceUnscheduleFromRunLoop(dev, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    IOHIDDeviceClose(dev, 0);
    CFRelease(devices);
    CFRelease(manager);
    return ok ? 0 : 1;
}
