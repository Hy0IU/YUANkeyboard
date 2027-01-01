import AppKit

let source = URL(fileURLWithPath: CommandLine.arguments[1])
let iconset = URL(fileURLWithPath: CommandLine.arguments[2])
guard let artwork = NSImage(contentsOf: source) else {
    throw CocoaError(.fileReadCorruptFile, userInfo: [NSURLErrorKey: source])
}

for base in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let side = base * scale
        let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: side, pixelsHigh: side,
                                      bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
                                      isPlanar: false, colorSpaceName: .deviceRGB,
                                      bytesPerRow: 0, bitsPerPixel: 0)!
        let context = NSGraphicsContext(bitmapImageRep: bitmap)!
        // Keep the same transparent margin as the previous macOS icon.
        let inset = CGFloat(side) * 92 / 1024
        let bounds = NSRect(x: 0, y: 0, width: side, height: side)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        context.cgContext.clear(bounds)
        context.imageInterpolation = .high
        artwork.draw(in: bounds.insetBy(dx: inset, dy: inset))
        NSGraphicsContext.restoreGraphicsState()

        let suffix = scale == 1 ? "" : "@2x"
        let filename = "icon_\(base)x\(base)\(suffix).png"
        try bitmap.representation(using: .png, properties: [:])!.write(to: iconset.appendingPathComponent(filename))
    }
}
