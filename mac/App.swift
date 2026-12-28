import CoreImage.CIFilterBuiltins
import SwiftUI
import UniformTypeIdentifiers

@main enum Main {
    static func main() {
        if CommandLine.arguments.contains("--selfcheck") { selfCheck() } else { PhonePenApp.main() }
    }
}

@MainActor final class AppDelegate: NSObject, NSApplicationDelegate {
    static let folder = URL.applicationSupportDirectory.appendingPathComponent("PhonePen")
    let model = Model(folder: folder)
    let updates = Updates()
    private(set) var link: Link?
    var openMain: () -> Void = {}

    func applicationDidFinishLaunching(_ note: Notification) {
        NSWindow.allowsAutomaticWindowTabbing = false
        model.modeChanged = { [weak self] mode, done in self?.makeRoom(for: mode, then: done) }
        do {
            link = try Link(model: model, folder: Self.folder)
            if link!.paired.isEmpty { link!.startPairing() }
        } catch { model.report("Can't listen for the phone: \(error.localizedDescription)") }
        updates.start()
        // Quit has to work while the pairing code is open
        NotificationCenter.default.addObserver(forName: NSWindow.willBeginSheetNotification, object: nil, queue: .main) { note in
            let window = note.object as? NSWindow
            DispatchQueue.main.async { window?.attachedSheet?.preventsApplicationTerminationWhenModal = false }
        }
        // The apps listed in the menu bar menu
        NotificationCenter.default.addObserver(forName: NSMenu.didBeginTrackingNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.model.refreshTargets() }
        }
    }

    /// Outside Notes PhonePen lives in the menu bar only.
    func makeRoom(for mode: Mode, then done: @escaping () -> Void) {
        if mode == .page { showWindow(); return done() }
        if mode == .mouse && !Pointer.allowed { return done() } // the window explains how to allow it
        guard let full = NSApp.windows.first(where: { $0.styleMask.contains(.fullScreen) }) else {
            NSApp.setActivationPolicy(.accessory)
            NSApp.hide(nil)
            return done()
        }
        // A full-screen window has to leave its Space before it can be hidden.
        var token: NSObjectProtocol?
        token = NotificationCenter.default.addObserver(forName: NSWindow.didExitFullScreenNotification, object: full, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                NotificationCenter.default.removeObserver(token!)
                if let self, self.model.mode == mode { self.makeRoom(for: mode, then: done) }
            }
        }
        full.toggleFullScreen(nil)
    }

    func showWindow() {
        NSApp.setActivationPolicy(.regular)
        NSApp.unhide(nil)
        openMain()
        NSApp.activate(ignoringOtherApps: true)
    }

    func pair() {
        showWindow()
        link?.startPairing()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false } // stays in the menu bar
    func applicationWillTerminate(_ note: Notification) { model.saveNow() }
}

struct PhonePenApp: App {
    @NSApplicationDelegateAdaptor private var delegate: AppDelegate

    var body: some Scene {
        let model = delegate.model
        Window("PhonePen", id: "main") { ContentView(model: model, delegate: delegate) }
            .defaultSize(width: 1180, height: 800)
            .commands {
                CommandGroup(replacing: .newItem) { Button("New Page") { model.command(["new"]) }.keyboardShortcut("n") }
                CommandGroup(replacing: .saveItem) { Button("Export as PDF…") { exportPDF(model) }.keyboardShortcut("e") }
                CommandGroup(replacing: .undoRedo) {
                    Button("Undo") { model.command(["undo"]) }.keyboardShortcut("z").disabled(!model.canUndo)
                    Button("Redo") { model.command(["redo"]) }.keyboardShortcut("z", modifiers: [.command, .shift]).disabled(!model.canRedo)
                }
                CommandGroup(replacing: .pasteboard) { Button("Copy Page as Image") { copyPage(model) }.keyboardShortcut("c") }
                CommandMenu("Page") {
                    Button("Previous Page") { model.command(["prev"]) }.keyboardShortcut("[").disabled(!model.canPrev)
                    Button("Next Page") { model.command(["next"]) }.keyboardShortcut("]").disabled(!model.canNext)
                }
                CommandGroup(after: .appInfo) { Button("Check for Updates…") { delegate.showWindow(); delegate.updates.checkNow() } }
                CommandGroup(after: .appSettings) { Button("Pair a Phone…") { delegate.pair() } }
                CommandMenu("Pen") {
                    ForEach(Array(Mode.allCases.enumerated()), id: \.element) { i, m in
                        Button(m.title) { model.command(["mode", m.rawValue]) }.keyboardShortcut(KeyEquivalent(Character("\(i + 1)")))
                    }
                }
            }
        MenuBarExtra { MenuContent(model: model, delegate: delegate) } label: { MenuIcon(delegate: delegate) }
    }
}

@MainActor private func copyPage(_ model: Model) {
    guard let png = Render.png(model.page) else { return model.report("The page couldn't be copied.") }
    NSPasteboard.general.clearContents()
    NSPasteboard.general.setData(png, forType: .png)
}

@MainActor private func exportPDF(_ model: Model) {
    let panel = NSSavePanel()
    panel.allowedContentTypes = [.pdf]
    panel.nameFieldStringValue = "PhonePen notes.pdf"
    guard panel.runModal() == .OK, let url = panel.url else { return }
    do { try Render.pdf(model.pages).write(to: url, options: .atomic) } catch {
        model.report("The PDF couldn't be saved: \(error.localizedDescription)")
    }
}

private extension Model {
    var connection: String { phoneName.map { "Connected to \($0)" } ?? "Waiting for phone" }
}

private extension Mode {
    var title: String { switch self { case .page: "Notes"; case .screen: "Draw on Screen"; case .mouse: "Mouse" } }
    var icon: String { switch self { case .page: "note.text"; case .screen: "display"; case .mouse: "cursorarrow" } }
}

private struct Canvas: NSViewRepresentable {
    let view: CanvasView
    func makeNSView(context: Context) -> CanvasView { view }
    func updateNSView(_ v: CanvasView, context: Context) {}
}

/// PhonePen's logo as a menu bar icon; in colour while the pen covers the screen.
private struct MenuIcon: View {
    let delegate: AppDelegate
    @Environment(\.openWindow) private var openWindow

    var body: some View {
        Image(nsImage: Self.logo(active: delegate.model.mode != .page))
            .accessibilityLabel("PhonePen")
            .onAppear { delegate.openMain = { openWindow(id: "main") } }
    }

    static func logo(active: Bool) -> NSImage {
        let image = NSImage(size: NSSize(width: 20, height: 18), flipped: true) { _ in
            let line = NSBezierPath()
            line.move(to: NSPoint(x: 2, y: 12.5))
            line.curve(to: NSPoint(x: 9.5, y: 10), controlPoint1: NSPoint(x: 4, y: 3), controlPoint2: NSPoint(x: 8, y: 3))
            line.curve(to: NSPoint(x: 15.5, y: 8.5), controlPoint1: NSPoint(x: 10.5, y: 16), controlPoint2: NSPoint(x: 13.5, y: 15.5))
            line.lineWidth = 2
            line.lineCapStyle = .round
            (active ? NSColor.systemBlue : .black).setStroke()
            line.stroke()
            (active ? NSColor.systemBlue : .black).setFill()
            NSBezierPath(ovalIn: NSRect(x: 14.7, y: 2.2, width: 3.8, height: 3.8)).fill()
            return true
        }
        image.isTemplate = !active
        return image
    }
}

private struct MenuContent: View {
    let model: Model
    let delegate: AppDelegate

    var body: some View {
        Text(model.connection + (model.delay.map { " · \($0) ms" } ?? ""))
        Divider()
        Button("Notes") { model.command(["mode", "page"]) }
        targets("Draw on", .screen)
        targets("Mouse on", .mouse)
        if model.mode == .screen {
            Divider()
            Button("Undo") { model.command(["undo"]) }.disabled(!model.canUndo)
            Button("Clear Drawing") { model.command(["clear"]) }
            Toggle("Show the Screen on the Phone", isOn: Binding(get: { model.showing == .on }, set: { model.command(["show", $0 ? "on" : "off"]) }))
            Button("Stop Drawing on Screen") { model.command(["mode", "page"]) }
        }
        Divider()
        if let new = delegate.updates.available { Button("Get PhonePen \(new)…") { delegate.updates.open() } }
        Button("Show PhonePen") { delegate.showWindow() }
        Button("Pair a Phone…") { delegate.pair() }
        Button("Quit PhonePen") { NSApp.terminate(nil) }
    }

    private func targets(_ title: String, _ mode: Mode) -> some View {
        Menu(title) {
            ForEach(model.targets, id: \.id) { t in
                Toggle(t.name, isOn: Binding(get: { model.mode == mode && model.targetID == t.id },
                                             set: { _ in model.command(["mode", mode.rawValue, t.id]) }))
            }
        }
    }
}

private struct PairingSheet: View {
    let code: String
    let link: Link?
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(spacing: 14) {
            Text("Pair your phone").font(.title2.weight(.semibold))
            if let qr = Self.qr(code) {
                Image(nsImage: qr).interpolation(.none).resizable().frame(width: 250, height: 250)
                    .padding(14).background(.white, in: RoundedRectangle(cornerRadius: 16))
                    .accessibilityLabel("Pairing QR code")
            }
            Text("Open PhonePen on the phone, tap Scan QR Code and point it here.\nBoth must be on the same Wi-Fi.")
                .multilineTextAlignment(.center)
            Text("The code works once, and only while it’s on screen. Don’t share a picture of it.")
                .font(.callout).foregroundStyle(.secondary).multilineTextAlignment(.center)
            HStack {
                if link?.paired.isEmpty == false {
                    Button("Forget Paired Phones", role: .destructive) { link?.forgetPhones(); dismiss() }
                }
                Spacer()
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
        }
        .padding(24)
        .frame(width: 400)
    }

    private static func qr(_ text: String) -> NSImage? {
        let f = CIFilter.qrCodeGenerator()
        f.message = Data(text.utf8)
        f.correctionLevel = "M"
        guard let out = f.outputImage, let cg = CIContext().createCGImage(out, from: out.extent) else { return nil }
        return NSImage(cgImage: cg, size: out.extent.size)
    }
}

struct ContentView: View {
    let model: Model
    let delegate: AppDelegate
    @State private var copied = false
    @State private var deleting = "" // the id of the page
    @State private var confirmDelete = false
    @State private var guide = false

    var body: some View {
        VStack(spacing: 0) {
            if delegate.updates.text != nil { UpdateBanner(updates: delegate.updates) }
            if model.mode != .page { ModeBanner(model: model, delegate: delegate) }
            Canvas(view: model.canvas)
                .accessibilityLabel("Page \(model.current + 1)")
                .overlay { if model.phoneName == nil && model.page.strokes.isEmpty { ConnectHint { delegate.pair() } } }
            ToolBar(model: model).padding(.bottom, 18)
        }
        .frame(minWidth: 760, minHeight: 460)
        .background(Color(nsColor: .underPageBackgroundColor).opacity(0.35))
        .navigationTitle("PhonePen")
        .navigationSubtitle(model.connection)
        .toolbar {
            ToolbarItemGroup(placement: .navigation) {
                Button("Previous page", systemImage: "chevron.left") { model.command(["prev"]) }.disabled(!model.canPrev)
                Text("\(model.current + 1) of \(model.pages.count)").monospacedDigit().foregroundStyle(.secondary).padding(.horizontal, 4)
                Button("Next page", systemImage: "chevron.right") { model.command(["next"]) }.disabled(!model.canNext)
            }
            if model.phoneName != nil, let ms = model.delay { ToolbarItem(placement: .navigation) { Signal(ms: ms) } }
            ToolbarItem(placement: .principal) {
                Picker("Mode", selection: Binding(get: { model.mode }, set: { model.command(["mode", $0.rawValue]) })) {
                    ForEach(Mode.allCases, id: \.self) { Label($0.title, systemImage: $0.icon).labelStyle(.titleAndIcon).tag($0) }
                }
                .pickerStyle(.segmented)
            }
            ToolbarItemGroup(placement: .primaryAction) {
                Button("New page", systemImage: "plus") { model.command(["new"]) }.disabled(model.mode != .page)
                Menu("Paper", systemImage: "squareshape.split.3x3") {
                    Picker("Paper", selection: Binding(get: { model.page.paper }, set: { model.command(["paper", $0.rawValue]) })) {
                        ForEach(Paper.allCases, id: \.self) { Text($0.rawValue.capitalized).tag($0) }
                    }
                    .pickerStyle(.inline)
                }
                Button("Copy page as image", systemImage: copied ? "checkmark" : "doc.on.doc") {
                    copyPage(model)
                    copied = true
                    Task { try? await Task.sleep(for: .seconds(1.5)); copied = false }
                }
                Button("Export as PDF", systemImage: "square.and.arrow.up") { exportPDF(model) }
                Button("Delete page", systemImage: "trash") { deleting = model.page.id.uuidString; confirmDelete = true }.disabled(model.mode != .page)
                Button("How to use the pen", systemImage: "info.circle") { guide = true }
                    .popover(isPresented: $guide, arrowEdge: .bottom) { Guide() }
            }
        }
        .sheet(isPresented: Binding(get: { model.pairingCode != nil }, set: { if !$0 { delegate.link?.stopPairing() } })) {
            PairingSheet(code: model.pairingCode ?? "", link: delegate.link)
        }
        .confirmationDialog("Delete this page?", isPresented: $confirmDelete) {
            Button("Delete Page", role: .destructive) { model.command(["delete", deleting]) }
        } message: { Text("This can’t be undone.") }
        .alert("PhonePen", isPresented: Binding(get: { model.problem != nil }, set: { if !$0 { model.report(nil) } })) {
            Button("OK") {}
        } message: { Text(model.problem ?? "") }
    }
}

private struct Guide: View {
    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            section("On the phone screen", [
                ("Write", "Only the pen draws. Fingers and palm are ignored."),
                ("Hover", "Hold the pen just above the phone to see where it is."),
                ("Hold the pen button and write", "Erases. In Mouse mode it right-clicks."),
            ])
            section("In the air", [
                ("Press the button", "Pen or eraser"),
                ("Press twice", "Undo"),
                ("Hold and flick left or right", "Previous or next page"),
                ("Hold and flick up", "Next colour"),
                ("Hold and flick down", "Notes or Draw on Screen"),
                ("Hold and draw a circle", "Clear the page"),
            ])
            Text("Turn air gestures on once, on the phone: Settings > Advanced features > S Pen > Air actions > App actions > PhonePen.")
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            section("Keyboard", [
                ("⌘1  ⌘2  ⌘3", "Notes, Draw on Screen, Mouse"),
                ("⌘Z  ⇧⌘Z", "Undo, redo"),
                ("⌘C  ⌘E", "Copy page as image, export PDF"),
                ("⌘N  ⌘[  ⌘]", "New, previous, next page"),
            ])
        }
        .padding(20)
        .frame(width: 440)
    }

    private func section(_ title: String, _ rows: [(String, String)]) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(title).font(.headline)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 14, verticalSpacing: 6) {
                ForEach(rows, id: \.0) { r in
                    GridRow {
                        Text(r.0).fontWeight(.medium).frame(width: 170, alignment: .leading)
                        Text(r.1).foregroundStyle(.secondary)
                    }
                }
            }
        }
    }
}

private struct ConnectHint: View {
    let pair: () -> Void
    var body: some View {
        VStack(spacing: 10) {
            Image(systemName: "applepencil.and.scribble").font(.system(size: 40, weight: .light))
            Text("Open PhonePen on your phone").font(.title3.weight(.medium))
            Text("Same Wi-Fi as this Mac. It connects by itself once paired.").font(.callout)
            Button("Pair a Phone…", action: pair).padding(.top, 4)
        }
        .foregroundStyle(.gray)
    }
}

/// How good the connection to the phone is: bars like a phone's own signal, and the time there and back.
private struct Signal: View {
    let ms: Int

    var body: some View {
        let bars = Model.bars(ms)
        HStack(alignment: .center, spacing: 6) {
            HStack(alignment: .bottom, spacing: 2) {
                ForEach(0..<4) { i in
                    RoundedRectangle(cornerRadius: 1)
                        .fill(i >= bars ? Color.secondary.opacity(0.3) : bars == 1 ? .red : bars == 2 ? .orange : .green)
                        .frame(width: 3.5, height: 4 + CGFloat(i) * 3)
                }
            }
            Text("\(ms) ms").monospacedDigit().foregroundStyle(.secondary)
        }
        .padding(.horizontal, 8)
        .help("Connection to your phone")
        .accessibilityElement()
        .accessibilityLabel("Connection to your phone: \(bars) of 4, \(ms) milliseconds")
    }
}

private struct UpdateBanner: View {
    let updates: Updates

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: "arrow.down.circle")
            Text(updates.text ?? "")
            Spacer()
            Button(updates.available == nil ? "OK" : "Later") { updates.dismiss() }
            if updates.available != nil { Button("Get Update") { updates.open() }.buttonStyle(.borderedProminent) }
        }
        .padding(.horizontal, 16).padding(.vertical, 8)
        .background(Color.accentColor.opacity(0.14))
    }
}

private struct ModeBanner: View {
    let model: Model
    let delegate: AppDelegate
    @State private var allowed = Pointer.allowed

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: model.mode == .screen ? "display" : "cursorarrow")
            if model.mode == .screen {
                Text("The pen draws on top of your screen. Clicks pass through.")
            } else if allowed {
                Text("The pen moves the mouse. Hold the pen button for right-click.")
            } else {
                Text("Turn on PhonePen in Accessibility settings to let the pen move the mouse.")
                Button("Open Settings") {
                    NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!)
                }
            }
            Spacer()
            Button("Back to Notes") { model.command(["mode", "page"]) }
        }
        .padding(.horizontal, 16).padding(.vertical, 8)
        .background(Color.accentColor.opacity(0.14))
        .onChange(of: allowed) { if allowed { delegate.makeRoom(for: model.mode) {} } } // just allowed: carry on in the menu bar
        .task { while !Task.isCancelled { allowed = Pointer.allowed; try? await Task.sleep(for: .seconds(1)) } }
    }
}

/// The system's colour panel, for the user's own colour.
@MainActor private final class ColorPanel: NSObject {
    static let shared = ColorPanel()
    private weak var model: Model?

    func show(_ model: Model) {
        self.model = nil // setting the colour below isn't a choice
        let panel = NSColorPanel.shared
        panel.showsAlpha = false
        panel.setTarget(self)
        panel.setAction(#selector(picked))
        panel.color = Render.color(model.inkColor, dark: false)
        self.model = model
        panel.orderFront(nil)
    }

    @objc private func picked(_ panel: NSColorPanel) {
        guard let c = panel.color.usingColorSpace(.sRGB) else { return }
        let rgb = [c.redComponent, c.greenComponent, c.blueComponent].reduce(0) { $0 << 8 | Int((min(max($1, 0), 1) * 255).rounded()) }
        if let model, rgb != model.inkColor { model.command(["rgb", String(format: "%06X", rgb)]) }
    }
}

private struct ToolBar: View {
    let model: Model

    var body: some View {
        HStack(spacing: 6) {
            tool("Pen", "pencil.tip", .pen)
            tool("Highlighter", "highlighter", .highlighter)
            tool("Eraser", "eraser", .eraser)
            Divider().frame(height: 22).padding(.horizontal, 4)
            ForEach(Array(model.palette.enumerated()), id: \.offset) { i, rgb in
                let on = model.tool != .eraser && model.colorIndex == i
                button(i == 4 ? "Any colour" : "Colour \(i + 1)", on: false) {
                    model.command(["color", "\(i)"])
                    if i == 4 { ColorPanel.shared.show(model) }
                } label: {
                    Circle().fill(Color(nsColor: Render.color(rgb, dark: false)))
                        .overlay {
                            if i == 4 { Circle().strokeBorder(AngularGradient(colors: [.red, .yellow, .green, .cyan, .blue, .pink, .red], center: .center), lineWidth: 4) }
                            else { Circle().strokeBorder(.primary.opacity(0.25), lineWidth: 1) }
                        }
                        .frame(width: 20, height: 20)
                        .padding(4)
                        .overlay { if on { Circle().strokeBorder(Color.accentColor, lineWidth: 2) } }
                }
                .accessibilityAddTraits(on ? .isSelected : [])
            }
            Divider().frame(height: 22).padding(.horizontal, 4)
            Circle().frame(width: 4, height: 4).accessibilityHidden(true)
            Slider(value: Binding(get: { Double(model.size) }, set: { model.command(["size", "\(Int($0.rounded()))"]) }), in: 0...10) { Text("Thickness") }
                .labelsHidden().controlSize(.small).frame(width: 120).help("Thickness")
                .overlay(alignment: .trailing) { // macOS leaves the part after the thumb nearly invisible on dark
                    Capsule().fill(.white.opacity(0.2)).frame(width: 102 * (1 - Double(model.size) / 10), height: 4).allowsHitTesting(false)
                }
            Circle().frame(width: 14, height: 14).accessibilityHidden(true)
            Divider().frame(height: 22).padding(.horizontal, 4)
            button("Undo", on: false) { model.command(["undo"]) } label: { Image(systemName: "arrow.uturn.backward") }.disabled(!model.canUndo)
            button("Redo", on: false) { model.command(["redo"]) } label: { Image(systemName: "arrow.uturn.forward") }.disabled(!model.canRedo)
            button("Clear", on: false) { model.command(["clear"]) } label: { Image(systemName: "xmark.bin") }
        }
        .font(.system(size: 16))
        .padding(.horizontal, 10).padding(.vertical, 6)
        .background(.regularMaterial, in: Capsule())
        .overlay { Capsule().strokeBorder(.primary.opacity(0.08)) }
        .shadow(color: .black.opacity(0.12), radius: 10, y: 3)
        .disabled(model.mode == .mouse)
        .opacity(model.mode == .mouse ? 0.4 : 1)
    }

    private func tool(_ name: String, _ icon: String, _ t: Tool) -> some View {
        button(name, on: model.tool == t) { model.command(["tool", t.rawValue]) } label: { Image(systemName: icon) }
    }

    private func button(_ name: String, on: Bool, action: @escaping () -> Void, @ViewBuilder label: () -> some View) -> some View {
        Button(action: action) {
            label()
                .frame(width: 34, height: 34)
                .background(on ? Color.accentColor.opacity(0.2) : .clear, in: Circle())
                .foregroundStyle(on ? Color.accentColor : .primary)
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .help(name)
        .accessibilityLabel(name)
        .accessibilityAddTraits(on ? .isSelected : [])
    }
}
