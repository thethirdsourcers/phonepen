import AppKit

/// Pen as mouse. Points are 0...1 across the chosen display or window. macOS ignores these events until Accessibility is allowed.
@MainActor final class Pointer {
    var display = CGRect.zero // global coordinates with a top-left origin, unlike NSScreen's
    private var pressed: (right: Bool, at: CGPoint, dragging: Bool)?
    private var last = CGPoint.zero
    private var clicks = (count: 0, at: CGPoint.zero, time: Date.distantPast)

    static var allowed: Bool { AXIsProcessTrusted() }

    static func askPermission() {
        _ = AXIsProcessTrustedWithOptions(["AXTrustedCheckOptionPrompt": true] as CFDictionary)
    }

    func start(on place: CGRect) {
        display = place
        if !Self.allowed { Self.askPermission() }
    }

    func move(_ unit: CGPoint) { post(.mouseMoved, global(unit), pressure: 0) }

    func down(_ unit: CGPoint, right: Bool, pressure: Double) {
        let p = global(unit)
        let again = Date().timeIntervalSince(clicks.time) < NSEvent.doubleClickInterval && hypot(p.x - clicks.at.x, p.y - clicks.at.y) < 12
        clicks = (again ? clicks.count + 1 : 1, p, Date())
        pressed = (right, p, false)
        post(right ? .rightMouseDown : .leftMouseDown, p, pressure: pressure)
    }

    func drag(_ unit: CGPoint, pressure: Double) {
        guard let start = pressed else { return }
        let p = global(unit)
        // A pen tap always wobbles a little: stay a click until it has clearly moved.
        guard start.dragging || hypot(p.x - start.at.x, p.y - start.at.y) > 4 else { return }
        pressed!.dragging = true
        post(start.right ? .rightMouseDragged : .leftMouseDragged, p, pressure: pressure)
    }

    func up() {
        guard let start = pressed else { return }
        post(start.right ? .rightMouseUp : .leftMouseUp, last, pressure: 0)
        pressed = nil
    }

    private func global(_ u: CGPoint) -> CGPoint {
        CGPoint(x: display.minX + min(u.x * display.width, display.width - 1), y: display.minY + min(u.y * display.height, display.height - 1))
    }

    private func post(_ type: CGEventType, _ p: CGPoint, pressure: Double) {
        last = p
        guard let e = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: p,
                              mouseButton: pressed?.right == true ? .right : .left) else { return }
        if pressed != nil {
            e.setIntegerValueField(.mouseEventClickState, value: Int64(clicks.count))
            e.setIntegerValueField(.mouseEventSubtype, value: Int64(CGEventMouseSubtype.tabletPoint.rawValue))
            e.setDoubleValueField(.mouseEventPressure, value: pressure)
            e.setDoubleValueField(.tabletEventPointPressure, value: pressure)
        }
        e.post(tap: .cghidEventTap)
    }
}
