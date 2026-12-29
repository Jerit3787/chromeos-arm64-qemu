// icon.swift OUT.iconset: draws the app's icon.
import AppKit
let out = CommandLine.arguments[1]; try! FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)
func color(_ h: Int) -> NSColor { NSColor(srgbRed: CGFloat(h >> 16 & 255) / 255, green: CGFloat(h >> 8 & 255) / 255, blue: CGFloat(h & 255) / 255, alpha: 1) }
for (n, px) in [("16x16", 16), ("16x16@2x", 32), ("32x32", 32), ("32x32@2x", 64), ("128x128", 128), ("128x128@2x", 256), ("256x256", 256), ("256x256@2x", 512), ("512x512", 512), ("512x512@2x", 1024)] {
    let r = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: px, pixelsHigh: px, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: r); let s = CGFloat(px) / 1024; let t = NSAffineTransform(); t.scale(by: s); t.concat()
    func box(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ r: CGFloat) -> NSBezierPath { NSBezierPath(roundedRect: NSRect(x: x, y: y, width: w, height: h), xRadius: r, yRadius: r) }
    NSGradient(starting: color(0x2f6f73), ending: color(0x173f47))!.draw(in: box(100, 100, 824, 824, 186), angle: -90)
    color(0xf4efe4).setFill(); box(262, 392, 500, 340, 40).fill(); box(192, 316, 640, 56, 28).fill()                     // a laptop
    color(0x173f47).setFill(); box(294, 424, 436, 276, 16).fill()
    color(0xe9a23b).setFill(); box(326, 456, 118, 212, 14).fill(); color(0x7fb7a6).setFill(); box(464, 456, 234, 96, 14).fill(); color(0xf4efe4).setFill(); box(464, 572, 234, 96, 14).fill()
    NSGraphicsContext.current!.flushGraphics(); try! r.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: "\(out)/icon_\(n).png"))
}
