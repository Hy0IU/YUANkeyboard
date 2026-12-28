import AppKit
// Build-time vector art. The application never loads the drawing code.
let dir = URL(fileURLWithPath: CommandLine.arguments[1])
func rgb(_ h: Int) -> NSColor {
    NSColor(srgbRed: CGFloat(h >> 16) / 255, green: CGFloat(h >> 8 & 255) / 255,
            blue: CGFloat(h & 255) / 255, alpha: 1)
}
func draw() {
    let body = NSBezierPath(roundedRect: NSRect(x: 92, y: 92, width: 840, height: 840), xRadius: 190, yRadius: 190)
    let shadow = NSShadow()
    shadow.shadowOffset = NSSize(width: 0, height: -12)
    shadow.shadowBlurRadius = 24
    shadow.shadowColor = NSColor.black.withAlphaComponent(0.33)
    NSGraphicsContext.saveGraphicsState()
    shadow.set()
    rgb(0x0b1727).setFill()
    body.fill()
    NSGraphicsContext.restoreGraphicsState()
    NSGradient(colors: [rgb(0x214456), rgb(0x102434), rgb(0x0b1425)])!.draw(in:body,angle:-80)
    rgb(0x365a6a).setStroke()
    body.lineWidth = 4
    body.stroke()
    let plate = NSBezierPath(roundedRect: NSRect(x: 184, y: 313, width: 656, height: 398), xRadius: 84, yRadius: 84)
    shadow.shadowOffset = .zero
    shadow.shadowBlurRadius = 46
    shadow.shadowColor = rgb(0x34e6d2).withAlphaComponent(0.65)
    NSGraphicsContext.saveGraphicsState()
    shadow.set()
    rgb(0x63fae6).setStroke()
    plate.lineWidth = 20
    plate.stroke()
    NSGraphicsContext.restoreGraphicsState()
    NSGradient(colors:[rgb(0x98fbe0),rgb(0x31d4d8),rgb(0x58adff)])!.draw(in: NSBezierPath(roundedRect:NSRect(x:187,y:316,width:650,height:392),xRadius:80,yRadius:80),angle:-52)
    NSGradient(colors:[rgb(0x123a4a),rgb(0x0e1f32)])!.draw(in: NSBezierPath(roundedRect:NSRect(x:202,y:331,width:620,height:362),xRadius:70,yRadius:70),angle:-90)
    for row in 0...2 {
        for i in 0...5 {
            if row==2 && (2...4).contains(i) {continue}
            let w = row==2 && i==1 ? 351 : 72
            let key = NSBezierPath(roundedRect:NSRect(x:244+i*93,y:571-row*96,width:w,height:68),xRadius:16,yRadius:16)
            let bright = (row==2 && i==1)
            (bright ? rgb(0x60e7d8) : rgb(0xd5f6fc)).setFill()
            key.fill()
        }
    }
}
for base in [16,32,128,256,512] {
    for factor in 1...2 {
        let side=base*factor
        let bitmap = NSBitmapImageRep(bitmapDataPlanes:nil,pixelsWide:side,pixelsHigh:side,bitsPerSample:8,
           samplesPerPixel:4,hasAlpha:true,isPlanar:false,colorSpaceName:.deviceRGB,bytesPerRow:0,bitsPerPixel:0)!
        NSGraphicsContext.saveGraphicsState()
        let ctx=NSGraphicsContext(bitmapImageRep:bitmap)!
        NSGraphicsContext.current=ctx
        ctx.cgContext.scaleBy(x:CGFloat(side)/1024, y:CGFloat(side)/1024)
        draw()
        NSGraphicsContext.restoreGraphicsState()
        let suffix = factor == 1 ? "" : "@2x"
        let filename="icon_\(base)x\(base)\(suffix).png"
        try bitmap.representation(using:.png,properties:[:])!.write(to: dir.appendingPathComponent(filename))
    }
}
