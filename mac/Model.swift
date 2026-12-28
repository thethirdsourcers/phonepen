import AppKit
import Observation

enum Tool: String, CaseIterable { case pen, highlighter, eraser }
enum Mode: String, CaseIterable { case page, screen, mouse }
/// Whether the phone shows the screen it draws on. `ask`: macOS has to allow it first.
enum Showing: String { case off, on, ask }
enum Paper: String, Codable, CaseIterable { case plain, lined, grid, dark }

struct Stroke: Codable, Equatable {
    var rgb: Int
    var highlighter = false
    /// x, y, width triples, in page units.
    var pts: [Float] = []
    var bounds = CGRect.null

    mutating func add(_ p: CGPoint, width: CGFloat) {
        pts += [Float(p.x), Float(p.y), Float(width)]
        bounds = bounds.union(CGRect(x: p.x - width / 2, y: p.y - width / 2, width: width, height: width))
    }

    func touches(_ p: CGPoint, radius: CGFloat) -> Bool {
        guard bounds.insetBy(dx: -radius, dy: -radius).contains(p) else { return false }
        for i in stride(from: 0, to: pts.count, by: 3) {
            let j = max(i - 3, 0)
            let a = CGPoint(x: Double(pts[j]), y: Double(pts[j + 1])), b = CGPoint(x: Double(pts[i]), y: Double(pts[i + 1]))
            let dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy
            let t = len == 0 ? 0 : min(max(((p.x - a.x) * dx + (p.y - a.y) * dy) / len, 0), 1)
            if hypot(p.x - a.x - t * dx, p.y - a.y - t * dy) <= radius + CGFloat(pts[i + 2]) / 2 { return true }
        }
        return false
    }
}

struct Page: Codable {
    var id = UUID()
    var size: CGSize
    var paper = Paper.plain
    var strokes: [Stroke] = []
}

struct Notebook: Codable {
    var pages: [Page]
    var current: Int
}

/// What the phone needs to draw its buttons. Sent whenever it changes.
struct PadState: Codable, Equatable {
    var tool, mode: String
    var colors: [String]
    var color, size: Int
    var width: Double // of the current tool, in phone pixels
    var undo, redo, prev, next: Bool
    var aspect: Double
    var targets: [Target]
    var target: String
    var show: String
}

/// The notebook and the current tool. The phone only sends pen movement and button presses; everything is decided here.
@MainActor @Observable final class Model {
    // The last one is the user's own: "c rgb RRGGBB" changes it.
    private var penColors = [0x000000, 0xE53935, 0x1E66F5, 0x2E9E44, 0x8E44AD]
    private var highlighterColors = [0xFFD60A, 0x7CE38B, 0xFF8AC4, 0x7CC4FF, 0xFFA94D]

    private(set) var pages: [Page]
    private(set) var current: Int
    private(set) var tool = Tool.pen
    private(set) var penColor = 0
    private(set) var highlighterColor = 0
    private var sizes: [Tool: Int] = [.pen: 3, .highlighter: 4, .eraser: 5] // 0...10, each tool keeps its own
    private(set) var mode = Mode.page
    private(set) var problem: String?
    var phoneName: String? // nil when no phone is connected
    var delay: Int? // to the phone and back, in milliseconds
    /// The connection as bars, 1 to 4. The same limits as on the phone.
    static func bars(_ ms: Int) -> Int { ms < 20 ? 4 : ms < 40 ? 3 : ms < 80 ? 2 : 1 }
    var pairingCode: String? // text of the QR code while it is on screen
    private(set) var targets: [Target] = []
    private(set) var targetID = "" // what the pen covers outside Notes
    private(set) var showing = Showing.off // not saved: every start begins with off

    private var overlayStrokes: [Stroke] = []
    private var undoStack: [UUID: [[Stroke]]] = [:]
    private var redoStack: [UUID: [[Stroke]]] = [:]

    @ObservationIgnored let canvas = CanvasView(margin: 24)
    @ObservationIgnored private var overlay: Overlay?
    @ObservationIgnored private var overlaySize = CGSize(width: 1, height: 1)
    @ObservationIgnored private var place = CGRect.zero
    @ObservationIgnored private var unitsPerPoint: CGFloat = 1
    @ObservationIgnored private var window: CGWindowID?
    @ObservationIgnored private var tracker: Timer?
    /// Gets PhonePen's own window out of the way (or back), then calls the closure.
    @ObservationIgnored var modeChanged: (Mode, @escaping () -> Void) -> Void = { _, done in done() }
    @ObservationIgnored private let overlayID = UUID()
    @ObservationIgnored let pointer = Pointer()
    @ObservationIgnored var send: (PadState) -> Void = { _ in }
    @ObservationIgnored private var pad = CGSize(width: 2600, height: 1440)
    @ObservationIgnored private var live: Stroke?
    @ObservationIgnored private var erasing: (last: CGPoint, before: [Stroke])?
    @ObservationIgnored private let file: URL
    @ObservationIgnored private let disk = DispatchQueue(label: "phonepen.save")
    @ObservationIgnored private var pendingSave: DispatchWorkItem?

    init(folder: URL) {
        file = folder.appendingPathComponent("notes.json")
        pages = []
        current = 0
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            if FileManager.default.fileExists(atPath: file.path) {
                do {
                    let book = try JSONDecoder().decode(Notebook.self, from: Data(contentsOf: file))
                    pages = book.pages
                    current = min(max(book.current, 0), max(pages.count - 1, 0))
                } catch {
                    // Never save over notes we couldn't read.
                    let aside = folder.appendingPathComponent("notes-unreadable-\(Int(Date().timeIntervalSince1970)).json")
                    try FileManager.default.moveItem(at: file, to: aside)
                    problem = "Your saved notes couldn't be read. They were kept as \(aside.lastPathComponent)."
                }
            }
        } catch { problem = "Notes can't be saved: \(error.localizedDescription)" }
        if pages.isEmpty { pages = [Page(size: pad)] }
        redraw()
    }

    // MARK: Input from the phone

    /// Comes from the network: anything malformed is ignored. Protocol: README.md
    func apply(_ line: Substring) {
        let f = line.split(separator: " ")
        guard let cmd = f.first else { return }
        if cmd == "c" { return command(f.dropFirst().map(String.init)) }
        let n = f.dropFirst().compactMap { Double($0) }.filter { abs($0) <= 20_000 }
        guard n.count == f.count - 1 else { return }
        switch (cmd, n.count) {
        case ("s", 2) where n[0] >= 100 && n[1] >= 100: setPad(CGSize(width: n[0], height: n[1]))
        case ("d", 4): penDown(at(n[0], n[1]), pressure: n[2], button: n[3] == 1)
        case ("m", 3): penMove(at(n[0], n[1]), pressure: n[2])
        case ("u", 0): penUp()
        case ("h", 2): hover(at(n[0], n[1]))
        case ("h", 0): hover(nil)
        default: break
        }
    }

    func command(_ a: [String]) {
        penUp()
        switch (a.first, a.count > 1 ? a[1] : "") {
        case ("tool", let t): tool = Tool(rawValue: t) ?? tool
        case ("color", let c):
            guard let i = Int(c), penColors.indices ~= i else { return }
            if tool == .highlighter { highlighterColor = i } else { penColor = i; tool = .pen }
        case ("rgb", let c):
            guard c.count == 6, let rgb = Int(c, radix: 16), rgb >= 0 else { return }
            if tool == .highlighter { highlighterColors[4] = rgb; highlighterColor = 4 } else { penColors[4] = rgb; penColor = 4; tool = .pen }
        case ("size", let s): sizes[tool] = Int(s).map { min(max($0, 0), 10) } ?? size
        case ("mode", let m): setMode(Mode(rawValue: m) ?? mode, on: a.count > 2 ? a[2] : nil)
        case ("targets", _): targets = Targets.all()
        case ("show", "off"): showing = .off
        case ("show", "on"):
            showing = CGPreflightScreenCaptureAccess() ? .on : .ask
            if showing == .ask { CGRequestScreenCaptureAccess() }
        case ("undo", _): swapHistory(from: \.undoStack, to: \.redoStack)
        case ("redo", _): swapHistory(from: \.redoStack, to: \.undoStack)
        case ("clear", _): if mode != .mouse, !strokes.isEmpty { remember(strokes); strokes = [] }
        case ("prev", _): if canPrev { current -= 1 }
        case ("next", _): if canNext { if current == pages.count - 1 { pages.append(blankPage()) }; current += 1 }
        case ("new", _): if mode == .page { pages.insert(blankPage(), at: current + 1); current += 1 }
        case ("delete", let id): // with the id of the page that was confirmed: the phone may have turned it since
            guard mode == .page, id.isEmpty || id == page.id.uuidString else { return }
            let gone = pages.remove(at: current)
            undoStack[gone.id] = nil
            redoStack[gone.id] = nil
            if pages.isEmpty { pages = [blankPage()] }
            current = min(current, pages.count - 1)
        case ("paper", let p): pages[current].paper = Paper(rawValue: p) ?? pages[current].paper
        default: return
        }
        changed()
    }

    private func setPad(_ s: CGSize) {
        guard s != pad || pages.contains(where: { $0.strokes.isEmpty && $0.size != s }) else { return }
        pad = s
        for i in pages.indices where pages[i].strokes.isEmpty { pages[i].size = s }
        changed()
    }

    /// Phone pixels to page units. The page sits centred on the pad with its own proportions, so circles stay circles.
    private func at(_ x: Double, _ y: Double) -> CGPoint {
        let s = surface, k = min(pad.width / s.width, pad.height / s.height)
        return CGPoint(x: min(max((x - (pad.width - s.width * k) / 2) / k, 0), s.width),
                       y: min(max((y - (pad.height - s.height * k) / 2) / k, 0), s.height))
    }

    private func penDown(_ p: CGPoint, pressure: Double, button: Bool) {
        penUp()
        hover(nil)
        if mode == .mouse { return pointer.down(unit(p), right: button, pressure: pressure) }
        if tool == .eraser || button {
            erasing = (p, strokes)
            erase(to: p)
        } else {
            live = Stroke(rgb: inkColor, highlighter: tool == .highlighter)
            penMove(p, pressure: pressure)
        }
    }

    private func penMove(_ p: CGPoint, pressure: Double) {
        if mode == .mouse { return pointer.drag(unit(p), pressure: pressure) }
        if erasing != nil { return erase(to: p) }
        guard live != nil else { return }
        // The lift-off sample has no pressure; keep the last width so the stroke doesn't end in a spike.
        let last = live!.pts.last.map { CGFloat($0) }
        live!.add(p, width: pressure <= 0 && last != nil ? last! : inkWidth(pressure))
        target.setLive(live, dark: onDark)
    }

    /// Also called when the phone disappears mid-stroke, so ink is kept and a mouse button never stays down.
    func penUp() {
        pointer.up()
        if let s = live {
            remember(strokes)
            strokes.append(s)
            live = nil
            target.setLive(nil, dark: onDark)
            changed()
        }
        if let e = erasing {
            erasing = nil
            hover(nil)
            if e.before.count != strokes.count { remember(e.before); changed() }
        }
    }

    private func erase(to p: CGPoint) {
        guard let from = erasing?.last else { return }
        erasing!.last = p
        let r = eraserRadius, steps = max(Int(hypot(p.x - from.x, p.y - from.y) / r), 1)
        let path = (1...steps).map { i in
            CGPoint(x: from.x + (p.x - from.x) * Double(i) / Double(steps), y: from.y + (p.y - from.y) * Double(i) / Double(steps))
        }
        let left = strokes.filter { s in !path.contains { s.touches($0, radius: r) } }
        if left.count != strokes.count { strokes = left; redraw(); send(state) }
        target.setDot(p, diameter: r * 2, color: nil)
    }

    func hover(_ p: CGPoint?) {
        if mode == .mouse { if let p { pointer.move(unit(p)) }; return }
        target.setDot(p, diameter: toolWidth,
                      color: tool == .eraser ? nil : Render.color(inkColor, dark: onDark))
    }

    // MARK: Current surface: the page, or the see-through layer over the screen

    private var strokes: [Stroke] {
        get { mode == .screen ? overlayStrokes : pages[current].strokes }
        set { if mode == .screen { overlayStrokes = newValue } else { pages[current].strokes = newValue } }
    }
    private var surfaceID: UUID { mode == .screen ? overlayID : pages[current].id }
    private var surface: CGSize { mode == .page ? pages[current].size : overlaySize }
    private var target: CanvasView { mode == .screen ? overlay?.canvas ?? canvas : canvas }
    private var onDark: Bool { mode != .screen && pages[current].paper == .dark }
    private func unit(_ p: CGPoint) -> CGPoint { CGPoint(x: p.x / surface.width, y: p.y / surface.height) }

    var inkColor: Int { tool == .highlighter ? highlighterColors[highlighterColor] : penColors[penColor] }
    private func inkWidth(_ pressure: Double) -> CGFloat {
        // Each step is the same relative change, so thin sizes are as easy to pick as thick ones.
        tool == .highlighter ? 24 * pow(1.2, CGFloat(size)) : (3 + 14 * min(max(pressure, 0), 1)) * 0.4 * pow(1.35, CGFloat(size))
    }
    private var eraserRadius: CGFloat { 10 * pow(1.25, CGFloat(size)) }
    private var toolWidth: CGFloat { tool == .eraser ? eraserRadius * 2 : inkWidth(0.4) }
    var size: Int { sizes[tool]! }

    var page: Page { pages[current] }
    /// What the phone shows under its pen.
    var phoneInk: (strokes: [Stroke], width: CGFloat) { (mode == .mouse ? [] : strokes, surface.width) }
    /// What the phone shows under that ink, in its own pixels.
    var screenSource: ScreenSource? {
        guard mode == .screen, showing == .on else { return nil }
        let k = min(1, pad.width / overlaySize.width, pad.height / overlaySize.height)
        let even = { (v: CGFloat) in max(Int(v * k / 2) * 2, 16) } // H.264 can't do odd sizes
        let width = even(overlaySize.width), height = even(overlaySize.height)
        if targetID.hasPrefix("d") { return CGDirectDisplayID(targetID.dropFirst()).map { ScreenSource(what: .display($0), width: width, height: height) } }
        return window.map { ScreenSource(what: .window($0), width: width, height: height) }
    }
    var palette: [Int] { tool == .highlighter ? highlighterColors : penColors }
    var colorIndex: Int { tool == .highlighter ? highlighterColor : penColor }
    var canUndo: Bool { mode != .mouse && undoStack[surfaceID]?.isEmpty == false }
    var canRedo: Bool { mode != .mouse && redoStack[surfaceID]?.isEmpty == false }
    var canPrev: Bool { mode == .page && current > 0 }
    var canNext: Bool { mode == .page && (current < pages.count - 1 || !pages[current].strokes.isEmpty) }

    private func blankPage() -> Page { Page(size: pad, paper: pages.isEmpty ? .plain : pages[min(current, pages.count - 1)].paper) }

    private func setMode(_ m: Mode, on id: String?) {
        targets = Targets.all()
        let to = m == .page ? "" : targets.first { $0.id == id }?.id ?? Targets.underCursor()
        guard m != mode || to != targetID else { return }
        hover(nil)
        tracker?.invalidate()
        overlay?.close()
        overlay = nil
        overlayStrokes = []
        undoStack[overlayID] = nil
        redoStack[overlayID] = nil
        mode = m
        targetID = to
        window = nil
        if m != .page {
            // Until an app's window shows up, use the main display's shape.
            if case .at(let r) = Targets.place(to, window: &window) { place = r } else { place = CGDisplayBounds(CGMainDisplayID()) }
            // Units match the phone's pixels, so ink is as thick as on a page.
            unitsPerPoint = min(pad.width / place.width, pad.height / place.height)
            overlaySize = CGSize(width: place.width * unitsPerPoint, height: place.height * unitsPerPoint)
            if m == .screen { overlay = Overlay(place) } else { pointer.start(on: place) }
            tracker = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.track() } }
        }
        modeChanged(m) { Targets.bringForward(to) }
    }

    /// Keeps the ink on its window as it moves, and out of sight while another app is in front.
    private func track() {
        let before = window
        defer { if window != before { send(state) } } // the phone may be showing the old one
        switch Targets.place(targetID, window: &window) {
        case .gone: command(["mode", mode.rawValue]) // app quit or display unplugged: fall back to a display
        case .hidden: overlay?.visible = false
        case .at(let r):
            overlay?.visible = true
            guard r != place else { return }
            let resized = r.size != place.size
            place = r
            overlay?.move(to: r)
            pointer.display = r
            if resized {
                overlaySize = CGSize(width: r.width * unitsPerPoint, height: r.height * unitsPerPoint)
                redraw()
                send(state)
            }
        }
    }

    func refreshTargets() { targets = Targets.all() }

    // MARK: Undo

    private func remember(_ before: [Stroke]) {
        undoStack[surfaceID, default: []].append(before)
        if undoStack[surfaceID]!.count > 100 { undoStack[surfaceID]!.removeFirst() }
        redoStack[surfaceID] = nil
    }

    private func swapHistory(from: ReferenceWritableKeyPath<Model, [UUID: [[Stroke]]]>,
                             to: ReferenceWritableKeyPath<Model, [UUID: [[Stroke]]]>) {
        guard mode != .mouse, let s = self[keyPath: from][surfaceID]?.popLast() else { return }
        self[keyPath: to][surfaceID, default: []].append(strokes)
        strokes = s
    }

    // MARK: Output

    private func redraw() {
        canvas.show(size: pages[current].size, paper: pages[current].paper, strokes: pages[current].strokes)
        overlay?.canvas.show(size: overlaySize, paper: nil, strokes: overlayStrokes)
    }

    var state: PadState {
        PadState(tool: tool.rawValue, mode: mode.rawValue, colors: palette.map { String(format: "%06X", $0) },
                 color: colorIndex, size: size, width: toolWidth, undo: canUndo, redo: canRedo, prev: canPrev, next: canNext,
                 aspect: surface.width / surface.height, targets: targets, target: targetID, show: showing.rawValue)
    }

    private func changed() {
        redraw()
        send(state)
        // shortcut: rewrites the whole notebook a second after a change, use one file per page if it reaches tens of MB
        guard pendingSave == nil else { return }
        let work = DispatchWorkItem { [weak self] in MainActor.assumeIsolated { self?.save() } }
        pendingSave = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 1, execute: work)
    }

    private func save() {
        pendingSave = nil
        let book = Notebook(pages: pages, current: current), file = file
        disk.async {
            var failure: String?
            do { try JSONEncoder().encode(book).write(to: file, options: .atomic) } catch { failure = error.localizedDescription }
            DispatchQueue.main.async { [failure] in
                MainActor.assumeIsolated {
                    if let failure { self.problem = "Notes can't be saved: \(failure)" }
                }
            }
        }
    }

    func saveNow() {
        penUp()
        if pendingSave != nil { pendingSave?.cancel(); save() }
        disk.sync {}
    }

    func report(_ text: String?) { problem = text }
}
