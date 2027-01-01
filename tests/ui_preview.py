"""Exercise live AppKit editors with mock service, or --usb with a running local service."""
import json, os, shutil, subprocess, sys, tempfile
from pathlib import Path

usb = '--usb' in sys.argv
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    out = Path(tmp)
    env = dict(os.environ)
    if not usb:
        env.update(YK_HOME=str(out/'service'), YK_MOCK='1', YK_NO_SOURCE='1')
    core = out/'yk-core'
    shutil.copy2('build/yk-core', core)
    def ctl(*args):
        return subprocess.check_output([core, 'ctl', *args], env=env, text=True)
    def status():
        return json.loads(ctl('status'))
    s = Path('ui/main.swift').read_text()
    a = s.index('        window.makeKeyAndOrderFront(nil)')
    b = s.index('    func windowWillClose', a)
    s = s[:a]+r'''
        func descendants(_ view: NSView) -> [NSView] {
            [view] + view.subviews.flatMap { descendants($0) }
        }
        func type(_ field: NumberField, _ text: String) {
            precondition(window.makeFirstResponder(field))
            let editor = field.currentEditor() as! NSTextView
            editor.selectAll(nil)
            editor.insertText(text, replacementRange: editor.selectedRange())
        }
        func testSave(_ value: NumberField, _ slider: ValueSlider) {
            // Exercise both AppKit routes without ever saving real keyboard settings.
            guard ProcessInfo.processInfo.environment["YK_MOCK"]=="1" else { exit(0) }
            let enter = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [],
                timestamp: 0, windowNumber: window.windowNumber, context: nil, characters: "\r",
                charactersIgnoringModifiers: "\r", isARepeat: false, keyCode: 36)!
            type(value, "45")
            type(value, "101")
            self.window.sendEvent(enter)
            precondition(!self.isBusy && value.currentEditor() != nil)
            type(value, "")
            self.window.sendEvent(enter)
            precondition(!self.isBusy && value.currentEditor() != nil)
            type(value, "54")
            precondition(value.currentEditor() != nil)
            self.window.sendEvent(enter)
            precondition(self.isBusy && value.currentEditor()==nil)
            Client.status { saved in
                precondition(saved?.lights["running"]?.brightness==138)
                precondition(saved?.lights["done"]?.seconds==19)
                precondition(saved?.lights["done"]?.idleExtension==135)
                precondition(self.saveButton?.isEnabled==false)
                slider.integerValue=175
                slider.sendAction(slider.action, to:slider.target)
                precondition(self.saveButton?.isEnabled==true)
                self.window.makeFirstResponder(slider)
                let keypad = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [.numericPad],
                    timestamp: 0, windowNumber: self.window.windowNumber, context: nil, characters: "\u{3}",
                    charactersIgnoringModifiers: "\u{3}", isARepeat: false, keyCode: 76)!
                self.window.sendEvent(keypad)
                DispatchQueue.main.asyncAfter(deadline: .now()+0.4) {
                    Client.status { updated in
                        precondition(updated?.lights["running"]?.brightness==175)
                        precondition(self.saveButton?.isEnabled==false)
                        self.select(.sessions)
                        precondition(self.window.saveOnReturn==nil)
                        exit(0)
                    }
                }
            }
        }
        Client.status { initial in
            let state = initial!
            self.snapshot = state
            self.firstStatus = false
            self.savedLights = state.lights
            self.draftLights = state.lights
            if ProcessInfo.processInfo.environment["ROW_TEST"]=="1" {
                self.snapshot?.sidebar = "denied"
                self.page = .sessions
                self.render()
                self.window.contentView!.layoutSubtreeIfNeeded()
                let row = descendants(self.body).compactMap { $0 as? Button }
                    .first { $0.toolTip?.hasSuffix(" · picked")==true }!
                precondition(row.bounds.height >= 55 && row.bounds.width > 400)
                row.performClick(nil)
                Client.status(checkSidebar: true) { updated in
                    precondition(updated?.sessions.map(\.id)==["other"])
                    precondition(updated?.active=="pinned")
                    exit(0)
                }
                return
            }
            self.page = .lights
            self.lightKey = "done"
            self.render()
            self.window.contentView!.layoutSubtreeIfNeeded()
            let fields = descendants(self.body).compactMap { $0 as? NumberField }
            precondition(fields.count==3)
            type(fields[1],"19")
            precondition(self.draftLights["done"]!.seconds==19)
            type(fields[1],"61")
            self.window.makeFirstResponder(nil)
            precondition(fields[1].stringValue=="19")
            type(fields[2],"0")
            precondition(self.draftLights["done"]!.idleExtension==0)
            type(fields[2],"135")
            type(fields[2],"301")
            self.window.makeFirstResponder(nil)
            precondition(fields[2].stringValue=="135" && self.draftLights["done"]!.idleExtension==135)
            self.lightKey = "error"
            self.render()
            precondition(descendants(self.body).compactMap { $0 as? NumberField }.count==4)
            self.lightKey = "running"
            self.render()
            self.window.contentView!.layoutSubtreeIfNeeded()
            let controls = descendants(self.body)
            let value = controls.compactMap { $0 as? NumberField }[0]
            let slider = controls.compactMap { $0 as? ValueSlider }[0]
            if ProcessInfo.processInfo.environment["ENTER_TEST"]=="1" {
                testSave(value,slider)
                return
            }
            self.previewLight()
            DispatchQueue.main.asyncAfter(deadline: .now()+0.5) {
                precondition(self.isPreviewing)
                type(value,"51")
                precondition(slider.integerValue==130)
                DispatchQueue.main.asyncAfter(deadline: .now()+0.55) {
                    precondition(self.isPreviewing && !self.previewSending && !self.previewDirty)
                    print("typed")
                    fflush(stdout)
                    DispatchQueue.main.asyncAfter(deadline: .now()+0.6) {
                        self.window.makeFirstResponder(nil)
                        for i in 131...148 {
                            slider.integerValue=i
                            slider.sendAction(slider.action, to:slider.target)
                        }
                        precondition(value.stringValue=="58")
                        DispatchQueue.main.asyncAfter(deadline: .now()+0.55) {
                            precondition(self.isPreviewing && !self.previewSending && !self.previewDirty)
                            print("dragged")
                            fflush(stdout)
                            DispatchQueue.main.asyncAfter(deadline: .now()+0.6) {
                                self.run("cancelpreview")
                                DispatchQueue.main.asyncAfter(deadline: .now()+0.4) {
                                    precondition(!self.isPreviewing)
                                    exit(0)
                                }
                            }
                        }
                    }
                }
            }
        }
    }

'''+s[b:]
    (out/'main.swift').write_text(s.replace('app.setActivationPolicy(.regular)','app.setActivationPolicy(.accessory)'))
    subprocess.run(['swiftc','-DUI_TEST','ui/Client.swift','ui/Agents.swift','ui/Login.swift','ui/Controls.swift',out/'main.swift','-o',out/'test'],check=True)
    if not usb: subprocess.run([core,'start'],env=env,check=True)
    initial = status()
    assert not initial['preview'] and not initial['paused']
    try:
        with subprocess.Popen([out/'test'],env=env,stdout=subprocess.PIPE,text=True) as app:
            for step, target in [('typed',130),('dragged',148)]:
                assert app.stdout.readline().strip()==step,step
                assert status()['preview']
                if usb:
                    line = subprocess.check_output(['build/read'],text=True).splitlines()[1]
                    print(step,line)
                    assert target-2 <= int(line.split()[-1]) <= target
            assert app.wait(timeout=10)==0
        assert not status()['preview'] and status()['lights']==initial['lights']
        print('Live editor, slider, range validation, cancellation and unsaved settings passed.')
        if not usb:
            subprocess.run([out/'test'],env=dict(env,ENTER_TEST='1'),check=True,timeout=15)
            assert status()['lights']['running']['brightness']==175
            print('Return in editor, invalid input, slider and page scoping passed.')
            for sid in ('picked','other'):
                ctl(f'event {sid} running')
                ctl(f'arm {sid}')
                ctl(f'event {sid} done')
            subprocess.run([out/'test'],env=dict(env,ROW_TEST='1'),check=True,timeout=15)
            print('Desktop row click with unavailable sidebar released only its own reminder.')
    finally:
        if usb and status()['preview']: ctl('cancelpreview')
        if not usb: ctl('stop')
