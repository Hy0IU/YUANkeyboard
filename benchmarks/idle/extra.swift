import SwiftUI
@main
struct MenuTest: App {
    init() {
        NSApplication.shared.setActivationPolicy(.accessory)
        listenForState()
    }
    var body: some Scene {
        MenuBarExtra("YK") {
            Text("Idle")
            Button("Quit") { NSApplication.shared.terminate(nil) }
        }
    }
}
