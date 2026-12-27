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

    run(m, "c next", "c next") // adds one page, then stops: it's still blank
    precondition(m.pages.count == 2 && m.current == 1 && !m.canNext)
    run(m, "s 1000 1000", "c prev", "d 500 500 1 0", "u") // a page keeps its proportions on another phone
    precondition(m.page.strokes.last!.pts[0] == 1000 && m.page.strokes.last!.pts[1] == 500)
    precondition(Render.png(m.page)!.count > 100 && Render.pdf(m.pages).starts(with: Data("%PDF".utf8)))

    let before = m.page.strokes.count
    run(m, "c mode screen", "d 500 500 1 0", "u", "c clear", "c mode page") // screen drawings never touch the page
    precondition(m.page.strokes.count == before)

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
