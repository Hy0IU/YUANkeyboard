import Foundation
import ServiceManagement

// Local ad-hoc builds can register a bundled agent successfully yet fail
// its launch constraint at login. Use the user's standard LaunchAgents folder.
enum LoginItem {
    private static let previous = SMAppService.agent(plistName: "app.yuankeyboard.background.plist")
    private static let label = "app.yuankeyboard.login"
    private static let domain = "gui/\(getuid())"
    private static let file = FileManager.default.homeDirectoryForCurrentUser
        .appendingPathComponent("Library/LaunchAgents/\(label).plist")
    private static var installed: Bool { FileManager.default.fileExists(atPath: file.path) }

    static func configuration(bundle: URL) throws -> Data {
        let core = bundle.appendingPathComponent("Contents/MacOS/yk-core")
        guard FileManager.default.isExecutableFile(atPath: core.path) else {
            throw CocoaError(.fileNoSuchFile)
        }
        let plist: [String:Any] = [
            "Label":label, "ProgramArguments":[core.path,"serve"],
            "AssociatedBundleIdentifiers":["app.yuankeyboard.settings"],
            "RunAtLoad":true, "KeepAlive":false
        ]
        return try PropertyListSerialization.data(fromPropertyList: plist, format: .xml, options: 0)
    }

    static var status: SMAppService.Status {
        guard FileManager.default.isExecutableFile(atPath: Bundle.main.bundleURL
            .appendingPathComponent("Contents/MacOS/yk-core").path) else { return .notFound }
        if installed {
            let result = SMAppService.statusForLegacyPlist(at: file)
            if result == .requiresApproval || result == .enabled { return result }
            // The background items database can lag behind a successful bootstrap.
            return (try? launchctl("print",domain + "/" + label)) == true ? .enabled : .notRegistered
        }
        return previous.status == .requiresApproval ? .requiresApproval : .notRegistered
    }

    private static func launchctl(_ arguments: String...) throws -> Bool {
        let task = Process()
        task.executableURL = URL(fileURLWithPath: "/bin/launchctl")
        task.arguments = arguments
        task.standardOutput = FileHandle.nullDevice
        task.standardError = FileHandle.nullDevice
        try task.run()
        task.waitUntilExit()
        return task.terminationStatus == 0
    }

    private static func unload() throws {
        let job = domain + "/" + label
        if try launchctl("print",job), try !launchctl("bootout",job) {
            throw CocoaError(.fileWriteUnknown)
        }
    }

    static func startRegisteredJob(bundle: URL) -> Bool {
        guard let current = try? Data(contentsOf: file),
              current == (try? configuration(bundle: bundle)) else { return false }
        return (try? launchctl("kickstart",domain + "/" + label)) == true
    }

    static func setEnabled(_ enabled: Bool) throws {
        if !enabled {
            if installed {
                try unload()
                try FileManager.default.removeItem(at: file)
            }
            if previous.status == .enabled || previous.status == .requiresApproval {
                try previous.unregister()
            }
            return
        }
        let data = try configuration(bundle: Bundle.main.bundleURL)
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(),
                                                withIntermediateDirectories: true)
        if installed { try unload() }
        try data.write(to: file, options: .atomic)
        if try !launchctl("bootstrap",domain,file.path),
           try !launchctl("print",domain + "/" + label), status != .requiresApproval {
            throw CocoaError(.fileWriteUnknown)
        }
        if previous.status == .enabled { try previous.unregister() }
    }

    // Carry forward only explicit opt-in. Never override system approval
    // or an intentional stop by restarting a correctly installed job.
    static func refreshIfNeeded() throws {
        if installed {
            guard status != .requiresApproval else { return }
            if try Data(contentsOf: file) != configuration(bundle: Bundle.main.bundleURL) {
                try setEnabled(true)
            } else if previous.status == .enabled {
                try previous.unregister()
            }
        } else if previous.status == .enabled {
            try setEnabled(true)
        }
    }
}
