import Foundation
// Run beside a copy of the bundled helper in an isolated test directory.
@main struct ClientSmokeTest {
    @MainActor static func send(_ command:String) async -> Bool {
        await withCheckedContinuation { continuation in
            Client.command(command) { continuation.resume(returning:$0) }
        }
    }
    @MainActor static func status() async -> Snapshot? {
        await withCheckedContinuation { continuation in
            Client.status { continuation.resume(returning:$0) }
        }
    }
    @MainActor static func main() async {
        precondition(ProcessInfo.processInfo.environment["YK_MOCK"]=="1")
        let started = await send("start")
        precondition(started)
        guard let initial=await status(), initial.lights==Client.defaults else {fatalError("unexpected defaults")}
        var lights=initial.lights
        lights["done"]?.seconds=4
        lights["done"]?.idleExtension=120
        let saved:Bool = await withCheckedContinuation { continuation in
            Client.save(lights) { continuation.resume(returning:$0) }
        }
        let after=await status()
        precondition(saved && after?.lights==lights)
        let previewed:Bool = await withCheckedContinuation { continuation in
            Client.preview("done",lights["done"]!) { continuation.resume(returning:$0) }
        }
        let snapshot=await status()
        precondition(previewed && snapshot?.preview==true)
        Client.closePreview()
        let final=await status()
        precondition(final?.preview==false)
        let names: [String:String] = await withCheckedContinuation { continuation in
            Client.titles(["a","b","missing"]) { continuation.resume(returning:$0) }
        }
        precondition(names == ["a":"显示名称","b":"标题"])
        let running = await send("event a running")
        let armed = await send("arm a")
        let before = await status()
        precondition(running && armed && before?.sessions.first?.priority == "armed")
        let done = await send("event a done")
        let pinned = await status()
        precondition(done && pinned?.active=="pinned" && pinned?.sessions.first?.priority=="held")
        precondition(Session(id:"01234567890123456789",state:"idle").shortID=="01234567…56789")
        let muted = await send("agent-lights opencode off")
        let paused = await send("pause")
        precondition(muted && paused)
        let restarted: Snapshot? = await withCheckedContinuation { continuation in
            Client.restartBackground { continuation.resume(returning:$0) }
        }
        precondition(restarted?.paused == true && restarted?.lights == lights)
        precondition(restarted?.lightsEnabled(for: "opencode") == false)
        precondition(restarted?.sidebarAccessGranted == true)
        precondition(restarted?.sessions.first?.priority == "held")
        print("Swift settings ↔ bundled C service passed")
    }
}
