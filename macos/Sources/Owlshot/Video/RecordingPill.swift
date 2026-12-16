import AppKit

/// Floating, draggable pill shown while recording: pulsing dot, MM:SS timer, pause/resume, stop.
/// `sharingType = .none` (and Owlshot's windows are excluded from the stream) so it never shows up in the video.
@MainActor
final class RecordingPill: NSObject {
    let panel: NSPanel
    let root: RoundedBox
    var onPauseToggle: ((Bool) -> Void)?
    var onStop: (() -> Void)?

    private let dot: RoundedBox
    private let timeLabel: NSTextField
    private let stateLabel: NSTextField
    private var pauseButton: IconButton?
    private var stopButton: IconButton?
    private var timer: Timer?
    private var startedAt = Date()
    private var pausedTotal: TimeInterval = 0
    private var pausedAt: Date?
    private var blink = false
    private let area: CGRect
    private let screenFrame: CGRect

    private(set) var isPaused = false

    /// `area` and `screenFrame` in AppKit global coordinates.
    init(area: CGRect, screenFrame: CGRect) {
        self.area = area
        self.screenFrame = screenFrame
        dot = RoundedBox(frame: NSRect(x: 0, y: 0, width: 10, height: 10), fill: Theme.stop, stroke: nil, radius: 5)
        timeLabel = UIFactory.label("00:00", font: Theme.mono(13, .semibold))
        stateLabel = UIFactory.label("", font: Theme.font(12, .medium), color: Theme.textDim)
        root = RoundedBox(frame: NSRect(x: 0, y: 0, width: 200, height: 40), fill: Theme.surface,
                          stroke: NSColor(hex: 0x2A2C32), radius: 20)
        panel = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 200, height: 40), styleMask: [.borderless, .nonactivatingPanel],
                        backing: .buffered, defer: false)
        super.init()
        panel.isReleasedWhenClosed = false
        panel.level = .statusBar
        panel.isFloatingPanel = true
        panel.hidesOnDeactivate = false
        panel.sharingType = .none
        panel.isMovableByWindowBackground = true
        panel.backgroundColor = .clear
        panel.isOpaque = false
        panel.hasShadow = true
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary]
        panel.contentView = root
        refresh()
    }

    var elapsed: TimeInterval {
        let pausedNow = pausedAt.map { Date().timeIntervalSince($0) } ?? 0
        return max(0, Date().timeIntervalSince(startedAt) - pausedTotal - pausedNow)
    }

    func show() {
        startedAt = Date()
        pausedTotal = 0
        pausedAt = nil
        isPaused = false
        refresh()
        place()
        if !AppEnv.headless { panel.orderFrontRegardless() }
        let timer = Timer(timeInterval: 0.5, target: self, selector: #selector(tick), userInfo: nil, repeats: true)
        RunLoop.main.add(timer, forMode: .common)
        self.timer = timer
    }

    func close() {
        timer?.invalidate()
        timer = nil
        panel.orderOut(nil)
        panel.close()
    }

    /// Rebuilds the content for the current language and state.
    func refresh() {
        root.subviews.forEach { $0.removeFromSuperview() }
        let pause = IconButton(symbol: isPaused ? "play.fill" : "pause.fill", fallback: isPaused ? "▶" : "Ⅱ",
                               side: 28, target: self, action: #selector(togglePause))
        pause.toolTip = L(isPaused ? .recResume : .recPause)
        let stop = IconButton(symbol: "stop.fill", fallback: "■", tint: Theme.stop, side: 28, target: self, action: #selector(stopClicked))
        stop.toolTip = L(.recStop)
        pauseButton = pause
        stopButton = stop
        stateLabel.stringValue = L(isPaused ? .recPaused : .statusRecording)
        stateLabel.sizeToFit()
        timeLabel.stringValue = RecordingPill.format(elapsed)
        timeLabel.sizeToFit()

        let height: CGFloat = 40
        var x: CGFloat = 14
        dot.setFrameOrigin(NSPoint(x: x, y: (height - 10) / 2))
        x += 10 + 8
        timeLabel.setFrameOrigin(NSPoint(x: x, y: (height - timeLabel.frame.height) / 2))
        // Room for "00:00:00" so the pill does not grow while recording.
        let timeWidth = max(timeLabel.frame.width, ("00:00:00" as NSString).size(withAttributes: [.font: Theme.mono(13, .semibold)]).width + 4)
        x += timeWidth + 6
        stateLabel.setFrameOrigin(NSPoint(x: x, y: (height - stateLabel.frame.height) / 2))
        let stateWidth = max(Strings.text(.recPaused, Strings.lang).width(Theme.font(12, .medium)),
                             Strings.text(.statusRecording, Strings.lang).width(Theme.font(12, .medium))) + 4
        x += stateWidth + 8
        pause.setFrameOrigin(NSPoint(x: x, y: (height - 28) / 2))
        x += 28 + 2
        stop.setFrameOrigin(NSPoint(x: x, y: (height - 28) / 2))
        x += 28 + 8
        for view in [dot, timeLabel, stateLabel, pause, stop] as [NSView] { root.addSubview(view) }
        root.frame = NSRect(x: 0, y: 0, width: ceil(x), height: height)
        var frame = panel.frame
        let top = frame.maxY
        frame.size = root.frame.size
        frame.origin.y = top - frame.height
        panel.setFrame(frame, display: true)
    }

    /// Below the recorded area, else above it, else inside its top edge; always on the same screen.
    private func place() {
        let size = panel.frame.size
        let visible = NSScreen.screens.first { $0.frame == screenFrame }?.visibleFrame ?? screenFrame
        var x = area.midX - size.width / 2
        x = min(max(x, visible.minX + 8), visible.maxX - size.width - 8)
        var y = area.minY - size.height - 12
        if y < visible.minY + 8 {
            y = area.maxY + 12
            if y + size.height > visible.maxY - 8 { y = area.maxY - size.height - 12 }
        }
        panel.setFrameOrigin(NSPoint(x: x, y: y))
    }

    static func format(_ seconds: TimeInterval) -> String {
        let total = Int(seconds)
        let h = total / 3600, m = (total / 60) % 60, s = total % 60
        return h > 0 ? String(format: "%d:%02d:%02d", h, m, s) : String(format: "%02d:%02d", m, s)
    }

    @objc private func tick() {
        blink.toggle()
        dot.fill = isPaused ? Theme.textMuted : (blink ? Theme.stop : Theme.stop.withAlphaComponent(0.35))
        timeLabel.stringValue = RecordingPill.format(elapsed)
        timeLabel.sizeToFit()
    }

    @objc private func togglePause() {
        isPaused.toggle()
        if isPaused {
            pausedAt = Date()
        } else if let since = pausedAt {
            pausedTotal += Date().timeIntervalSince(since)
            pausedAt = nil
        }
        onPauseToggle?(isPaused)
        refresh()
    }

    @objc private func stopClicked() {
        onStop?()
    }
}

/// Dashed coral outline around the recorded area (click-through, excluded from captures).
@MainActor
final class RecordingFrame {
    let window: NSWindow

    init(area: CGRect) {
        let frame = area.insetBy(dx: -3, dy: -3)
        window = NSWindow(contentRect: frame, styleMask: [.borderless], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.level = .statusBar
        window.backgroundColor = .clear
        window.isOpaque = false
        window.hasShadow = false
        window.ignoresMouseEvents = true
        window.sharingType = .none
        window.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary]
        window.contentView = DashedBorderView(frame: NSRect(origin: .zero, size: frame.size))
    }

    func show() {
        if !AppEnv.headless { window.orderFrontRegardless() }
    }

    func close() {
        window.orderOut(nil)
        window.close()
    }
}

private final class DashedBorderView: NSView {
    override func draw(_ dirtyRect: NSRect) {
        let path = NSBezierPath(rect: bounds.insetBy(dx: 1.5, dy: 1.5))
        path.lineWidth = 2
        path.setLineDash([6, 4], count: 2, phase: 0)
        Theme.coral.setStroke()
        path.stroke()
    }
}

extension String {
    /// Rendered width in `font`.
    func width(_ font: NSFont) -> CGFloat {
        ceil((self as NSString).size(withAttributes: [.font: font]).width)
    }
}
