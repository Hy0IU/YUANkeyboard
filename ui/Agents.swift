import AppKit

enum AgentIcon: String {
    case codex, opencode, claude, gemini, cursor

    func image(for appearance: NSAppearance) -> NSImage? {
        let light = appearance.bestMatch(from: [.aqua, .darkAqua]) == .aqua
        let name = self == .opencode && light ? "opencode-light" : rawValue
        guard let url = Bundle.main.url(forResource: name, withExtension: "png", subdirectory: "AgentIcons")
        else { return nil }
        return NSImage(contentsOf: url)
    }
}

final class AgentIconView: NSImageView {
    private let agent: AgentIcon

    init(_ agent: AgentIcon) {
        self.agent = agent
        super.init(frame: .zero)
        imageScaling = .scaleProportionallyUpOrDown
        updateImage()
    }

    required init?(coder: NSCoder) { nil }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateImage()
    }

    private func updateImage() {
        image = agent.image(for: effectiveAppearance) ??
            NSImage(systemSymbolName: "terminal", accessibilityDescription: nil)
    }
}

enum AgentSoftware {
    static let candidates: [(name: String, commands: [String], icon: AgentIcon)] = [
        ("Claude Code", ["claude"], .claude),
        ("Gemini CLI", ["gemini"], .gemini),
        ("Cursor CLI", ["cursor-agent"], .cursor),
    ]

    static var codexInstalled: Bool {
        let apps = ["/Applications", NSHomeDirectory() + "/Applications"]
        return hasCommand("codex") || apps.contains { directory in
            let files = FileManager.default
            return files.isExecutableFile(atPath: directory + "/Codex.app/Contents/MacOS/Codex") ||
                files.isExecutableFile(atPath: directory + "/ChatGPT.app/Contents/Resources/codex-cli/CodexCLI.app/Contents/MacOS/codex")
        }
    }

    static func hasCommand(_ name: String) -> Bool {
        let home = NSHomeDirectory()
        let path = ProcessInfo.processInfo.environment["PATH"] ?? ""
        let common = ["/opt/homebrew/bin", "/usr/local/bin", "/opt/local/bin",
                      home + "/.local/bin", home + "/.opencode/bin", home + "/.bun/bin"]
        let candidates = path.split(separator: ":").map(String.init) + common
        return candidates.contains {
            $0.hasPrefix("/") && FileManager.default.isExecutableFile(atPath: $0 + "/" + name)
        }
    }
}

enum OpenCodeIntegration {
    private static var configDirectory: URL {
        let xdg = ProcessInfo.processInfo.environment["XDG_CONFIG_HOME"] ?? ""
        let base = xdg.hasPrefix("/") ? xdg : NSHomeDirectory() + "/.config"
        return URL(fileURLWithPath: base, isDirectory: true).appendingPathComponent("opencode/plugins")
    }

    private static var destination: URL {
        configDirectory.appendingPathComponent("yuankeyboard-opencode", isDirectory: true)
    }

    private static let entries: Set<String> = ["index.js", "tui.js"]
    private static let marker = "// YUANkeyboard OpenCode integration."

    static var installed: Bool {
        guard (try? destination.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) == false,
              let files = try? FileManager.default.contentsOfDirectory(atPath: destination.path),
              Set(files) == entries,
              let index = try? String(contentsOf: destination.appendingPathComponent("index.js"), encoding: .utf8)
        else { return false }
        return index.hasPrefix(marker)
    }

    static func setEnabled(_ enable: Bool) throws {
        let files = FileManager.default
        if !enable {
            guard installed else { throw CocoaError(.fileNoSuchFile) }
            try files.removeItem(at: destination)
            return
        }
        guard !installed else { return }
        guard let source = Bundle.main.resourceURL?.appendingPathComponent("OpenCodeIntegration"),
              let contents = try? files.contentsOfDirectory(atPath: source.path),
              Set(contents) == entries else { throw CocoaError(.fileNoSuchFile) }
        try files.createDirectory(at: configDirectory, withIntermediateDirectories: true)
        let staging = configDirectory.appendingPathComponent(".yuankeyboard-" + UUID().uuidString)
        try files.copyItem(at: source, to: staging)
        defer { try? files.removeItem(at: staging) }
        // An unrelated plugin at the destination is never overwritten.
        try files.moveItem(at: staging, to: destination)
    }
}
