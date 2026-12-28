import AppKit
import CryptoKit

/// Run by build.sh.
@MainActor func selfCheck() {
    _ = NSApplication.shared
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("phonepen-check-\(UUID())")
    defer { try? FileManager.default.removeItem(at: folder) }
    func run(_ m: Model, _ lines: String...) { lines.forEach { m.apply($0[...]) } }

    let m = Model(folder: folder)
    run(m, "m 1 1 1", "s 2000 1000", "d 100 100 0.5 0", "m 300 100 0.5", "m 1 2", "m nan 1 1", "m 1 1e9 1", "junk", "c", "c color 9", "u")
    precondition(m.page.size == CGSize(width: 2000, height: 1000))
    precondition(m.page.strokes.count == 1 && m.page.strokes[0].pts.count == 6)

    run(m, "c tool highlighter", "d 0 500 1 0", "m 900 500 1", "u", "d 200 120 1 1", "u") // pen button erases the first stroke
    precondition(m.page.strokes.count == 1 && m.page.strokes[0].highlighter)
    run(m, "c undo")
    precondition(m.page.strokes.count == 2 && m.canRedo)
    run(m, "c redo", "c undo", "c undo", "c undo")
    precondition(m.page.strokes.isEmpty && !m.canUndo)
    run(m, "c redo", "c clear", "c undo")
    precondition(m.page.strokes.count == 1)
    run(m, "c tool eraser", "c rgb 12AB9F")
    precondition(m.tool == .pen && m.inkColor == 0x12AB9F && m.colorIndex == 4)
    run(m, "c rgb 12345", "c rgb -12345", "c rgb 12345G", "c rgb")
    precondition(m.inkColor == 0x12AB9F)
    run(m, "c color 0")
    let strokes = m.page.strokes
    run(m, "c delete \(UUID().uuidString)") // another page than the one that was confirmed
    precondition(m.page.strokes == strokes)

    run(m, "c next", "c next") // adds one page, then stops: it's still blank
    precondition(m.pages.count == 2 && m.current == 1 && !m.canNext)
    run(m, "s 1000 1000", "c prev", "d 500 500 1 0", "u") // a page keeps its proportions on another phone
    precondition(m.page.strokes.last!.pts[0] == 1000 && m.page.strokes.last!.pts[1] == 500)
    precondition(Render.png(m.page)!.count > 100 && Render.pdf(m.pages).starts(with: Data("%PDF".utf8)))

    let before = m.page.strokes.count
    run(m, "c mode screen", "d 500 500 1 0", "u", "c clear", "c mode page") // screen drawings never touch the page
    precondition(m.page.strokes.count == before)
    precondition(m.state.show == "off" && m.screenSource == nil) // the phone never gets the screen without asking

    run(m, "c tool pen", "c size 0")
    let thin = m.state.width
    run(m, "c size 99")
    precondition(m.size == 10 && m.state.width > thin * 10)
    run(m, "c tool eraser", "c size 1", "c tool pen")
    precondition(m.size == 10) // each tool keeps its own size

    let app = Target(id: "a1", name: "x", app: true)
    precondition(Targets.all().contains { !$0.app && $0.id.hasPrefix("d") } && !Targets.all().contains { $0.id == app.id })
    for t in Targets.all() where t.app { precondition(Targets.icon(t.id)!.count * 4 / 3 < 60_000) } // has to fit in one frame
    var none: CGWindowID?
    if case .gone = Targets.place("a999999", window: &none) {} else { preconditionFailure() }

    // What the phone is told, played back, is what the page holds.
    func replay(_ old: [Stroke], _ frames: [Data]) -> [Stroke] {
        var out = old, pts: [Float] = []
        for f in frames {
            precondition(f.count <= 65535 - 16)
            let j = try! JSONSerialization.jsonObject(with: f) as! [String: Any], at = j["at"] as? Int ?? 0
            if j["ink"] as! String == "cut" { out.removeSubrange(at..<(at + (j["drop"] as! Int))) }
            guard j["ink"] as! String == "add" else { continue }
            Data(base64Encoded: j["pts"] as! String)!.withUnsafeBytes { pts += Array($0.bindMemory(to: Float.self)) }
            if j["more"] as! Bool { continue }
            var s = Stroke(rgb: j["rgb"] as! Int, highlighter: j["highlighter"] as! Bool)
            for i in stride(from: 0, to: pts.count, by: 3) { s.add(CGPoint(x: Double(pts[i]), y: Double(pts[i + 1])), width: Double(pts[i + 2])) }
            out.insert(s, at: at)
            pts = []
        }
        return out
    }
    let ink = (0..<6).map { n in
        var s = Stroke(rgb: n, highlighter: n == 2)
        for i in 0..<(n == 3 ? 10_000 : 4) { s.add(CGPoint(x: i % 900, y: n * 10), width: 4) }
        return s
    }
    for (old, new) in [([], ink), (ink, []), (ink, ink), (ink, [ink[0], ink[4]]), ([ink[1], ink[5]], ink), (Array(ink[0..<3]), Array(ink[2..<6]))] {
        precondition(replay(old, InkFrames.make(from: old, to: new, width: 900)) == new)
    }
    for n in [1, 65517, 65518, 200_000] {
        let picture = Data((0..<n).map { UInt8(truncatingIfNeeded: $0) }), pieces = ScreenVideo.pieces(picture)
        precondition(pieces.allSatisfy { $0.count <= 65535 - 16 && $0[0] == 1 } && pieces.map { $0[1] } == Array(repeating: 0, count: pieces.count - 1) + [1])
        precondition(pieces.reduce(Data()) { $0 + $1.dropFirst(2) } == picture)
    }
    var parts = Data([0, 0, 0, 2, 7, 8, 0, 0, 0, 1, 9]), cut = Data([0, 0, 0, 9, 1])
    precondition(ScreenVideo.startCodes(&parts) && parts == Data([0, 0, 0, 1, 7, 8, 0, 0, 0, 1, 9]) && !ScreenVideo.startCodes(&cut))
    precondition(Updates.newer("1.10.0", than: "1.9.2") && Updates.newer("2.0", than: "1.9.9") && !Updates.newer("1.2.0", than: "1.2.0"))
    precondition(!Updates.newer("1.1.9", than: "1.2.0") && !Updates.newer("new", than: "1.0.0") && !Updates.newer("", than: "1.0.0"))

    m.saveNow()
    let again = Model(folder: folder)
    precondition(again.pages.count == 2 && again.page.strokes.count == 2 && again.problem == nil)
    try! Data("broken".utf8).write(to: folder.appendingPathComponent("notes.json"))
    precondition(Model(folder: folder).problem != nil)
    precondition(try! FileManager.default.contentsOfDirectory(atPath: folder.path).contains { $0.hasPrefix("notes-unreadable") })

    let mac = P256.KeyAgreement.PrivateKey(), phone = P256.KeyAgreement.PrivateKey().publicKey.x963Representation
    var a = try! SecureChannel(mine: mac, phone: phone, phoneNonce: Data(count: 16), macNonce: Data(count: 16))
    let first = try! a.seal(Data("hi".utf8)), second = try! a.seal(Data("hi".utf8))
    precondition(first != second && first.count == 18 && (try? a.open(first)) == nil) // our own frame can't be played back to us
    print("selfcheck ok")
}
