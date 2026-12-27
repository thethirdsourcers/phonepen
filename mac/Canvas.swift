import AppKit

/// Drawing shared by the window, the screen overlay and export. Expects a top-left origin, in page units.
enum Render {
    static func color(_ rgb: Int, dark: Bool) -> NSColor {
        let c = rgb == 0 && dark ? 0xFFFFFF : rgb // black ink turns white on dark paper
        return NSColor(srgbRed: CGFloat(c >> 16 & 255) / 255, green: CGFloat(c >> 8 & 255) / 255, blue: CGFloat(c & 255) / 255, alpha: 1)
    }

    static func paper(_ p: Paper, size: CGSize, in cg: CGContext) {
        cg.setFillColor(p == .dark ? NSColor(srgbRed: 0.11, green: 0.11, blue: 0.12, alpha: 1).cgColor : NSColor.white.cgColor)
        cg.fill(CGRect(origin: .zero, size: size))
        guard p == .lined || p == .grid else { return }
        let step: CGFloat = p == .lined ? 90 : 60
        cg.setStrokeColor(NSColor(srgbRed: 0.80, green: 0.85, blue: 0.92, alpha: 1).cgColor)
        cg.setLineWidth(2)
        for y in stride(from: step, to: size.height, by: step) { cg.move(to: CGPoint(x: 0, y: y)); cg.addLine(to: CGPoint(x: size.width, y: y)) }
        if p == .grid {
            for x in stride(from: step, to: size.width, by: step) { cg.move(to: CGPoint(x: x, y: 0)); cg.addLine(to: CGPoint(x: x, y: size.height)) }
        }
        cg.strokePath()
    }

    static func strokes(_ all: [Stroke], dark: Bool, in cg: CGContext) {
        cg.setLineCap(.round)
        cg.setLineJoin(.round)
        for s in all where s.highlighter && s.pts.count >= 3 { // under the ink, as one path so overlaps don't darken
            cg.setStrokeColor(color(s.rgb, dark: dark).withAlphaComponent(0.4).cgColor)
            cg.setLineWidth(CGFloat(s.pts[2]))
            cg.move(to: s.point(0))
            for i in stride(from: 0, to: s.pts.count, by: 3) { cg.addLine(to: s.point(i)) }
            cg.strokePath()
        }
        for s in all where !s.highlighter {
            cg.setStrokeColor(color(s.rgb, dark: dark).cgColor)
            for i in stride(from: 0, to: s.pts.count, by: 3) {
                cg.setLineWidth(CGFloat(s.pts[i + 2]))
                cg.move(to: s.point(max(i - 3, 0)))
                cg.addLine(to: s.point(i))
                cg.strokePath()
            }
        }
    }

    static func page(_ p: Page, in cg: CGContext) {
        cg.saveGState()
        cg.translateBy(x: 0, y: p.size.height)
        cg.scaleBy(x: 1, y: -1)
        paper(p.paper, size: p.size, in: cg)
        strokes(p.strokes, dark: p.paper == .dark, in: cg)
        cg.restoreGState()
    }

    static func png(_ p: Page) -> Data? {
        guard let cg = CGContext(data: nil, width: Int(p.size.width), height: Int(p.size.height), bitsPerComponent: 8, bytesPerRow: 0,
                                 space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        page(p, in: cg)
        return cg.makeImage().flatMap { NSBitmapImageRep(cgImage: $0).representation(using: .png, properties: [:]) }
    }

    static func pdf(_ pages: [Page]) -> Data {
        let data = NSMutableData()
        let cg = CGContext(consumer: CGDataConsumer(data: data)!, mediaBox: nil, nil)!
        for p in pages {
            // 0.3 brings the phone's pixels to about A4 landscape width
            var box = CGRect(x: 0, y: 0, width: p.size.width * 0.3, height: p.size.height * 0.3)
            cg.beginPage(mediaBox: &box)
            cg.scaleBy(x: 0.3, y: 0.3)
            page(p, in: cg)
            cg.endPage()
        }
        cg.closePDF()
        return data as Data
    }
}

private extension Stroke {
    func point(_ i: Int) -> CGPoint { CGPoint(x: CGFloat(pts[i]), y: CGFloat(pts[i + 1])) }
}

private final class InkView: NSView {
    var size = CGSize(width: 1, height: 1)
    var paper: Paper?
    var dark = false
    var strokes: [Stroke] = []
    override var isFlipped: Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        let cg = NSGraphicsContext.current!.cgContext
        cg.scaleBy(x: bounds.width / size.width, y: bounds.height / size.height)
        if let paper { Render.paper(paper, size: size, in: cg) }
        Render.strokes(strokes, dark: dark, in: cg)
    }
}

/// Finished ink and the stroke being drawn are separate views, so writing never redraws the whole page.
final class CanvasView: NSView {
    private let margin: CGFloat
    private let card = NSView(), base = InkView(), live = InkView(), dot = NSView()
    private var size = CGSize(width: 1, height: 1)
    private var dotAt: (point: CGPoint, diameter: CGFloat)?
    override var isFlipped: Bool { true }

    init(margin: CGFloat) {
        self.margin = margin
        super.init(frame: .zero)
        for v in [card, base, live, dot] { v.wantsLayer = true; addSubview(v) }
        if margin > 0 {
            card.shadow = NSShadow()
            card.layer!.backgroundColor = NSColor.white.cgColor
            card.layer!.cornerRadius = 10
            card.layer!.shadowOpacity = 0.18
            card.layer!.shadowRadius = 14
            card.layer!.shadowOffset = CGSize(width: 0, height: -4)
            for v in [base, live] { v.layer!.cornerRadius = 10; v.layer!.masksToBounds = true }
        }
        dot.isHidden = true
    }
    required init?(coder: NSCoder) { fatalError() }

    func show(size: CGSize, paper: Paper?, strokes: [Stroke]) {
        if self.size != size { self.size = size; needsLayout = true }
        base.size = size
        live.size = size
        base.paper = paper
        base.dark = paper == .dark
        base.strokes = strokes
        base.needsDisplay = true
    }

    func setLive(_ s: Stroke?, dark: Bool) {
        live.strokes = s.map { [$0] } ?? []
        live.dark = dark
        live.needsDisplay = true
    }

    /// Shows where the pen is: the ink's colour and thickness, or a ring for the eraser.
    func setDot(_ p: CGPoint?, diameter: CGFloat, color: NSColor?) {
        dotAt = p.map { ($0, diameter) }
        dot.layer!.backgroundColor = color?.withAlphaComponent(0.75).cgColor ?? NSColor.gray.withAlphaComponent(0.15).cgColor
        dot.layer!.borderColor = (color == nil ? NSColor.gray : NSColor.white).cgColor
        placeDot()
    }

    private func placeDot() {
        dot.isHidden = dotAt == nil
        guard let d = dotAt else { return }
        let k = base.frame.width / size.width, w = max(d.diameter * k, 8)
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        dot.frame = CGRect(x: base.frame.minX + d.point.x * k - w / 2, y: base.frame.minY + d.point.y * k - w / 2, width: w, height: w)
        dot.layer!.cornerRadius = w / 2
        dot.layer!.borderWidth = 1
        CATransaction.commit()
    }

    override func layout() {
        super.layout()
        let area = bounds.insetBy(dx: margin, dy: margin)
        guard area.width > 0, area.height > 0 else { return }
        let k = min(area.width / size.width, area.height / size.height)
        let r = CGRect(x: area.midX - size.width * k / 2, y: area.midY - size.height * k / 2, width: size.width * k, height: size.height * k)
        for v in [card, base, live] { v.frame = r }
        base.needsDisplay = true
        live.needsDisplay = true
        placeDot()
    }
}

/// A see-through layer over a display or a window. Clicks pass through it, so the Mac stays usable while you draw.
@MainActor final class Overlay {
    let canvas = CanvasView(margin: 0)
    private let panel: NSPanel
    var visible = true { didSet { if visible != oldValue { panel.alphaValue = visible ? 1 : 0 } } }

    init(_ place: CGRect) {
        panel = NSPanel(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        panel.backgroundColor = .clear
        panel.isOpaque = false
        panel.hasShadow = false
        panel.ignoresMouseEvents = true
        panel.hidesOnDeactivate = false
        panel.canHide = false // stays when PhonePen's own window is hidden
        panel.isReleasedWhenClosed = false
        panel.level = .screenSaver
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        panel.contentView = canvas
        move(to: place)
        panel.orderFrontRegardless()
    }

    func move(to place: CGRect) {
        let flipped = CGRect(x: place.minX, y: NSScreen.screens[0].frame.height - place.maxY, width: place.width, height: place.height)
        panel.setFrame(flipped, display: true)
    }

    func close() { panel.close() }
}
