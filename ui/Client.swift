import Foundation
import SQLite3

struct Light: Equatable, Codable {
    var hue: Int
    var sat: Int
    var brightness: Int
    var speed: Int
    var seconds: Int
    var dim: Int
    var idleSeconds: Int? = nil

    var idleExtension: Int {
        get { idleSeconds ?? 30 }
        set { idleSeconds = newValue }
    }

    var fields: String {
        [hue, sat, brightness, speed, seconds, dim].map(String.init).joined(separator: " ")
    }
}
struct Session: Codable, Equatable {
    let id: String
    let state: String
    var priority: String? = nil
    var client: String? = nil
    var isCLI: Bool { client == "cli" || client == "opencode" }
    var agentID: String { client == "opencode" ? "opencode" : "codex" }
    var sourceLabel: String {
        if client == "opencode" { return "OpenCode CLI" }
        return isCLI ? "Codex CLI" : "Codex Desktop"
    }
    var shortID: String {
        id.count > 15 ? String(id.prefix(8)) + "…" + String(id.suffix(5)) : id
    }
}
struct Snapshot: Codable, Equatable {
    var device: String
    var paused: Bool
    var active: String
    var source: Bool
    var lights: [String:Light]
    var sessions: [Session]
    var preview: Bool
    var sidebar: String? = nil
    var deviceIssue: String? = nil
    var powerMonitoring: Bool? = nil
    var openCodeConnected: Bool? = nil
    var agentLights: [String:Bool]? = nil

    func lightsEnabled(for agent: String) -> Bool { agentLights?[agent] ?? true }
    var sidebarAccessGranted: Bool {
        device != "sleeping" && ["off", "active", "unavailable"].contains(sidebar ?? "")
    }
}

// The helper handles the private socket and duplicate-process protection.
// Serialize requests so a late preview cannot override a save or close.
@MainActor enum Client {
    static let defaults: [String: Light] = [
        "running": Light(hue: 148, sat: 153, brightness: 153, speed: 125, seconds: 3, dim: 48),
        "waiting": Light(hue: 30, sat: 240, brightness: 204, speed: 160, seconds: 3, dim: 48),
        "done": Light(hue: 85, sat: 220, brightness: 153, speed: 80, seconds: 5, dim: 51, idleSeconds: 30),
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
    static func status(checkSidebar: Bool = false, _ reply: @escaping (Snapshot?) -> Void) {
        queue.async {
            let data = checkSidebar ? invoke("status-sidebar") ?? invoke("status") : invoke("status")
            let value = data.flatMap { try? JSONDecoder().decode(Snapshot.self, from: $0) }
            DispatchQueue.main.async { reply(value) }
        }
    }
    // Read only the displayed rows, on demand and off the main thread.
    static func titles(_ ids: [String], _ reply: @escaping ([String:String]) -> Void) {
        queue.async {
            let values = readTitles(ids)
            DispatchQueue.main.async { reply(values) }
        }
    }

    private nonisolated static func readTitles(_ ids: [String]) -> [String:String] {
        guard !ids.isEmpty else { return [:] }
        let root = ProcessInfo.processInfo.environment["CODEX_HOME"] ?? ""
        let base = root.isEmpty ? NSHomeDirectory() + "/.codex" : root
        var db: OpaquePointer?
        defer { sqlite3_close(db) }
        guard sqlite3_open_v2(base + "/state_5.sqlite", &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nil) == SQLITE_OK
        else { return [:] }
        var query: OpaquePointer?
        defer { sqlite3_finalize(query) }
        let sql = "SELECT coalesce(nullif(trim(name),''),title) FROM threads WHERE id=?1"
        guard sqlite3_prepare_v2(db, sql, -1, &query, nil) == SQLITE_OK ||
              sqlite3_prepare_v2(db, "SELECT title FROM threads WHERE id=?1", -1, &query, nil) == SQLITE_OK
        else { return [:] }
        var result: [String:String] = [:]
        for id in ids {
            defer { sqlite3_reset(query) }
            guard sqlite3_bind_text(query, 1, id, -1, unsafeBitCast(-1, to: sqlite3_destructor_type.self)) == SQLITE_OK,
                  sqlite3_step(query) == SQLITE_ROW, let raw = sqlite3_column_text(query, 0) else { continue }
            let name = String(cString: raw).split(whereSeparator: { $0.isNewline }).joined(separator: " ")
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if !name.isEmpty { result[id] = String(name.prefix(160)) }
        }
        return result
    }

    static func command(_ line: String, _ reply: @escaping (Bool) -> Void) {
        queue.async {
            let ok = invoke(line) != nil
            DispatchQueue.main.async { reply(ok) }
        }
    }

    static func restartBackground(_ reply: @escaping (Snapshot?) -> Void) {
        queue.async {
            let result = restartAndReadStatus()
            DispatchQueue.main.async { reply(result) }
        }
    }

    private nonisolated static func restartAndReadStatus() -> Snapshot? {
        func readStatus() -> Snapshot? {
            invoke("status-sidebar").flatMap { try? JSONDecoder().decode(Snapshot.self, from: $0) }
        }
        guard let previous = readStatus(), previous.device != "sleeping", !previous.preview,
              invoke("stop") != nil else { return nil }
        // The service replies before it closes its socket and releases the lock.
        for _ in 0..<50 {
            if invoke("status") == nil {
                let customHome = ProcessInfo.processInfo.environment["YK_HOME"]
                let launched = (customHome == nil || customHome == "") &&
                    LoginItem.startRegisteredJob(bundle: Bundle.main.bundleURL)
                if !launched && invoke("start") == nil { return nil }
                var restorePause = previous.paused
                for _ in 0..<50 {
                    if let snapshot = readStatus() {
                        if restorePause {
                            guard invoke("pause") != nil else { return nil }
                            restorePause = false
                        } else if snapshot.sidebar != "connecting" &&
                            (snapshot.source || snapshot.device == "ready") {
                            return snapshot
                        }
                    }
                    Thread.sleep(forTimeInterval: 0.05)
                }
                return readStatus()
            }
            Thread.sleep(forTimeInterval: 0.05)
        }
        return nil
    }
    static func save(_ lights: [String:Light], _ reply: @escaping (Bool) -> Void) {
        let data = ["running","waiting","done","error"].compactMap { lights[$0]?.fields }
        guard data.count == 4, let done = lights["done"] else { reply(false); return }
        command("save " + data.joined(separator: " ") + " \(done.idleExtension)", reply)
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
