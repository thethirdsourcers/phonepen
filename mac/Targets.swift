import AppKit

/// Something the pen can cover: a display ("d<id>") or an app's window ("a<pid>").
struct Target: Codable, Equatable {
    var id, name: String
    var app: Bool
}

@MainActor enum Targets {
    enum Place { case at(CGRect), hidden, gone } // global coordinates with a top-left origin, unlike NSScreen's

    static func all() -> [Target] {
        let screens = NSScreen.screens.enumerated().map { i, s in Target(id: "d\(s.displayID)", name: "Screen \(i + 1): \(s.localizedName)", app: false) }
        let owners = Set(windows(.optionAll).map(\.pid))
        let apps = NSWorkspace.shared.runningApplications
            .filter { $0.activationPolicy == .regular && $0 != .current && owners.contains($0.processIdentifier) }
            .map { Target(id: "a\($0.processIdentifier)", name: $0.localizedName ?? "App", app: true) }
            .sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
        return screens + apps
    }

    /// The app's icon as a small PNG for the phone.
    static func icon(_ id: String) -> Data? {
        guard id.hasPrefix("a"), let icon = app(id)?.icon,
              let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 112, pixelsHigh: 112, bitsPerSample: 8, samplesPerPixel: 4,
                                            hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
              let context = NSGraphicsContext(bitmapImageRep: bitmap) else { return nil }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        icon.draw(in: NSRect(x: 0, y: 0, width: 112, height: 112))
        NSGraphicsContext.restoreGraphicsState()
        return bitmap.representation(using: .png, properties: [:])
    }

    static func underCursor() -> String {
        "d\((NSScreen.screens.first { $0.frame.contains(NSEvent.mouseLocation) } ?? NSScreen.screens[0]).displayID)"
    }

    static func bringForward(_ id: String) {
        guard id.hasPrefix("a"), let url = app(id)?.bundleURL else { return }
        let how = NSWorkspace.OpenConfiguration()
        how.activates = true
        NSWorkspace.shared.openApplication(at: url, configuration: how)
    }

    /// `window` remembers which of the app's windows is covered, so the ink doesn't jump to another one.
    static func place(_ id: String, window: inout CGWindowID?) -> Place {
        if id.hasPrefix("d") {
            guard let display = CGDirectDisplayID(id.dropFirst()), CGDisplayIsActive(display) != 0 else { return .gone }
            return .at(CGDisplayBounds(display))
        }
        guard let app = app(id) else { return .gone }
        guard app.isActive else { return .hidden }
        let mine = windows([.optionOnScreenOnly, .excludeDesktopElements]).filter { $0.pid == app.processIdentifier }
        guard let w = mine.first(where: { $0.id == window }) ?? mine.first else { return .hidden }
        window = w.id
        return .at(w.bounds)
    }

    private static func app(_ id: String) -> NSRunningApplication? {
        pid_t(id.dropFirst()).flatMap { NSRunningApplication(processIdentifier: $0) }.flatMap { $0.isTerminated ? nil : $0 }
    }

    /// Normal windows, front to back. Small ones are panels and helpers.
    private static func windows(_ which: CGWindowListOption) -> [(id: CGWindowID, pid: pid_t, bounds: CGRect)] {
        (CGWindowListCopyWindowInfo(which, kCGNullWindowID) as? [[String: Any]] ?? []).compactMap { w in
            guard w[kCGWindowLayer as String] as? Int == 0, let id = w[kCGWindowNumber as String] as? CGWindowID,
                  let pid = w[kCGWindowOwnerPID as String] as? pid_t, let b = w[kCGWindowBounds as String] as? NSDictionary,
                  let r = CGRect(dictionaryRepresentation: b), r.width > 200, r.height > 200 else { return nil }
            return (id, pid, r)
        }
    }
}

private extension NSScreen {
    var displayID: CGDirectDisplayID {
        deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? CGDirectDisplayID ?? CGMainDisplayID()
    }
}
