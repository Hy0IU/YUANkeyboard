"""Debug build rendering of the settings views without a visible window or USB."""
from pathlib import Path
import subprocess, shutil
out=Path('build/ui-test')
out.mkdir(parents=True,exist_ok=True)
s=Path('ui/main.swift').read_text()
a=s.index('        window.makeKeyAndOrderFront(nil)')
b=s.index('    func windowWillClose',a)
s=s[:a]+r'''
        print("Bundled launch agent status:", loginStatus.rawValue)
        precondition(loginStatus != .notFound)
        let sample = Snapshot(device:"ready",paused:false,active:"running",source:true,lights:Client.defaults,
            sessions:[Session(id:"abcd-1234-1234-3456",state:"running"),
                      Session(id:"abcd-1235-1234-3456",state:"unread")], preview:false)
        firstStatus=false
        window.appearance = NSAppearance(named: .darkAqua)
        loginStatus = .notRegistered
        for name in ["offline","overview","approval","enabled","agents","agents-light","lights","done","sessions","denied"] {
            let agentPage = name == "agents" || name == "agents-light"
            window.appearance = NSAppearance(named: name == "agents-light" ? .aqua : .darkAqua)
            if name=="approval" { loginStatus = .requiresApproval }
            if name=="enabled" { loginStatus = .enabled }
            snapshot = name=="offline" ? nil : sample
            if agentPage {
                snapshot?.openCodeConnected = true
                snapshot?.agentLights = ["codex": true, "opencode": true]
                snapshot?.sidebar = "off"
            }
            if name=="sessions" || name=="denied" {
                snapshot?.active = "pinned"
                snapshot?.sidebar = name=="denied" ? "denied" : "active"
                snapshot?.sessions = [
                    Session(id:"a",state:"idle",priority:"held"),
                    Session(id:"terminal",state:"idle",priority:"held",client:"cli"),
                    Session(id:"b",state:"waiting",priority:"armed",client:"cli"),
                    Session(id:"c",state:"running"),
                    Session(id:"abcd-1235-1234-3456",state:"unread")]
                titles = ["terminal":"检查命令行任务的输出", "a":"检查多会话下的灯光优先级", "b":"核对键盘连接状态",
                          "c":"整理应用设置页的反馈，检查长会话标题和不同窗口尺寸下的显示效果"]
            }
            sidebarStatus.stringValue = serviceName
            if agentPage { page = .agents }
            else if ["sessions","denied"].contains(name) { page = .sessions }
            else if ["lights","done"].contains(name) { page = .lights }
            else { page = .overview }
            lightKey = name=="done" ? "done":"running"
            render()
            let view=window.contentView!
            view.layoutSubtreeIfNeeded()
            if page == .overview {
                func findSwitch(_ view: NSView) -> NSSwitch? {
                    if let toggle = view as? NSSwitch { return toggle }
                    for child in view.subviews {
                        if let found = findSwitch(child) { return found }
                    }
                    return nil
                }
                let toggle = findSwitch(view)!
                precondition(toggle.isEnabled)
                precondition((toggle.state == .on) == (loginStatus != .notRegistered))
            }
            let rep=NSBitmapImageRep(bitmapDataPlanes:nil,pixelsWide:Int(view.bounds.width)*2,pixelsHigh:Int(view.bounds.height)*2,
                bitsPerSample:8,samplesPerPixel:4,hasAlpha:true,isPlanar:false,colorSpaceName:.deviceRGB,bytesPerRow:0,bitsPerPixel:0)!
            rep.size = view.bounds.size
            let context = NSGraphicsContext(bitmapImageRep: rep)!
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current = context
            if name == "agents-light" { NSColor(white: 0.94, alpha: 1).setFill() }
            else { NSColor(white: 0.12, alpha: 1).setFill() }
            view.bounds.fill()
            view.displayIgnoringOpacity(view.bounds, in: context)
            NSGraphicsContext.restoreGraphicsState()
            try! rep.representation(using:.png,properties:[:])!.write(to:URL(fileURLWithPath:"build/ui-test/"+name+".png"))
        }
        exit(0)
    }

'''+s[b:]
s=s.replace('app.setActivationPolicy(.regular)','app.setActivationPolicy(.accessory)')
(out/'main.swift').write_text(s)
app=out/'Snapshot.app'
shutil.copytree('build/YUANkeyboard.app',app,dirs_exist_ok=True)
binary=app/'Contents/MacOS/YUANkeyboard'
subprocess.run(['swiftc','-DUI_TEST','ui/Client.swift','ui/Agents.swift','ui/Login.swift','ui/Controls.swift',out/'main.swift','-o',binary],check=True,timeout=45)
subprocess.run(['codesign','--force','--sign','-',app],check=True)
subprocess.run([binary],check=True,timeout=15)
