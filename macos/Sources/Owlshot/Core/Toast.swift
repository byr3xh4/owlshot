import AppKit

/// Small click-through notice in the bottom-right corner of the screen under the pointer:
/// "[swatch] Title / text". Closes itself after a few seconds and never appears in captures.
@MainActor
final class Toast: NSObject {
    static let shared = Toast()

    private var panel: NSPanel?
    private var timer: Timer?
    /// Last message, kept in `--selftest` where nothing is shown.
    private(set) var lastMessage: (title: String, text: String)?

    func show(_ title: String, _ text: String = "", accent: NSColor = Theme.mint) {
        lastMessage = (title, text)
        guard !AppEnv.headless else { return }
        close()
        let content = Toast.makeContent(title: title, text: text, accent: accent)
        let screen = NSScreen.underMouse ?? NSScreen.main
        let visible = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1280, height: 800)
        let frame = NSRect(x: visible.maxX - content.frame.width - 16, y: visible.minY + 16,
                           width: content.frame.width, height: content.frame.height)
        let panel = NSPanel(contentRect: frame, styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        panel.isReleasedWhenClosed = false
        panel.level = .statusBar
        panel.backgroundColor = .clear
        panel.isOpaque = false
        panel.hasShadow = true
        panel.ignoresMouseEvents = true
        panel.sharingType = .none
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .transient]
        panel.contentView = content
        panel.orderFrontRegardless()
        self.panel = panel
        timer = Timer.scheduledTimer(timeInterval: text.isEmpty ? 1.8 : 3.2, target: self,
                                     selector: #selector(expire), userInfo: nil, repeats: false)
    }

    func close() {
        timer?.invalidate()
        timer = nil
        panel?.orderOut(nil)
        panel = nil
    }

    @objc private func expire() {
        close()
    }

    /// The toast body, sized to its text (also laid out by the selftest).
    static func makeContent(title: String, text: String, accent: NSColor) -> RoundedBox {
        let pad: CGFloat = 14
        let swatch = RoundedBox(frame: NSRect(x: pad, y: 0, width: 10, height: 10), fill: accent, stroke: nil, radius: 5)
        let titleLabel = UIFactory.label(title, font: Theme.font(13, .semibold))
        let textLabel = UIFactory.label(text, font: Theme.font(12), color: Theme.textDim)
        textLabel.isHidden = text.isEmpty
        let x = pad + 10 + 10
        let width = x + max(titleLabel.frame.width, text.isEmpty ? 0 : textLabel.frame.width) + pad
        let height: CGFloat = text.isEmpty ? 42 : 60
        let box = RoundedBox(frame: NSRect(x: 0, y: 0, width: ceil(width), height: height), fill: Theme.surface, radius: 12)
        if text.isEmpty {
            titleLabel.setFrameOrigin(NSPoint(x: x, y: (height - titleLabel.frame.height) / 2))
        } else {
            titleLabel.setFrameOrigin(NSPoint(x: x, y: 11))
            textLabel.setFrameOrigin(NSPoint(x: x, y: 11 + titleLabel.frame.height + 2))
        }
        swatch.setFrameOrigin(NSPoint(x: pad, y: titleLabel.frame.midY - 5))
        box.addSubview(swatch)
        box.addSubview(titleLabel)
        box.addSubview(textLabel)
        return box
    }
}
