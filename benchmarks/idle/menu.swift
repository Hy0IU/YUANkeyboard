import AppKit
let app = NSApplication.shared
app.setActivationPolicy(.accessory)
let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
item.button?.title = "YK"
let menu = NSMenu()
menu.addItem(withTitle: "Idle", action: nil, keyEquivalent: "")
menu.addItem(withTitle: "Quit", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "")
item.menu = menu
listenForState()
withExtendedLifetime(item) { app.run() }
