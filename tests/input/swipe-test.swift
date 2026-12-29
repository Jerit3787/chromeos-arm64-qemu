// Does macOS still react to three-finger swipes while an app has captured the trackpad with presentation options (no permission needed)?
// Asks for six swipes (the first two without capture, to prove that a reaction is seen) and writes what happened to the file given. Closes by itself after three minutes. Escape closes it.
// --see: without fingers, opens Mission Control in each mode and checks that this test notices it.
// Build: swiftc -o swipe-test tests/input/swipe-test.swift
import AppKit

let light: NSApplication.PresentationOptions = [.autoHideDock, .disableProcessSwitching]
let full: NSApplication.PresentationOptions = [.hideDock, .hideMenuBar, .disableProcessSwitching]
let steps: [(name: String, options: NSApplication.PresentationOptions, up: Bool)] =
    [("normal", [], true), ("normal", [], false), ("light", light, true), ("light", light, false), ("full", full, true), ("full", full, false)]
let out = CommandLine.arguments.dropFirst().first { !$0.hasPrefix("--") }.map { URL(fileURLWithPath: $0) }
var log = ""
func note(_ s: String) { log += s + "\n"; print(s); if let out { try? log.write(to: out, atomically: true, encoding: .utf8) } }

/// Mission Control is drawn by WindowManager (macOS 27; by the Dock before): full-width windows that aren't there otherwise.
func overview() -> Bool {
    let all = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] ?? []
    return all.contains { $0["kCGWindowOwnerName"] as? String == "WindowManager" && [14, 19].contains($0["kCGWindowLayer"] as? Int ?? 0) }
}

final class Pad: NSView {
    let text = NSTextField(wrappingLabelWithString: ""); var step = 0, most = 0, start: NSPoint?, moved = NSPoint.zero, seen = false, watching = false, ending = false, spaces = 0
    override var acceptsFirstResponder: Bool { true }
    override init(frame: NSRect) {
        super.init(frame: frame); allowedTouchTypes = [.indirect]; wantsRestingTouches = false
        text.font = .systemFont(ofSize: 22, weight: .medium); text.alignment = .center; text.frame = bounds.insetBy(dx: 40, dy: 70); text.autoresizingMask = [.width, .height]; addSubview(text)
    }
    required init?(coder: NSCoder) { fatalError() }
    func begin() {
        most = 0; start = nil; moved = .zero; ending = false; spaces = 0; seen = false; watching = false
        guard step < steps.count else { NSApp.presentationOptions = []; text.stringValue = "Done, thank you.\nThis window closes by itself."; note("done"); DispatchQueue.main.asyncAfter(deadline: .now() + 2) { NSApp.terminate(nil) }; return }
        let s = steps[step]; NSApp.presentationOptions = s.options
        text.stringValue = "\(step + 1) of \(steps.count)\n\nKeep the mouse in this window.\nSwipe \(s.up ? "UP" : "LEFT") with three fingers, then lift them.\n\n" + (step == 0 ? "Mission Control should open. Swipe down to come back." : step == 1 ? "Your Mac should move to the next desktop. It comes back by itself." : "If your Mac reacts, swipe back.")
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { self.watching = true }
    }
    func touches(_ e: NSEvent) {
        let t = e.touches(matching: .touching, in: self); most = max(most, t.count)
        if t.count >= 3 {
            let c = NSPoint(x: t.map { $0.normalizedPosition.x }.reduce(0, +) / CGFloat(t.count), y: t.map { $0.normalizedPosition.y }.reduce(0, +) / CGFloat(t.count))
            if let s = start { let m = NSPoint(x: c.x - s.x, y: c.y - s.y); if hypot(m.x, m.y) > hypot(moved.x, moved.y) { moved = m } } else { start = c }
        }
        if t.isEmpty, most >= 3, !ending { finish() }
    }
    func finish() {
        guard !ending, step < steps.count else { return }
        ending = true
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.5) { self.report() }
    }
    func report() {
        if overview() { text.stringValue = "Swipe down with three fingers to come back."; DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { self.report() }; return }
        let s = steps[step], far = s.up ? moved.y > 0.15 && moved.y > abs(moved.x) : moved.x < -0.15 && -moved.x > abs(moved.y)
        note(String(format: "%d %@ %@: fingers %d, moved %.2f %.2f, Mission Control %@, desktop changes %d%@", step + 1, s.name, s.up ? "up" : "left", most, moved.x, moved.y, seen ? "OPENED" : "no", spaces, far ? "" : "  (not a clear swipe, asked again)"))
        if far { step += 1 }
        NSApp.activate(ignoringOtherApps: true); window?.makeKeyAndOrderFront(nil); begin()
    }
    override func touchesBegan(with e: NSEvent) { touches(e) }
    override func touchesMoved(with e: NSEvent) { touches(e) }
    override func touchesEnded(with e: NSEvent) { touches(e) }
    override func touchesCancelled(with e: NSEvent) { most = max(most, start == nil ? 0 : 3); if start != nil { note("  touches cancelled"); finish() } }
    override func keyDown(with e: NSEvent) { if e.keyCode == 53 { NSApp.terminate(nil) } }
}

final class Test: NSObject, NSApplicationDelegate {
    var window: NSWindow!
    func applicationDidFinishLaunching(_ n: Notification) {
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 760, height: 420), styleMask: [.titled, .closable], backing: .buffered, defer: false)
        window.title = "Swipe test"; let pad = Pad(frame: window.contentLayoutRect); window.contentView = pad; window.center(); window.makeKeyAndOrderFront(nil); window.makeFirstResponder(pad); NSApp.activate(ignoringOtherApps: true)
        NSWorkspace.shared.notificationCenter.addObserver(forName: NSWorkspace.activeSpaceDidChangeNotification, object: nil, queue: .main) { _ in pad.spaces += 1 }
        RunLoop.main.add(Timer(timeInterval: 0.05, repeats: true) { _ in if pad.watching, overview() { pad.seen = true } }, forMode: .common)
        if CommandLine.arguments.contains("--check") {                                                              // without fingers: every set of options is one macOS takes
            for s in steps { NSApp.presentationOptions = s.options; note("\(s.name): \(NSApp.presentationOptions == s.options ? "taken" : "refused")") }
            NSApp.presentationOptions = []; NSApp.terminate(nil); return
        }
        if CommandLine.arguments.contains("--see") { see(["normal", "light", "full"]); return }
        pad.begin(); DispatchQueue.main.asyncAfter(deadline: .now() + 180) { note("time is up"); NSApp.terminate(nil) }
    }
    func see(_ names: [String]) {
        guard let n = names.first, let s = steps.first(where: { $0.name == n }) else { NSApp.presentationOptions = []; NSApp.terminate(nil); return }
        func toggle() { let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/bin/open"); p.arguments = ["-a", "Mission Control"]; try? p.run() }
        NSApp.activate(ignoringOtherApps: true); NSApp.presentationOptions = s.options; let before = overview()
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.7) { toggle() }
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.2) { let open = overview(); note("see \(n): before \(before), opened \(open)"); if open { toggle() } }
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.7) { note("see \(n): after \(overview())"); self.see(Array(names.dropFirst())) }
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ a: NSApplication) -> Bool { true }
}
let app = NSApplication.shared, test = Test(); app.delegate = test; app.setActivationPolicy(.regular); app.run()
