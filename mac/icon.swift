// Draws the app icon: swift icon.swift out.iconset
import AppKit
let out = CommandLine.arguments[1]
try! FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)
for size in [16, 32, 128, 256, 512] { for scale in [1, 2] {
    let px = size * scale, k = CGFloat(px) / 1024
    let cg = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                       bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    cg.scaleBy(x: k, y: k)
    cg.addPath(CGPath(roundedRect: CGRect(x: 100, y: 100, width: 824, height: 824), cornerWidth: 185, cornerHeight: 185, transform: nil))
    cg.setFillColor(CGColor(srgbRed: 0.07, green: 0.07, blue: 0.09, alpha: 1))
    cg.fillPath()
    cg.setLineCap(.round); cg.setLineWidth(62)
    cg.setStrokeColor(.white)
    cg.move(to: CGPoint(x: 270, y: 420))
    cg.addCurve(to: CGPoint(x: 512, y: 500), control1: CGPoint(x: 340, y: 720), control2: CGPoint(x: 470, y: 720))
    cg.addCurve(to: CGPoint(x: 700, y: 560), control1: CGPoint(x: 550, y: 300), control2: CGPoint(x: 640, y: 330))
    cg.strokePath()
    cg.setFillColor(CGColor(srgbRed: 0.35, green: 0.62, blue: 1, alpha: 1))
    cg.fillEllipse(in: CGRect(x: 690, y: 630, width: 110, height: 110))
    let png = NSBitmapImageRep(cgImage: cg.makeImage()!).representation(using: .png, properties: [:])!
    try! png.write(to: URL(fileURLWithPath: "\(out)/icon_\(size)x\(size)\(scale == 2 ? "@2x" : "").png"))
} }
