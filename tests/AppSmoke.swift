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
        print("Swift settings ↔ bundled C service passed")
    }
}
