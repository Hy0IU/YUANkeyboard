import AppKit
import Carbon.HIToolbox
import ServiceManagement

// Route Return before AppKit gives it to the field editor or focused slider.
// Only the light settings page installs an action. Leave IME confirmation alone.
private final class SettingsWindow: NSWindow {
    var saveOnReturn: (() -> Void)?

    override func sendEvent(_ event: NSEvent) {
        if event.type == .keyDown, let saveOnReturn, attachedSheet == nil,
           event.keyCode == kVK_Return || event.keyCode == kVK_ANSI_KeypadEnter,
           event.modifierFlags.intersection([.command, .control, .option, .shift]).isEmpty,
           (firstResponder as? NSTextView)?.hasMarkedText() != true {
            if !event.isARepeat { saveOnReturn() }
            return
        }
        super.sendEvent(event)
    }
}

private enum Page: String, CaseIterable {
    case overview = "概览"
    case agents = "Agent"
    case lights = "灯效"
    case sessions = "会话"

    var symbol: String {
        switch self {
        case .overview: "rectangle.grid.2x2"
        case .agents: "terminal"
        case .lights: "lightbulb"
        case .sessions: "bubble.left.and.bubble.right"
        }
    }
}

private struct LightState {
    let name: String
    let symbol: String
    let tone: NSColor

    static let order = ["running", "waiting", "done", "error"]

    static func named(_ key: String) -> LightState {
        switch key {
        case "running": LightState(name: "执行中", symbol: "waveform", tone: accent)
        case "waiting": LightState(name: "等待交互", symbol: "hourglass", tone: .systemOrange)
        case "pinned": LightState(name: "重要会话已完成", symbol: "pin.fill", tone: .systemGreen)
        case "done": LightState(name: "执行完成", symbol: "checkmark.circle", tone: .systemGreen)
        case "extended": LightState(name: "完成待查看 · 延长常亮", symbol: "checkmark.circle", tone: .systemGreen)
        case "unread": LightState(name: "完成待查看", symbol: "checkmark.circle", tone: .systemGreen)
        case "error": LightState(name: "执行异常", symbol: "exclamationmark.circle", tone: .systemRed)
        case "errorUnread": LightState(name: "异常待查看", symbol: "exclamationmark.circle", tone: .systemRed)
        default: LightState(name: "空闲", symbol: "moon", tone: .secondaryLabelColor)
        }
    }
}

@MainActor
private final class Settings: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private let window = SettingsWindow(contentRect: CGRect(x: 0, y: 0, width: 876, height: 626),
                                  styleMask: [.titled, .closable, .miniaturizable, .resizable],
                                  backing: .buffered, defer: false)
    private let body = NSView()
    private let sidebarStatus = label("正在连接…", size: 11, color: .secondaryLabelColor)
    private let notice = label("", size: 12, color: .secondaryLabelColor)
    private var navigation: [Page: Choice] = [:]
    private var loginStatus: SMAppService.Status = .notRegistered
    private var page: Page = .overview
    private var lightKey = "running"
    private var snapshot: Snapshot?
    private var titles: [String:String] = [:]
    private var requestedIDs: [String] = []
    private var lastTitleQuery = Date.distantPast
    private var firstStatus = true
    private var isRefreshing = false
    private var isBusy = false
    private var sidebarAccessRequested = false
    private var isPreviewing = false
    private var previewTimer: Timer?
    private var previewSending = false
    private var previewDirty = false
    private var savedLights = Client.defaults
    private var draftLights = Client.defaults
    private var refreshTimer: Timer?
    private var lightFields: [NumberField] = []
    private weak var saveButton: Button?
    private weak var previewButton: Button?
    private weak var stopPreviewButton: Button?
    private weak var activeColorWell: ColorWell?
    private weak var pageScroll: NSScrollView?

    func applicationDidFinishLaunching(_ notification: Notification) {
        window.title = "YUANkeyboard"
        window.contentMinSize = NSSize(width: 796, height: 540)
        window.delegate = self
        window.isReleasedWhenClosed = false
        window.center()
        setupInterface()
#if !UI_TEST
        do { try LoginItem.refreshIfNeeded() }
        catch { notice.stringValue = "登录项更新失败，请重新开启登录时自动启动。" }
#endif
        loginStatus = LoginItem.status
        render()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        refresh()
        refreshTimer = Timer.scheduledTimer(timeInterval: 2, target: self,
                                            selector: #selector(refresh), userInfo: nil, repeats: true)
        refreshTimer?.tolerance = 0.4
    }

    func applicationDidBecomeActive(_ notification: Notification) {
        let current = LoginItem.status
        if current != loginStatus {
            loginStatus = current
            if page == .overview { render() }
        }
        if page == .agents || page == .sessions { refresh() }
    }

    func windowWillClose(_ notification: Notification) {
        NSApp.terminate(nil)
    }

    func applicationWillTerminate(_ notification: Notification) {
        refreshTimer?.invalidate()
        cancelUpdates()
        Client.closePreview()
    }

    private func setupInterface() {
        let sidebar = NSVisualEffectView()
        sidebar.material = .sidebar
        sidebar.blendingMode = .behindWindow
        sidebar.state = .followsWindowActiveState
        sidebar.translatesAutoresizingMaskIntoConstraints = false
        sidebar.widthAnchor.constraint(equalToConstant: 186).isActive = true

        let appIcon = NSImageView()
        let iconFile = Bundle.main.object(forInfoDictionaryKey: "CFBundleIconFile") as? String
        appIcon.image = iconFile.flatMap { Bundle.main.url(forResource: $0, withExtension: nil) }
            .flatMap { NSImage(contentsOf: $0) } ?? NSApp.applicationIconImage
        appIcon.imageScaling = .scaleProportionallyUpOrDown
        NSLayoutConstraint.activate([
            appIcon.widthAnchor.constraint(equalToConstant: 34),
            appIcon.heightAnchor.constraint(equalToConstant: 34)
        ])
        let brand = stack(.vertical, 2, [
            label("YUANkeyboard", weight: .semibold),
            label("EM60 状态灯", size: 11, color: .secondaryLabelColor)
        ])
        let identity = stack(.horizontal, 7, [appIcon, brand])
        let items = Page.allCases.map { destination in
            let button = Choice(destination.rawValue, symbol: destination.symbol) { [weak self] in
                self?.select(destination)
            }
            navigation[destination] = button
            return button
        }
        let nav = stack(.vertical, 4, items)
        for item in items {
            item.widthAnchor.constraint(equalTo: nav.widthAnchor).isActive = true
        }
        let status = stack(.horizontal, 6, [icon("circle.fill", color: accent, size: 7), sidebarStatus])
        let sideContents = stack(.vertical, 16, [identity, nav, gap(), status])
        pin(sideContents, in: sidebar, horizontal: 12, vertical: 18)
        nav.widthAnchor.constraint(equalTo: sideContents.widthAnchor).isActive = true

        let divider = NSBox()
        divider.boxType = .separator
        let root = NSView()
        for view in [sidebar, divider, body] {
            view.translatesAutoresizingMaskIntoConstraints = false
            root.addSubview(view)
            NSLayoutConstraint.activate([
                view.topAnchor.constraint(equalTo: root.topAnchor),
                view.bottomAnchor.constraint(equalTo: root.bottomAnchor)
            ])
        }
        NSLayoutConstraint.activate([
            sidebar.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            sidebar.trailingAnchor.constraint(equalTo: divider.leadingAnchor),
            divider.widthAnchor.constraint(equalToConstant: 1),
            divider.trailingAnchor.constraint(equalTo: body.leadingAnchor),
            body.trailingAnchor.constraint(equalTo: root.trailingAnchor)
        ])
        window.contentView = root

        let menuBar = NSMenu()
        let appItem = NSMenuItem()
        menuBar.addItem(appItem)
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "退出 YUANkeyboard", action: #selector(NSApplication.terminate(_:)),
                        keyEquivalent: "q")
        appItem.submenu = appMenu
        let editItem = NSMenuItem()
        menuBar.addItem(editItem)
        let editMenu = NSMenu(title: "编辑")
        editMenu.addItem(withTitle: "剪切", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        editMenu.addItem(withTitle: "粘贴", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        editMenu.addItem(withTitle: "全选", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        editMenu.addItem(withTitle: "复制", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        editItem.submenu = editMenu
        let windowItem = NSMenuItem()
        menuBar.addItem(windowItem)
        let windowMenu = NSMenu(title: "窗口")
        windowMenu.addItem(withTitle: "关闭窗口", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        windowItem.submenu = windowMenu
        NSApp.mainMenu = menuBar
    }

    private func select(_ destination: Page) {
        guard destination != page else { return }
        page = destination
        titles.removeAll()
        requestedIDs.removeAll()
        lastTitleQuery = .distantPast
        refreshTitles()
        notice.stringValue = ""
        render(preserveScroll: false)
        if destination == .agents { refresh() }
    }

    private func refreshTitles() {
        guard page == .sessions else { return }
        let ids = snapshot?.sessions.map(\.id) ?? []
        guard requestedIDs != ids || Date().timeIntervalSince(lastTitleQuery) >= 15 else { return }
        requestedIDs = ids
        lastTitleQuery = Date()
        Client.titles(ids) { [weak self] values in
            guard let self, self.page == .sessions, self.requestedIDs == ids, values != self.titles else { return }
            self.titles = values
            self.render()
        }
    }

    @objc private func refresh() {
        guard !isRefreshing else { return }
        isRefreshing = true
        let checkSidebar = page == .sessions || page == .agents
        Client.status(checkSidebar: checkSidebar) { [weak self] result in
            guard let self else { return }
            let connectionChanged = (self.snapshot == nil) != (result == nil)
            let draftIsClean = self.draftLights == self.savedLights
            let changed = result != self.snapshot
            self.isRefreshing = false
            self.snapshot = result
            if checkSidebar, result?.sidebarAccessGranted == true, self.sidebarAccessRequested {
                self.sidebarAccessRequested = false
                self.notice.stringValue = "辅助功能权限已生效。"
            }
            self.refreshTitles()
            if self.isPreviewing && result?.preview != true && self.notice.stringValue.hasPrefix("正在预览") {
                self.notice.stringValue = "预览已结束。"
            }
            self.isPreviewing = result?.preview == true
            var lightsChanged = false
            if let actual = result?.lights, actual != self.savedLights {
                if draftIsClean {
                    self.draftLights = actual
                    lightsChanged = true
                }
                self.savedLights = actual
            }
            let first = self.firstStatus
            self.firstStatus = false
            self.sidebarStatus.stringValue = self.serviceName
            if self.page == .lights ? (lightsChanged || first || connectionChanged) : first || changed || lightsChanged {
                self.render()
            }
            self.updateLightButtons()
        }
    }

    private var serviceName: String {
        if firstStatus && snapshot == nil { return "正在连接…" }
        guard let snapshot else { return "后台已停止" }
        if snapshot.device == "sleeping" { return "系统休眠中" }
        return snapshot.paused ? "联动已暂停" : "后台运行中"
    }

    private var deviceName: String {
        switch snapshot?.device {
        case "sleeping": "等待系统唤醒"
        case "ready": "EM60 已连接"
        case "disconnected": "等待连接 EM60"
        case "disabled": "键盘灯光已关闭"
        case "multiple": "检测到多个兼容设备"
        case "error": "正在重新连接 EM60"
        default: "等待后台启动"
        }
    }

    private func render(preserveScroll: Bool = true) {
        let scrollPosition = preserveScroll ? pageScroll?.contentView.bounds.origin : nil
        if activeColorWell?.isActive == true { activeColorWell?.deactivate() }
        navigation.forEach { $0.value.chosen = $0.key == page }
        window.saveOnReturn = nil
        lightFields.removeAll()
        body.subviews.forEach { $0.removeFromSuperview() }
        let content: NSView
        switch page {
        case .overview: content = overview()
        case .agents: content = agents()
        case .lights: content = lightSettings()
        case .sessions: content = sessions()
        }
        pin(content, in: body)
        if let scrollPosition, scrollPosition.y > 0, let pageScroll {
            body.layoutSubtreeIfNeeded()
            pageScroll.contentView.scroll(to: pageScroll.contentView.constrainBoundsRect(
                CGRect(origin: scrollPosition, size: pageScroll.contentView.bounds.size)
            ).origin)
            pageScroll.reflectScrolledClipView(pageScroll.contentView)
        }
    }

    private func section(_ title: String, detail: String) -> NSStackView {
        stack(.vertical, 4, [
            label(title, size: 28, weight: .semibold),
            label(detail, color: .secondaryLabelColor)
        ])
    }

    private func fullWidth(_ view: NSView, in stack: NSStackView) {
        view.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
    }

    private func scrollPage(_ content: NSView, footer: NSView? = nil) -> NSView {
        let scroll = NSScrollView()
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.scrollerStyle = .overlay
        scroll.translatesAutoresizingMaskIntoConstraints = false
        pageScroll = scroll
        let document = ScrollDocument()
        document.translatesAutoresizingMaskIntoConstraints = false
        scroll.documentView = document
        pin(content, in: document, horizontal: 27, vertical: 23)
        document.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor).isActive = true
        guard let footer else { return scroll }

        let line = NSBox()
        line.boxType = .separator
        let footerContainer = NSView()
        pin(footer, in: footerContainer, horizontal: 27, vertical: 12)
        let layout = stack(.vertical, 0, [scroll, line, footerContainer])
        for view in [scroll, line, footerContainer] {
            fullWidth(view, in: layout)
        }
        scroll.setContentHuggingPriority(.defaultLow, for: .vertical)
        scroll.setContentCompressionResistancePriority(.defaultLow, for: .vertical)
        return layout
    }

    private func loginRow() -> NSView {
        let toggle = NSSwitch()
        toggle.setAccessibilityLabel("登录时自动启动")
        toggle.target = self
        toggle.action = #selector(changeLoginSetting(_:))
        toggle.state = loginStatus == .enabled || loginStatus == .requiresApproval ? .on : .off
        let detail: String
        var controls = [NSView]()
        switch loginStatus {
        case .requiresApproval:
            detail = "尚未生效，请在系统设置中允许后台活动。"
            controls.append(Button("打开系统设置") { SMAppService.openSystemSettingsLoginItems() })
        case .notFound:
            detail = "未找到启动服务，请检查应用安装是否完整。"
            toggle.isEnabled = false
        case .enabled, .notRegistered:
            detail = "登录 Mac 后自动运行灯效后台，不打开设置窗口。"
        @unknown default:
            detail = "暂时无法读取系统登录项。"
            toggle.isEnabled = false
        }
        controls.append(toggle)
        return infoRow(symbol: "power", title: "登录时自动启动", detail: detail, controls: controls)
    }

    @objc private func changeLoginSetting(_ sender: NSSwitch) {
        let enable = sender.state == .on
        sender.isEnabled = false
        do {
            try LoginItem.setEnabled(enable)
            notice.stringValue = ""
        } catch {
            let code = (error as NSError).code
            notice.stringValue = "登录项更新失败（\(code)），请检查系统设置中的登录项与扩展。"
        }
        loginStatus = LoginItem.status
        if enable && loginStatus == .requiresApproval { notice.stringValue = "" }
        if enable && loginStatus == .notRegistered && notice.stringValue.isEmpty {
            notice.stringValue = "系统尚未确认登录项，请检查登录项与扩展。"
        }
        render()
        refresh()
    }

    private func overview() -> NSView {
        let active = LightState.named(snapshot?.active ?? "idle")
        let online = snapshot?.device == "ready" && snapshot?.paused == false
        let lightName = isPreviewing ? "正在预览" : online ? active.name : snapshot?.paused == true ? "联动已暂停" : deviceName
        let lightDetail = online ? "当前灯光" : "键盘状态"
        let activeKey = snapshot?.active ?? "idle"
        let settingsKey = activeKey == "errorUnread" ? "error" : activeKey == "extended" ? "done" : activeKey
        let tone: NSColor
        if online && activeKey == "pinned" { tone = .systemGreen }
        else if online, let l = savedLights[settingsKey] {
            tone = NSColor(hue: CGFloat(l.hue) / 255, saturation: CGFloat(l.sat) / 255, brightness: 1, alpha: 1)
        } else { tone = accent }
        let hero = Surface(ink(0.07, 0.115, 0.14), radius: 13)
        let description = stack(.vertical, 6, [
            label(lightDetail, size: 12, weight: .medium, color: ink(0.65, 0.74, 0.77)),
            label(lightName, size: 25, weight: .semibold, color: .white)
        ])
        let heroContent = stack(.horizontal, 12, [description, gap(), KeyboardArt(tone: tone)])
        pin(heroContent, in: hero, horizontal: 21, vertical: 14)
        let serviceAction = Button(snapshot == nil ? "启用后台" : snapshot?.paused == true ? "恢复联动" : "暂停联动") {
            [weak self] in
            guard let self else { return }
            let command = self.snapshot == nil ? "start" : self.snapshot?.paused == true ? "resume" : "pause"
            self.run(command)
        }
        let serviceButtons: [NSView]
        if snapshot != nil {
            serviceButtons = [serviceAction, Button("停止后台") { [weak self] in self?.run("stop") }]
        } else {
            serviceButtons = [serviceAction]
            serviceAction.keyEquivalent = "\r"
        }
        let deviceDetail: String
        switch snapshot?.device {
        case "sleeping": deviceDetail = "已释放键盘连接，唤醒后自动恢复"
        case "ready": deviceDetail = "Solodros EC BM60 · USB 5594:0005"
        case "disabled": deviceDetail = "打开键盘的 RGB 总开关后即可联动"
        case "multiple": deviceDetail = "仅连接一把兼容键盘后即可联动"
        case "error":
            let reason = switch snapshot?.deviceIssue {
            case "discovery": "USB 设备查询失败"
            case "open": "无法打开键盘灯光接口"
            case "protocol": "键盘的 VIA 协议与预期不符"
            case "communication": "未收到有效的灯光指令回复"
            case "verification": "灯效写入后读回的值不符"
            case "snapshot": "无法保存原始灯效"
            case "restore": "无法恢复原始灯效"
            default: "键盘通信暂时中断"
            }
            deviceDetail = reason + "，后台会自动重试"
        default: deviceDetail = "连接 USB 后由后台自动识别"
        }
        let device = infoRow(symbol: "keyboard", title: deviceName, detail: deviceDetail)
        let serviceDetail = snapshot?.powerMonitoring == false
            ? "系统电源通知未就绪，后台会自动重试" : "关闭设置窗口后，后台继续运行"
        let service = infoRow(symbol: "bolt.horizontal.circle", title: serviceName,
                              detail: serviceDetail, controls: serviceButtons)
        let login = loginRow()
        let rows = [hero, device, service, login]
        let content = stack(.vertical, 14, [section("概览", detail: "查看 EM60 的连接、当前灯光与后台状态。")] + rows)
        rows.forEach { fullWidth($0, in: content) }
        let footer = notice.stringValue.isEmpty ? nil : stack(.horizontal, 8, [notice, gap()])
        return scrollPage(content, footer: footer)
    }

    private func agents() -> NSView {
        let codexState: String
        if snapshot?.source == true {
            codexState = "会话监听就绪"
        } else if snapshot?.device == "sleeping" {
            codexState = "等待系统唤醒"
        } else if AgentSoftware.codexInstalled {
            codexState = snapshot == nil ? "已检测到 · 后台已停止" : "已检测到 · 等待会话目录"
        } else {
            codexState = "未检测到安装"
        }
        var codexControls: [NSView] = [agentLightButton("codex")]
        if snapshot?.sidebar == "denied" {
            codexControls.insert(sidebarAccessButton(), at: 0)
        }
        let codexDetail = snapshot?.sidebar == "denied"
            ? "Desktop / CLI · \(codexState) · 侧边栏点击未授权"
            : "Desktop / CLI · \(codexState)"
        var rows = [
            infoRow(symbol: "terminal", title: "Codex", detail: codexDetail, controls: codexControls,
                    agentIcon: .codex),
            openCodeRow()
        ]
        for agent in AgentSoftware.candidates where agent.commands.contains(where: AgentSoftware.hasCommand) {
            rows.append(infoRow(symbol: "terminal", title: agent.name, detail: "已检测到 · 暂未适配灯效",
                                agentIcon: agent.icon))
        }
        let hint = snapshot?.paused == true ? "全局灯效已暂停。可在「概览」恢复。"
            : "查看连接状态，单独暂停或恢复每个 Agent 的灯效。"
        let content = stack(.vertical, 12, [section("Agent", detail: hint)] + rows)
        rows.forEach { fullWidth($0, in: content) }
        let footer = notice.stringValue.isEmpty ? nil : stack(.horizontal, 8, [notice, gap()])
        return scrollPage(content, footer: footer)
    }

    private func agentLightButton(_ agent: String) -> Button {
        let enabled = snapshot?.lightsEnabled(for: agent) ?? true
        let button = Button(enabled ? "暂停灯效" : "恢复灯效") { [weak self] in
            self?.run("agent-lights \(agent) \(enabled ? "off" : "on")")
        }
        button.isEnabled = snapshot?.agentLights != nil
        return button
    }

    private func openCodeRow() -> NSView {
        let installed = OpenCodeIntegration.installed
        let available = AgentSoftware.hasCommand("opencode")
        let connected = snapshot?.openCodeConnected == true
        let detail: String
        if connected {
            detail = installed ? "已连接 OpenCode 终端会话" : "终端仍在运行已加载的集成，请重新打开 OpenCode"
        } else if installed {
            detail = "集成已启用，等待打开 OpenCode 2.x 终端"
        } else {
            detail = available ? "已检测到 CLI，可启用 OpenCode 2.x 集成" : "未在本机检测到 opencode 命令"
        }
        let toggle = Button(installed ? "移除集成" : "启用集成") { [weak self] in
            guard let self else { return }
            do {
                try OpenCodeIntegration.setEnabled(!installed)
                self.notice.stringValue = installed ? "集成已移除，关闭并重新打开 OpenCode 后生效。"
                    : "集成已启用，请关闭并重新打开 OpenCode。"
            } catch {
                self.notice.stringValue = "无法修改 OpenCode 集成，请检查插件目录。"
            }
            self.render()
            self.refresh()
        }
        var controls: [NSView] = available || installed ? [toggle] : []
        if installed || connected { controls.append(agentLightButton("opencode")) }
        return infoRow(symbol: "terminal", title: "OpenCode CLI", detail: detail, controls: controls,
                       agentIcon: .opencode)
    }

    private func infoRow(symbol: String, title: String, detail: String, controls: [NSView] = [],
                         agentIcon: AgentIcon? = nil) -> NSView {
        let heading = stack(.vertical, 4, [
            label(title, weight: .semibold), label(detail, size: 12, color: .secondaryLabelColor)
        ])
        let image: NSImageView
        if let agentIcon {
            image = AgentIconView(agentIcon)
            image.heightAnchor.constraint(equalToConstant: 30).isActive = true
            image.widthAnchor.constraint(equalToConstant: 30).isActive = true
        } else {
            image = icon(symbol, color: accent, size: 17)
            image.widthAnchor.constraint(equalToConstant: 25).isActive = true
        }
        return card(stack(.horizontal, 11, [image, heading, gap()] + controls), padding: 13)
    }

    private func lightSettings() -> NSView {
        let heading = section("灯效", detail: snapshot == nil ? "请先在概览中启用后台，再预览或保存灯效。" : "开启实机预览后，调整会同步到键盘。按回车键或点击「保存设置」即可保存。")
        let selectedKey = lightKey
        let light = draftLights[selectedKey] ?? Client.defaults[selectedKey]!
        let states = LightState.order.map { key -> Choice in
            let state = LightState.named(key)
            let choice = Choice(state.name, symbol: state.symbol, tone: state.tone, centered: true) { [weak self] in
                guard let self, key != self.lightKey else { return }
                self.lightKey = key
                if !self.isPreviewing { self.notice.stringValue = "" }
                self.schedulePreview()
                self.render(preserveScroll: false)
            }
            choice.chosen = selectedKey == key
            return choice
        }
        let choices = stack(.horizontal, 7, states)
        choices.distribution = .fillEqually

        let hue = CGFloat(light.hue) / 255
        let saturation = CGFloat(light.sat) / 255
        let color = NSColor(hue: hue, saturation: saturation, brightness: 1, alpha: 1)
        let colorWell = ColorWell(color: color) { [weak self] color in
            guard let self, let rgb = color.usingColorSpace(.sRGB) else { return }
            guard var updated = self.draftLights[selectedKey] else { return }
            if rgb.saturationComponent != 0 {
                updated.hue = Int((rgb.hueComponent * 255).rounded())
            }
            updated.sat = Int((rgb.saturationComponent * 255).rounded())
            self.draftLights[selectedKey] = updated
            self.schedulePreview()
            self.updateLightButtons()
        }
        activeColorWell = colorWell
        let colorRow = stack(.horizontal, 12, [label("颜色", weight: .medium), gap(), colorWell])
        let completed = selectedKey == "done"
        let error = selectedKey == "error"
        let brightness = slider(completed || error ? "常亮亮度" : "亮度", field: \.brightness,
                                key: selectedKey, light: light)
        let lastControl = completed
            ? slider("常亮时长", field: \.seconds, key: selectedKey, light: light)
            : slider("呼吸速度", field: \.speed, key: selectedKey, light: light)
        var rows = [colorRow, brightness, lastControl]
        if completed {
            rows.append(slider("空闲延长", field: \.idleExtension, key: selectedKey, light: light))
        }
        let controls = stack(.vertical, 13, rows)
        for control in rows { fullWidth(control, in: controls) }
        var views: [NSView] = [heading, choices, card(controls)]
        if completed {
            views.append(label("无其他任务且会话未读时延长常亮。查看会话或出现新任务时结束延长。设为 0 秒可关闭。",
                               size: 12, color: .secondaryLabelColor))
        } else if error {
            let hold = slider("常亮时长", field: \.seconds, key: selectedKey, light: light)
            let dim = slider("低亮度", field: \.dim, key: selectedKey, light: light)
            let phases = stack(.vertical, 12, [
                label("提醒阶段", weight: .semibold), hold, dim,
                label("常亮结束后，转为低亮度呼吸，直到该会话被查看或手动清除。",
                      size: 12, color: .secondaryLabelColor)
            ])
            for control in [hold, dim] { fullWidth(control, in: phases) }
            views.append(card(phases))
        } else {
            views.append(label("整圈底灯以呼吸灯效显示此状态。", size: 12, color: .secondaryLabelColor))
        }
        let restore = Button("恢复默认") { [weak self] in
            guard let self else { return }
            self.draftLights = Client.defaults
            self.schedulePreview()
            self.notice.stringValue = "已载入默认灯效，保存后生效。"
            self.render()
        }
        let preview = Button("实机预览") { [weak self] in self?.previewLight() }
        let stopPreview = Button("停止预览") { [weak self] in self?.run("cancelpreview") }
        let save = Button("保存设置") { [weak self] in self?.saveLights() }
        window.saveOnReturn = { [weak self] in self?.saveLights() }
        previewButton = preview
        stopPreviewButton = stopPreview
        saveButton = save
        updateLightButtons()
        let footer = stack(.vertical, 7, [
            notice,
            stack(.horizontal, 7, [restore, gap(), stopPreview, preview, save])
        ])
        if let buttons = footer.arrangedSubviews.last { fullWidth(buttons, in: footer) }

        let content = stack(.vertical, 15, views)
        for view in views.dropFirst() { fullWidth(view, in: content) }
        return scrollPage(content, footer: footer)
    }

    private func slider(_ title: String, field: WritableKeyPath<Light, Int>, key: String,
                        light: Light) -> NSView {
        let idle = field == \Light.idleExtension
        let seconds = field == \Light.seconds || idle
        let rawRange = idle ? 0...300 : seconds ? 1...60 : 0...255
        func units(_ raw: Int) -> Int { seconds ? raw : (raw * 100 + 127) / 255 }
        let name = label(title, weight: .medium)
        name.widthAnchor.constraint(equalToConstant: 76).isActive = true
        let unit = label(seconds ? "秒" : "%", size: 12, color: .secondaryLabelColor)
        unit.widthAnchor.constraint(equalToConstant: 16).isActive = true
        let raw = light[keyPath: field]
        let value = NumberField(value: units(raw), range: seconds ? rawRange : 0...100, name: title)
        let apply: (Int) -> Void = { [weak self] number in
            guard let self, self.draftLights[key]?[keyPath: field] != number else { return }
            self.draftLights[key]?[keyPath: field] = number
            self.updateLightButtons()
            if !idle { self.schedulePreview() }
        }
        let slider = ValueSlider(value: raw, range: rawRange, name: title) { [weak value] number in
            value?.display(units(number))
            apply(number)
        }
        lightFields.append(value)
        value.changed = { [weak slider] number in
            let raw = seconds ? number : (number * 255 + 50) / 100
            slider?.integerValue = raw
            apply(raw)
        }
        return stack(.horizontal, 10, [name, slider, stack(.horizontal, 4, [value, unit])])
    }

    private func cancelUpdates() {
        previewTimer?.invalidate()
        previewTimer = nil
        previewDirty = false
    }

    // One pending update at most, including during AppKit slider tracking.
    private func schedulePreview() {
        guard isPreviewing, !isBusy else { return }
        previewDirty = true
        guard previewTimer == nil, !previewSending else { return }
        let timer = Timer(timeInterval: 0.08, target: self, selector: #selector(sendUpdate),
                          userInfo: nil, repeats: false)
        previewTimer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    @objc private func sendUpdate() {
        previewTimer = nil
        guard isPreviewing, !isBusy, let value = draftLights[lightKey] else { return }
        previewDirty = false
        previewSending = true
        let key = lightKey
        Client.command("updatepreview \(key) \(value.fields)") { [weak self] ok in
            guard let self else { return }
            self.previewSending = false
            guard !self.isBusy, self.isPreviewing else { return }
            if !ok {
                self.isPreviewing = false
                self.notice.stringValue = "预览已结束，请重新开启实机预览。"
                self.updateLightButtons()
                self.refresh()
                return
            }
            if self.page == .lights {
                self.notice.stringValue = "正在预览「\(LightState.named(key).name)」。"
            }
            if self.previewDirty { self.schedulePreview() }
        }
    }

    private func updateLightButtons() {
        let canSave = snapshot != nil && !isBusy && draftLights != savedLights
        saveButton?.isEnabled = canSave
        previewButton?.isEnabled = snapshot?.device == "ready" && snapshot?.paused == false && snapshot?.active != "pinned" && !isBusy
        stopPreviewButton?.isEnabled = isPreviewing && !isBusy
    }

    private func previewLight() {
        guard !isBusy, let value = draftLights[lightKey] else { return }
        cancelUpdates()
        let key = lightKey
        let name = LightState.named(key).name
        isBusy = true
        updateLightButtons()
        Client.preview(lightKey, value) { [weak self] success in
            guard let self else { return }
            self.isBusy = false
            self.isPreviewing = success
            if success && (key != self.lightKey || value != self.draftLights[key]) {
                self.schedulePreview()
            }
            self.notice.stringValue = success ? "正在预览「\(name)」。" : "无法预览，请检查后台和键盘连接。"
            self.updateLightButtons()
            self.refresh()
        }
    }

    private func saveLights() {
        guard page == .lights, snapshot != nil, !isBusy else { return }
        if let editor = window.firstResponder as? NSTextView,
           let field = lightFields.first(where: { $0.currentEditor() === editor }) {
            guard field.applyInput(editor.string) else {
                notice.stringValue = field.toolTip ?? "请输入有效的数值。"
                return
            }
            guard window.makeFirstResponder(nil) else { return }
        }
        guard draftLights != savedLights else { return }
        cancelUpdates()
        let settings = draftLights
        isBusy = true
        updateLightButtons()
        Client.save(settings) { [weak self] success in
            guard let self else { return }
            self.isBusy = false
            if success { self.savedLights = settings; self.isPreviewing = false }
            self.notice.stringValue = success ? "灯效设置已保存。" : "保存失败，请检查后台是否正在运行。"
            self.updateLightButtons()
            self.refresh()
        }
    }

    private func isReminder(_ state: String) -> Bool {
        ["done", "extended", "unread", "error", "errorUnread"].contains(state)
    }

    private func sessions() -> NSView {
        let all = snapshot?.sessions ?? []
        let held = all.filter { $0.priority == "held" }
        let reminders = all.filter { isReminder($0.state) && $0.priority != "held" }.count
        let detail = held.isEmpty
            ? "开启「完成时常亮」后，本轮成功完成时绿灯将优先显示。"
            : "点击下方对应会话解除绿灯。桌面端也可在授权后点击 Codex 侧边栏会话。"
        var rows: [NSView] = [section("会话", detail: detail)]
        if all.isEmpty {
            let hint = snapshot == nil ? "启用后台后即可查看会话。" : "收到 Codex 事件后，会话将在这里显示。"
            rows.append(infoRow(symbol: "bubble.left.and.bubble.right", title: "暂无会话", detail: hint))
        }
        if snapshot?.sidebar == "denied" {
            let open = Button("系统设置") {
                NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!)
            }
            rows.append(infoRow(symbol: "hand.raised", title: "后台无法识别 Codex 侧边栏点击",
                                detail: "yk-core 未获得辅助功能权限。在此页解除常亮无需授权。",
                                controls: [sidebarAccessButton(), open]))
        } else if !held.isEmpty && snapshot?.sidebar == "unavailable" {
            rows.append(infoRow(symbol: "exclamationmark.circle", title: "暂时无法识别会话点击",
                                detail: "可直接点击下方对应会话解除常亮。"))
        }
        for session in held + all.filter({ $0.priority != "held" }) {
            let locked = session.priority == "held"
            let armed = session.priority == "armed"
            let state = LightState.named(session.state)
            let title = label(titles[session.id] ?? session.shortID, weight: .semibold)
            title.lineBreakMode = .byTruncatingTail
            title.maximumNumberOfLines = 1
            title.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            title.toolTip = [titles[session.id], session.id].compactMap { $0 }.joined(separator: "\n")
            let taskSubtitle = locked
                ? (session.state == "idle" ? "已完成 · 绿灯常亮" : "绿灯常亮 · 当前" + state.name)
                : armed ? state.name + " · 完成后绿灯常亮" : state.name
            let muted = snapshot?.lightsEnabled(for: session.agentID) == false
            let subtitle = muted && locked ? "保留常亮提醒 · 灯效已暂停"
                : muted ? taskSubtitle + " · 灯效已暂停" : taskSubtitle
            let caption = label("\(session.sourceLabel) · \(subtitle)", size: 12, color: locked ? .systemGreen : .secondaryLabelColor)
            caption.toolTip = session.id
            let summary = stack(.vertical, 4, [title, caption])
            summary.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            let image = icon(locked || armed ? "pin.fill" : state.symbol,
                             color: locked ? .systemGreen : state.tone, size: 17)
            image.widthAnchor.constraint(equalToConstant: 25).isActive = true
            var controls: [NSView] = []
            if locked && session.isCLI {
                let confirm = Button("解除常亮") { [weak self] in
                    self?.run("confirm-cli " + session.id)
                }
                confirm.toolTip = "只解除这条 CLI 会话的绿灯提醒"
                controls.append(confirm)
            } else if locked {
                controls.append(label("点击此会话解除常亮", size: 12, color: .linkColor))
            } else if armed || session.state == "running" || session.state == "waiting" {
                let pin = Button(armed ? "取消常亮" : "完成时常亮") { [weak self] in
                    self?.run((armed ? "disarm " : "arm ") + session.id)
                }
                pin.toolTip = session.isCLI
                    ? "本轮完成后绿灯持续常亮，直到在这里点击「解除常亮」。"
                    : "本轮完成后绿灯持续常亮，直到在 Codex 侧边栏点击对应会话。"
                controls.append(pin)
            }
            if !locked && !armed {
                let terminal = isReminder(session.state)
                let action = Button(terminal ? "清除提醒" : "清除状态") { [weak self] in
                    self?.run(terminal ? "ack \(session.id)" : "event \(session.id) cancel")
                }
                action.toolTip = "只清除本地灯光提示，Codex 任务会继续运行"
                controls.append(action)
            }
            let row = stack(.horizontal, 10, [image, summary, gap()] + controls)
            row.toolTip = session.id
            let sessionCard = card(row, padding: 13)
            if locked && !session.isCLI {
                // Select the exact held session, even with duplicate titles or no AX access.
                let select = Button("") { [weak self] in
                    self?.run("confirm-desktop " + session.id)
                }
                select.isBordered = false
                select.toolTip = "解除此会话的绿灯提醒 · " + session.id
                select.setAccessibilityLabel("解除常亮 · " + title.stringValue)
                select.setContentHuggingPriority(.defaultLow, for: .horizontal)
                select.setContentHuggingPriority(.init(1), for: .vertical)
                pin(select, in: sessionCard)
            }
            rows.append(sessionCard)
        }
        let content = stack(.vertical, 12, rows)
        rows.dropFirst().forEach { fullWidth($0, in: content) }
        let clearAll = Button("清除普通提醒") { [weak self] in self?.run("ack all") }
        clearAll.isEnabled = reminders > 0
        return scrollPage(content, footer: stack(.horizontal, 8, [notice, gap(), clearAll]))
    }

    private func sidebarAccessButton() -> Button {
        let button = Button(sidebarAccessRequested ? "重启并检查" : "请求授权") { [weak self] in
            guard let self, !self.isBusy else { return }
            if self.sidebarAccessRequested { self.restartSidebarAccessCheck() }
            else { self.requestSidebarAccess() }
        }
        button.isEnabled = !isBusy
        return button
    }

    private func renderSidebarAccess() {
        if page == .agents || page == .sessions { render() }
    }

    private func requestSidebarAccess() {
        isBusy = true
        notice.stringValue = "正在请求辅助功能权限…"
        renderSidebarAccess()
        Client.command("request-sidebar-access") { [weak self] sent in
            guard let self else { return }
            self.isBusy = false
            self.sidebarAccessRequested = true
            let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!
            let opened = NSWorkspace.shared.open(url)
            if opened {
                self.notice.stringValue = "在辅助功能中允许 YUANkeyboard，然后点击「重启并检查」。"
            } else {
                self.notice.stringValue = sent ? "授权请求已发送。授权后点击「重启并检查」。"
                    : "请在系统设置的「辅助功能」中允许 YUANkeyboard。"
            }
            self.renderSidebarAccess()
            self.refresh()
        }
    }

    private func restartSidebarAccessCheck() {
        isBusy = true
        notice.stringValue = "正在重启后台并检查权限…"
        renderSidebarAccess()
        Client.restartBackground { [weak self] result in
            guard let self else { return }
            self.isBusy = false
            if let result {
                self.snapshot = result
                self.sidebarAccessRequested = false
                switch result.sidebar {
                case "denied":
                    self.notice.stringValue = "系统仍拒绝访问。请在辅助功能中移除旧条目，再添加当前应用。"
                case "unavailable":
                    self.notice.stringValue = "辅助功能权限已生效，Codex 侧边栏暂时无法监听。"
                default:
                    self.notice.stringValue = result.sidebarAccessGranted
                        ? "辅助功能权限已生效。" : "后台已重启，正在检查权限。"
                    self.sidebarAccessRequested = !result.sidebarAccessGranted
                }
            } else {
                self.notice.stringValue = "后台重启失败，请在「概览」核对后台状态。"
            }
            self.renderSidebarAccess()
            self.refresh()
        }
    }

    private func run(_ command: String) {
        guard !isBusy else { return }
        isBusy = true
        updateLightButtons()
        cancelUpdates()
        Client.command(command) { [weak self] success in
            guard let self else { return }
            self.isBusy = false
            self.notice.stringValue = success ? "" : "操作失败，请稍后重试。"
            if success && command == "cancelpreview" { self.isPreviewing = false }
            if self.page == .overview || self.page == .agents { self.render() }
            self.updateLightButtons()
            self.refresh()
        }
    }
}

MainActor.assumeIsolated {
    if CommandLine.arguments.dropFirst().first == "--refresh-login-item" {
        let before = LoginItem.status
        do {
            try LoginItem.refreshIfNeeded()
            print("Login item status: \(before.rawValue) -> \(LoginItem.status.rawValue)")
            exit(LoginItem.status == .enabled ? 0 : 1)
        } catch {
            print("Login item error: \(error)")
            exit(1)
        }
    }
    let app = NSApplication.shared
    let settings = Settings()
    app.setActivationPolicy(.regular)
    app.delegate = settings
    withExtendedLifetime(settings) { app.run() }
}
