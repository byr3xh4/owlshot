import AppKit
import Carbon.HIToolbox

/// Borderless always-on-top snapshot (`NSWindow.Level.floating`).
/// Drag to move, scroll to resize, ⌥-scroll for opacity, right-click menu (Copy, Save PNG, Opacity, Original Size, Close),
/// double-click / Esc to close, ⌘C copy, ⌘S save, ⌘0 original size.
final class PinWindow: NSWindow {
    private static var pins: [PinWindow] = []

    let image: CGImage
    private let originalSize: NSSize
    private let saveFolder: String

    /// Creates a pin over `frame` (AppKit global coordinates) and shows it (hidden in `--selftest`).
    @discardableResult
    static func create(image: CGImage, frame: CGRect, saveFolder: String) -> PinWindow {
        let pin = PinWindow(image: image, frame: frame, saveFolder: saveFolder)
        pins.append(pin)
        if !AppEnv.headless { pin.makeKeyAndOrderFront(nil) }
        return pin
    }

    static func closeAll() {
        for pin in pins { pin.close() }
        pins.removeAll()
    }

    static var count: Int { pins.count }

    private init(image: CGImage, frame: CGRect, saveFolder: String) {
        self.image = image
        self.originalSize = frame.size
        self.saveFolder = saveFolder
        super.init(contentRect: frame, styleMask: [.borderless], backing: .buffered, defer: false)
        isReleasedWhenClosed = false
        level = .floating
        hasShadow = true
        isOpaque = false
        backgroundColor = .clear
        isMovableByWindowBackground = true
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
        contentAspectRatio = frame.size
        contentView = PinView(frame: NSRect(origin: .zero, size: frame.size), image: image, owner: self)
    }

    override var canBecomeKey: Bool { true }

    override func close() {
        super.close()
        PinWindow.pins.removeAll { $0 === self }
    }

    // MARK: Interaction

    func resize(by factor: CGFloat) {
        let current = frame.size
        let minSide: CGFloat = 40
        var width = current.width * factor
        width = min(max(width, max(minSide, originalSize.width * 0.1)), originalSize.width * 4)
        let height = width * originalSize.height / max(originalSize.width, 1)
        let center = NSPoint(x: frame.midX, y: frame.midY)
        setFrame(NSRect(x: center.x - width / 2, y: center.y - height / 2, width: width, height: height), display: true)
    }

    func restoreOriginalSize() {
        let top = NSPoint(x: frame.minX, y: frame.maxY)
        setFrame(NSRect(x: top.x, y: top.y - originalSize.height, width: originalSize.width, height: originalSize.height), display: true)
    }

    @objc func copyImage(_ sender: Any?) {
        if Output.copy(image: image, pointSize: originalSize) {
            Toast.shared.show(L(.toastCopiedTitle), L(.toastCopiedText))
        } else {
            Toast.shared.show(L(.toastClipboardFailed), accent: Theme.stop)
        }
    }

    @objc func saveImage(_ sender: Any?) {
        if let url = Output.savePNG(image, folder: saveFolder) {
            Toast.shared.show(L(.toastSavedTitle), url.lastPathComponent)
        } else {
            Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop)
        }
    }

    @objc func setOpacity(_ sender: NSMenuItem) {
        alphaValue = CGFloat(sender.tag) / 100
    }

    @objc func originalSizeAction(_ sender: Any?) {
        restoreOriginalSize()
    }

    @objc func closePin(_ sender: Any?) {
        close()
    }

    func contextMenu() -> NSMenu {
        let menu = NSMenu()
        menu.autoenablesItems = false
        let copy = NSMenuItem(title: L(.pinCopy), action: #selector(copyImage(_:)), keyEquivalent: "c")
        let save = NSMenuItem(title: L(.pinSave), action: #selector(saveImage(_:)), keyEquivalent: "s")
        let opacity = NSMenuItem(title: L(.pinOpacity), action: nil, keyEquivalent: "")
        let levels = NSMenu()
        for percent in [100, 80, 60, 40] {
            let entry = NSMenuItem(title: "\(percent)%", action: #selector(setOpacity(_:)), keyEquivalent: "")
            entry.tag = percent
            entry.target = self
            entry.state = Int((alphaValue * 100).rounded()) == percent ? .on : .off
            levels.addItem(entry)
        }
        opacity.submenu = levels
        let original = NSMenuItem(title: L(.pinOriginalSize), action: #selector(originalSizeAction(_:)), keyEquivalent: "0")
        let close = NSMenuItem(title: L(.pinClose), action: #selector(closePin(_:)), keyEquivalent: "")
        for item in [copy, save, original, close] { item.target = self }
        menu.addItem(copy)
        menu.addItem(save)
        menu.addItem(opacity)
        menu.addItem(original)
        menu.addItem(.separator())
        menu.addItem(close)
        return menu
    }

    override func keyDown(with event: NSEvent) {
        let command = event.modifierFlags.contains(.command)
        let key = event.charactersIgnoringModifiers?.lowercased() ?? ""
        if Int(event.keyCode) == kVK_Escape { close() }
        else if command && key == "c" { copyImage(nil) }
        else if command && key == "s" { saveImage(nil) }
        else if command && key == "0" { restoreOriginalSize() }
        else { super.keyDown(with: event) }
    }
}

/// Draws the pinned image with a thin coral border while hovered.
private final class PinView: NSView {
    private let picture: NSImage
    private weak var owner: PinWindow?
    private var hovering = false

    init(frame: NSRect, image: CGImage, owner: PinWindow) {
        picture = NSImage(cgImage: image, size: frame.size)
        self.owner = owner
        super.init(frame: frame)
        autoresizingMask = [.width, .height]
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    override var mouseDownCanMoveWindow: Bool { true }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    override func mouseEntered(with event: NSEvent) { hovering = true; needsDisplay = true }
    override func mouseExited(with event: NSEvent) { hovering = false; needsDisplay = true }

    override func mouseDown(with event: NSEvent) {
        if event.clickCount == 2 {
            owner?.close()
            return
        }
        super.mouseDown(with: event)
    }

    override func rightMouseDown(with event: NSEvent) {
        guard let owner else { return }
        NSMenu.popUpContextMenu(owner.contextMenu(), with: event, for: self)
    }

    override func scrollWheel(with event: NSEvent) {
        guard let owner else { return }
        let delta = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY * 0.01 : event.scrollingDeltaY * 0.1
        if event.modifierFlags.contains(.option) {
            owner.alphaValue = min(1, max(0.2, owner.alphaValue + delta))
        } else {
            owner.resize(by: max(0.5, min(1.5, 1 + delta)))
        }
    }

    override func draw(_ dirtyRect: NSRect) {
        picture.draw(in: bounds, from: .zero, operation: .copy, fraction: 1, respectFlipped: true,
                     hints: [.interpolation: NSNumber(value: NSImageInterpolation.high.rawValue)])
        let border = NSBezierPath(rect: bounds.insetBy(dx: 0.5, dy: 0.5))
        border.lineWidth = 1
        (hovering ? Theme.coral : Theme.border).setStroke()
        border.stroke()
    }
}
