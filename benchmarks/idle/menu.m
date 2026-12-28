#import <AppKit/AppKit.h>
#import "listener.h"
int main(void) {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        NSStatusItem *item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        item.button.title = @"YK";
        NSMenu *menu = [[NSMenu alloc] init];
        [menu addItemWithTitle:@"Idle" action:NULL keyEquivalent:@""];
        [menu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@""];
        item.menu = menu;
        listenForState();
        [app run];
        [NSStatusBar.systemStatusBar removeStatusItem:item];
    }
}
