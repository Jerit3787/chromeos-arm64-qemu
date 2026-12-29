// The ChromeOS VM app: offers to set ChromeOS up, updates its drivers before each start, starts it, and shuts it down properly.
// The work is done by tools/setup.py and start-rauru.sh in the project's folder. Build with app/build.sh.
import AppKit

let appName = "ChromeOS VM"

/// The project's folder: next to the app, or where the app was built.
let home: URL = {
    let env = ProcessInfo.processInfo.environment["VM_HOME"].map { URL(fileURLWithPath: $0) }
    let places = [env, Bundle.main.bundleURL.deletingLastPathComponent(), (Bundle.main.object(forInfoDictionaryKey: "VMHome") as? String).map { URL(fileURLWithPath: $0) }]
    return places.compactMap { $0 }.first { FileManager.default.fileExists(atPath: $0.appendingPathComponent("start-rauru.sh").path) } ?? Bundle.main.bundleURL.deletingLastPathComponent()
}()
let vmName = ProcessInfo.processInfo.environment["VM_NAME"] ?? "chromeos"
let sshPort = ProcessInfo.processInfo.environment["SSH_PORT"] ?? "9555"
let imagePath = ProcessInfo.processInfo.environment["VM_IMAGE"] ?? "images/chromeos.bin"

/// Runs a program in the project's folder. `line` gets each line of its output, `done` its exit status, both on the main thread.
func run(_ path: String, _ args: [String], line: ((String) -> Void)? = nil, done: @escaping (Int32, String) -> Void) -> Process {
    let p = Process(), out = Pipe(); p.executableURL = URL(fileURLWithPath: path); p.arguments = args; p.currentDirectoryURL = home
    var env = ProcessInfo.processInfo.environment; env["PATH"] = "/opt/homebrew/bin:/opt/homebrew/sbin:/usr/bin:/bin:/usr/sbin:/sbin"; env["PYTHONUNBUFFERED"] = "1"; p.environment = env
    // A file for errors: programs that stay (QEMU) would keep a pipe open for ever.
    let errors = FileManager.default.temporaryDirectory.appendingPathComponent("vm-\(UUID().uuidString).log"); FileManager.default.createFile(atPath: errors.path, contents: nil)
    p.standardInput = FileHandle.nullDevice; p.standardError = try? FileHandle(forWritingTo: errors); p.standardOutput = line == nil ? FileHandle.nullDevice : out
    var rest = Data()
    if let line {
        out.fileHandleForReading.readabilityHandler = { h in
            let d = h.availableData; if d.isEmpty { h.readabilityHandler = nil; return }
            DispatchQueue.main.async { rest.append(d); while let i = rest.firstIndex(of: 10) { line(String(decoding: rest[rest.startIndex..<i], as: UTF8.self)); rest.removeSubrange(rest.startIndex...i) } }
        }
    }
    p.terminationHandler = { p in
        let e = (try? String(contentsOf: errors, encoding: .utf8)) ?? ""; try? FileManager.default.removeItem(at: errors)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { done(p.terminationStatus, e) }      // after the last lines
    }
    do { try p.run() } catch { DispatchQueue.main.async { done(127, error.localizedDescription) } }
    return p
}
func setup(_ args: [String], line: ((String) -> Void)? = nil, done: @escaping (Int32, String) -> Void) -> Process {
    run("/usr/bin/python3", ["-I", home.appendingPathComponent("tools/setup.py").path, "--image", imagePath] + args, line: line, done: done)
}

/// The VM's process, if it runs.
func vmProcess() -> pid_t? {
    guard let s = try? String(contentsOf: home.appendingPathComponent("run/\(vmName).pid"), encoding: .utf8), let pid = pid_t(s.trimmingCharacters(in: .whitespacesAndNewlines)), kill(pid, 0) == 0 else { return nil }
    let p = Process(), o = Pipe(); p.executableURL = URL(fileURLWithPath: "/bin/ps"); p.arguments = ["-o", "command=", "-p", "\(pid)"]; p.standardOutput = o; try? p.run()
    let text = String(decoding: o.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self); p.waitUntilExit()
    return text.contains("-name \(vmName) ") ? pid : nil
}

final class App: NSObject, NSApplicationDelegate, NSWindowDelegate {
    enum State { case checking, welcome, working, failed, starting, running, stopping }
    var state = State.checking, window: NSWindow!, work: Process?, vm: pid_t = 0, watch: Timer?, wantsQuit = false
    let heading = NSTextField(wrappingLabelWithString: ""), body = NSTextField(wrappingLabelWithString: ""), detail = NSTextField(labelWithString: "")
    let bar = NSProgressIndicator(), quit = NSButton(title: "Quit", target: nil, action: nil), go = NSButton(title: "Set Up", target: nil, action: nil)
    let storage = NSPopUpButton(), storageRow = NSStackView()
    let sizes = [32, 64, 128, 256]

    func applicationDidFinishLaunching(_ n: Notification) {
        makeMenu(); makeWindow()
        if let p = vmProcess() { attach(p); return }
        work = setup(["--check"]) { status, error in
            switch status {
            case 0: self.start()
            case 1: self.welcome()
            case 2: self.doSetup()
            default: self.fail("ChromeOS VM can't find its files", "Keep the app in the project's folder, next to start-rauru.sh.\n\n" + String(error.suffix(300)))
            }
        }
    }

    func makeMenu() {
        let bar = NSMenu(), item = NSMenuItem(), m = NSMenu(); bar.addItem(item); item.submenu = m
        m.addItem(withTitle: "About \(appName)", action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)), keyEquivalent: ""); m.addItem(.separator())
        m.addItem(withTitle: "Hide \(appName)", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h"); m.addItem(.separator())
        m.addItem(withTitle: "Quit \(appName)", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        let edit = NSMenuItem(), e = NSMenu(title: "Edit"); bar.addItem(edit); edit.submenu = e          // so that a command in an error can be copied
        e.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c"); NSApp.mainMenu = bar
    }

    func makeWindow() {
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 560, height: 330), styleMask: [.titled, .closable, .miniaturizable], backing: .buffered, defer: false)
        window.title = appName; window.delegate = self; window.isReleasedWhenClosed = false
        let icon = NSImageView(image: NSApp.applicationIconImage)
        heading.font = .systemFont(ofSize: 20, weight: .bold); body.font = .systemFont(ofSize: 13); body.isSelectable = true
        detail.font = .monospacedDigitSystemFont(ofSize: 12, weight: .regular); detail.textColor = .secondaryLabelColor; detail.lineBreakMode = .byTruncatingTail
        bar.isIndeterminate = false; bar.maxValue = 1; bar.style = .bar
        for s in sizes { storage.addItem(withTitle: "\(s) GB") }
        let label = NSTextField(labelWithString: "Storage for ChromeOS:"); storageRow.setViews([label, storage], in: .leading); storage.setAccessibilityLabel("Storage for ChromeOS")
        storageRow.toolTip = "The most it can use. Your Mac's disk only fills up as ChromeOS does."
        quit.target = NSApp; quit.action = #selector(NSApplication.terminate(_:)); go.target = self; go.action = #selector(goPressed); go.keyEquivalent = "\r"
        let content = window.contentView!
        let buttons = NSStackView(views: [quit, go]); buttons.spacing = 10
        for v in [icon, heading, body, storageRow, bar, detail, buttons] as [NSView] { v.translatesAutoresizingMaskIntoConstraints = false; content.addSubview(v) }
        for v in [heading, body] { v.setContentCompressionResistancePriority(.required, for: .vertical); v.preferredMaxLayoutWidth = 432 }
        NSLayoutConstraint.activate([
            content.widthAnchor.constraint(equalToConstant: 560),
            icon.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 28), icon.topAnchor.constraint(equalTo: content.topAnchor, constant: 26), icon.widthAnchor.constraint(equalToConstant: 56), icon.heightAnchor.constraint(equalToConstant: 56),
            heading.leadingAnchor.constraint(equalTo: icon.trailingAnchor, constant: 20), heading.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -24), heading.topAnchor.constraint(equalTo: content.topAnchor, constant: 28),
            body.leadingAnchor.constraint(equalTo: heading.leadingAnchor), body.trailingAnchor.constraint(equalTo: heading.trailingAnchor), body.topAnchor.constraint(equalTo: heading.bottomAnchor, constant: 8),
            storageRow.leadingAnchor.constraint(equalTo: heading.leadingAnchor), storageRow.topAnchor.constraint(equalTo: body.bottomAnchor, constant: 18),
            bar.leadingAnchor.constraint(equalTo: heading.leadingAnchor), bar.trailingAnchor.constraint(equalTo: heading.trailingAnchor), bar.topAnchor.constraint(equalTo: body.bottomAnchor, constant: 22),
            detail.leadingAnchor.constraint(equalTo: heading.leadingAnchor), detail.trailingAnchor.constraint(equalTo: heading.trailingAnchor), detail.topAnchor.constraint(equalTo: bar.bottomAnchor, constant: 8),
            buttons.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -24), buttons.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -22), buttons.heightAnchor.constraint(greaterThanOrEqualToConstant: 24),
            buttons.topAnchor.constraint(greaterThanOrEqualTo: detail.bottomAnchor, constant: 24), buttons.topAnchor.constraint(greaterThanOrEqualTo: storageRow.bottomAnchor, constant: 24), content.heightAnchor.constraint(greaterThanOrEqualToConstant: 280),
        ])
    }

    func show(_ s: State, _ title: String, _ text: String, button: String?, progress: Bool, storageChoice: Bool = false, quitTitle: String = "Quit") {
        state = s; heading.stringValue = title; body.stringValue = text; go.isHidden = button == nil; go.title = button ?? ""; quit.title = quitTitle; quit.isHidden = false
        bar.isHidden = !progress; detail.isHidden = !progress; storageRow.isHidden = !storageChoice
        if !window.isVisible { window.layoutIfNeeded(); window.center(); window.makeKeyAndOrderFront(nil); NSApp.activate(ignoringOtherApps: true) }
    }

    func welcome() {
        show(.welcome, "Welcome to \(appName)", """
        ChromeOS is Google's system for Chromebooks, with Android apps from the Play Store. To run it on this Mac, \(appName) downloads it from Google (about 1.8 GB) and prepares it.

        It needs about 14 GB of free disk space to start with. How long it takes depends on your internet connection. You can keep using your Mac in the meantime.
        """, button: "Set Up", progress: false, storageChoice: true)
        if ProcessInfo.processInfo.arguments.contains("--go") { goPressed() }                                       // for tests
    }

    @objc func goPressed() { doSetup() }

    func doSetup() {
        let first = !FileManager.default.fileExists(atPath: home.appendingPathComponent(imagePath).path)
        show(.working, first ? "Setting up ChromeOS" : "Updating ChromeOS VM", first ? "" : "Your account, files and apps stay as they are.", button: nil, progress: true, quitTitle: first ? "Stop" : "Quit")
        quit.isHidden = !first; bar.isIndeterminate = true; bar.startAnimation(nil); detail.stringValue = ""; var message = ""
        work = setup(["--storage", "\(sizes[max(0, storage.indexOfSelectedItem)])"], line: { line in
            let w = line.split(separator: " ", maxSplits: 3).map(String.init)
            if w.first == "@step", w.count == 4 { if first { self.body.stringValue = "Step \(w[1]) of \(w[2]): \(w[3])" }; self.bar.isIndeterminate = true; self.bar.startAnimation(nil); self.detail.stringValue = "" }
            else if w.first == "@progress", w.count >= 2 { self.bar.stopAnimation(nil); self.bar.isIndeterminate = false; self.bar.doubleValue = Double(w[1]) ?? 0; self.detail.stringValue = w.dropFirst(2).joined(separator: " ") }
            else if line.hasPrefix("@error ") { message = String(line.dropFirst(7)).replacingOccurrences(of: "\\n", with: "\n") }
        }) { status, error in
            self.work = nil
            if self.wantsQuit { NSApp.reply(toApplicationShouldTerminate: true) }
            else if status == 0 { self.start() }
            else { self.fail(first ? "ChromeOS couldn't be set up" : "ChromeOS VM couldn't be updated", message.isEmpty ? String(error.suffix(400)) : message) }
        }
    }

    func fail(_ title: String, _ text: String) { show(.failed, title, text, button: "Try Again", progress: false); go.action = #selector(tryAgain) }
    @objc func tryAgain() { go.action = #selector(goPressed); if FileManager.default.fileExists(atPath: home.appendingPathComponent("tools/setup.py").path) { doSetup() } else { welcome() } }

    func start() {
        show(.starting, "Starting ChromeOS", "Its window opens in a moment.", button: nil, progress: true); quit.isHidden = true; detail.stringValue = ""; bar.isIndeterminate = true; bar.startAnimation(nil)
        work = run("/bin/bash", ["./start-rauru.sh", imagePath, vmName]) { status, error in
            self.work = nil
            if status == 0, let p = vmProcess() { self.attach(p) } else { self.fail("ChromeOS didn't start", error.isEmpty ? "It stopped right away. See logs/\(vmName)-gpu.log." : String(error.suffix(600))) }
        }
    }

    /// ChromeOS has a window of its own; this app stays in the Dock for quitting, and leaves when ChromeOS does.
    func attach(_ p: pid_t) {
        vm = p; state = .running; window.orderOut(nil); bar.stopAnimation(nil); front()
        watch = Timer(timeInterval: 0.5, repeats: true) { _ in if kill(self.vm, 0) != 0 { self.watch?.invalidate(); if self.wantsQuit { NSApp.reply(toApplicationShouldTerminate: true) } else { NSApp.terminate(nil) } } }
        RunLoop.main.add(watch!, forMode: .common)                                                                  // also while waiting to quit
    }
    func front() { NSRunningApplication(processIdentifier: vm)?.activate(options: [.activateAllWindows]) }
    func applicationShouldHandleReopen(_ a: NSApplication, hasVisibleWindows: Bool) -> Bool { if state == .running { front() } else { window.makeKeyAndOrderFront(nil) }; return false }
    func windowShouldClose(_ w: NSWindow) -> Bool { NSApp.terminate(nil); return false }

    func applicationShouldTerminate(_ a: NSApplication) -> NSApplication.TerminateReply {
        if wantsQuit { return .terminateLater }
        switch state {
        case .starting: NSSound.beep(); return .terminateCancel                                                     // a second or two
        case .working:
            wantsQuit = true; detail.stringValue = "Stopping…"; quit.isEnabled = false; work?.interrupt(); return .terminateLater  // setup.py tidies up; a download goes on next time
        case .running where kill(vm, 0) == 0:
            wantsQuit = true; shutDown(); return .terminateLater
        default: work?.terminate(); return .terminateNow
        }
    }

    func shutDown() {
        show(.stopping, "Shutting down ChromeOS", "This takes a few seconds.", button: nil, progress: true); quit.isHidden = true; detail.stringValue = ""; bar.isIndeterminate = true; bar.startAnimation(nil)
        let key = home.appendingPathComponent("testing_rsa").path
        _ = run("/usr/bin/ssh", ["-i", key, "-p", sshPort, "-o", "ConnectTimeout=5", "-o", "UserKnownHostsFile=/dev/null", "-o", "StrictHostKeyChecking=no", "-o", "LogLevel=ERROR", "-o", "BatchMode=yes", "root@127.0.0.1", "/sbin/shutdown -h now || /sbin/poweroff"]) { _, _ in }
        DispatchQueue.main.asyncAfter(deadline: .now() + 30) {                                                      // it's stuck: ask, never pull the plug silently
            guard kill(self.vm, 0) == 0 else { return }
            let a = NSAlert(); a.messageText = "ChromeOS doesn't shut down"; a.informativeText = "You can wait, or turn it off. Turning it off can lose work that isn't saved."
            a.addButton(withTitle: "Wait"); a.addButton(withTitle: "Turn Off")
            if a.runModal() == .alertSecondButtonReturn { kill(self.vm, SIGTERM) } else { self.wantsQuit = false; NSApp.reply(toApplicationShouldTerminate: false); self.state = .running; self.window.orderOut(nil) }
        }
    }
}

let app = NSApplication.shared, delegate = App(); app.delegate = delegate; app.setActivationPolicy(.regular); app.run()
