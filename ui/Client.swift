import Foundation

struct Light: Equatable, Codable {
    var hue: Int
    var sat: Int
    var brightness: Int
    var speed: Int
    var seconds: Int
    var dim: Int

    var fields: String {
        [hue, sat, brightness, speed, seconds, dim].map(String.init).joined(separator: " ")
    }
}
struct Session: Codable, Equatable {
    let id: String
    let state: String
}
struct Snapshot: Codable {
    var device: String
    var paused: Bool
    var active: String
    var source: Bool
    var lights: [String:Light]
    var sessions: [Session]
    var preview: Bool
}

// The helper handles the private socket and duplicate-process protection.
// Serialize requests so a late preview cannot override a save or close.
@MainActor enum Client {
    static let defaults: [String: Light] = [
        "running": Light(hue: 148, sat: 153, brightness: 153, speed: 125, seconds: 3, dim: 48),
        "waiting": Light(hue: 30, sat: 240, brightness: 204, speed: 160, seconds: 3, dim: 48),
        "done": Light(hue: 85, sat: 220, brightness: 153, speed: 80, seconds: 5, dim: 51),
        "error": Light(hue: 0, sat: 240, brightness: 180, speed: 95, seconds: 10, dim: 60)
    ]
    private static let queue = DispatchQueue(label: "app.yuankeyboard.local")
    private nonisolated static func invoke(_ line: String) -> Data? {
        guard let executable = Bundle.main.executableURL else { return nil }
        let p = Process()
        p.executableURL = executable.deletingLastPathComponent().appendingPathComponent("yk-core")
        p.arguments = line == "start" ? ["start"] : ["ctl", line]
        let out = Pipe()
        p.standardInput = FileHandle.nullDevice
        p.standardOutput = out
        p.standardError = FileHandle.nullDevice
        do { try p.run() } catch { return nil }
        let data = out.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        return p.terminationStatus == 0 ? data : nil
    }
    static func status(_ reply: @escaping (Snapshot?) -> Void) {
        queue.async {
            let value = invoke("status").flatMap { try? JSONDecoder().decode(Snapshot.self, from: $0) }
            DispatchQueue.main.async { reply(value) }
        }
    }
    static func command(_ line: String, _ reply: @escaping (Bool) -> Void) {
        queue.async {
            let ok = invoke(line) != nil
            DispatchQueue.main.async { reply(ok) }
        }
    }
    static func save(_ lights: [String:Light], _ reply: @escaping (Bool) -> Void) {
        let data = ["running","waiting","done","error"].compactMap { lights[$0]?.fields }
        guard data.count == 4 else { reply(false); return }
        command("save " + data.joined(separator: " "), reply)
    }
    private static var requestedPreview = false
    static func preview(_ key: String, _ light: Light, _ reply: @escaping (Bool) -> Void) {
        requestedPreview = true
        command("preview \(key) \(light.fields)", reply)
    }
    static func closePreview() {
        if requestedPreview {
            queue.sync { _ = invoke("cancelpreview") }
            requestedPreview = false
        }
    }
}
