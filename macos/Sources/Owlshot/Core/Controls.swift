import AppKit

/// Container with top-down coordinates: every window lays out its content by hand from the top left.
class FlippedView: NSView {
    override var isFlipped: Bool { true }
}

/// Rounded, filled container (cards, docks, pills, popovers).
class RoundedBox: FlippedView {
    var fill: NSColor { didSet { needsDisplay = true } }
    var stroke: NSColor? { didSet { needsDisplay = true } }
    var radius: CGFloat { didSet { needsDisplay = true } }

    init(frame: NSRect, fill: NSColor, stroke: NSColor? = Theme.border, radius: CGFloat = 10) {
        self.fill = fill
        self.stroke = stroke
        self.radius = radius
        super.init(frame: frame)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    override func draw(_ dirtyRect: NSRect) {
        let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: radius, yRadius: radius)
        fill.setFill()
        path.fill()
        if let stroke {
            stroke.setStroke()
            path.lineWidth = 1
            path.stroke()
        }
    }
}

enum UIFactory {
    /// Single-line, non-wrapping label sized to its text.
    @MainActor
    static func label(_ text: String, font: NSFont, color: NSColor = Theme.text) -> NSTextField {
        let label = NSTextField(labelWithString: text)
        label.font = font
        label.textColor = color
        label.lineBreakMode = .byClipping
        label.maximumNumberOfLines = 1
        label.sizeToFit()
        return label
    }

    /// SF Symbol tinted with `color`, or nil when the symbol is missing on this macOS.
    static func symbol(_ name: String, size: CGFloat, color: NSColor, weight: NSFont.Weight = .medium) -> NSImage? {
        if name == smileyName { return smiley(size: size, color: color) }
        guard let base = NSImage(systemSymbolName: name, accessibilityDescription: nil) else { return nil }
        let config = NSImage.SymbolConfiguration(pointSize: size, weight: weight)
            .applying(NSImage.SymbolConfiguration(paletteColors: [color]))
        return base.withSymbolConfiguration(config)
    }

    /// Custom outline smiley for the Emoji tool: `face.smiling` in palette mode fills its face layer and reads as a
    /// plain white disc in the dock, so it is drawn by hand in the same monochrome line style as the other tools.
    static let smileyName = "owlshot.smiley"

    static func smiley(size: CGFloat, color: NSColor) -> NSImage {
        let side = (size * 1.2).rounded()
        let rgb = color.usingColorSpace(.sRGB) ?? NSColor.white
        let (r, g, b, a) = (rgb.redComponent, rgb.greenComponent, rgb.blueComponent, rgb.alphaComponent)   // plain values: Sendable
        return NSImage(size: NSSize(width: side, height: side), flipped: false) { rect in
            let w = rect.width
            let line = max(1.4, w * 0.09)
            let ink = NSColor(srgbRed: r, green: g, blue: b, alpha: a)
            ink.setStroke()
            ink.setFill()
            let face = NSBezierPath(ovalIn: rect.insetBy(dx: line / 2 + 0.5, dy: line / 2 + 0.5))
            face.lineWidth = line
            face.stroke()
            let eye = w * 0.12
            for x in [w * 0.36, w * 0.64] {
                NSBezierPath(ovalIn: NSRect(x: x - eye / 2, y: w * 0.60 - eye / 2, width: eye, height: eye)).fill()
            }
            let smile = NSBezierPath()
            smile.appendArc(withCenter: NSPoint(x: w / 2, y: w * 0.52), radius: w * 0.24, startAngle: 205, endAngle: 335)
            smile.lineWidth = line
            smile.lineCapStyle = .round
            smile.stroke()
            return true
        }
    }
}

/// Rounded text button drawn in the theme colours (Copy, Save, Record, Choose…).
final class PillButton: NSButton {
    var fillColor: NSColor { didSet { needsDisplay = true } }
    var titleColor: NSColor { didSet { needsDisplay = true } }
    var minWidth: CGFloat = 0
    private var hovering = false

    init(title: String, fill: NSColor, titleColor: NSColor, target: AnyObject?, action: Selector?) {
        self.fillColor = fill
        self.titleColor = titleColor
        super.init(frame: .zero)
        self.title = title
        self.target = target
        self.action = action
        isBordered = false
        focusRingType = .none
        setButtonType(.momentaryPushIn)
        sizeToIntrinsic()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    static let titleFont = Theme.font(13, .semibold)
    static let height: CGFloat = 30

    override var intrinsicContentSize: NSSize {
        let width = ceil((title as NSString).size(withAttributes: [.font: PillButton.titleFont]).width) + 28
        return NSSize(width: max(width, minWidth), height: PillButton.height)
    }

    func sizeToIntrinsic() {
        setFrameSize(intrinsicContentSize)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    override func mouseEntered(with event: NSEvent) { hovering = true; needsDisplay = true }
    override func mouseExited(with event: NSEvent) { hovering = false; needsDisplay = true }

    override func draw(_ dirtyRect: NSRect) {
        let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: bounds.height / 2, yRadius: bounds.height / 2)
        var color = fillColor
        if isHighlighted { color = color.blended(withFraction: 0.2, of: .black) ?? color }
        else if hovering { color = color.blended(withFraction: 0.12, of: .white) ?? color }
        color.setFill()
        path.fill()
        let attrs: [NSAttributedString.Key: Any] = [.font: PillButton.titleFont, .foregroundColor: titleColor]
        let size = (title as NSString).size(withAttributes: attrs)
        (title as NSString).draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2),
                                 withAttributes: attrs)
    }
}

/// Square icon button (dock tools, pill controls) with hover and active states.
final class IconButton: NSButton {
    var isActive = false { didSet { needsDisplay = true } }
    var tint: NSColor { didSet { updateImage() } }
    var symbolName: String { didSet { updateImage() } }
    private let fallback: String
    private let side: CGFloat
    private var glyph: NSImage?
    private var hovering = false

    init(symbol: String, fallback: String, tint: NSColor = Theme.icon, side: CGFloat = 32, target: AnyObject?, action: Selector?) {
        self.symbolName = symbol
        self.fallback = fallback
        self.tint = tint
        self.side = side
        super.init(frame: NSRect(x: 0, y: 0, width: side, height: side))
        self.target = target
        self.action = action
        title = ""
        isBordered = false
        focusRingType = .none
        setButtonType(.momentaryPushIn)
        updateImage()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    override var intrinsicContentSize: NSSize { NSSize(width: side, height: side) }

    private func updateImage() {
        glyph = UIFactory.symbol(symbolName, size: side * 0.45, color: tint)
        needsDisplay = true
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    override func mouseEntered(with event: NSEvent) { hovering = true; needsDisplay = true }
    override func mouseExited(with event: NSEvent) { hovering = false; needsDisplay = true }

    override func draw(_ dirtyRect: NSRect) {
        if isActive || hovering || isHighlighted {
            let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 1, dy: 1), xRadius: 7, yRadius: 7)
            (isActive ? Theme.coral.withAlphaComponent(0.22) : Theme.surfaceHi).setFill()
            path.fill()
        }
        if let glyph {
            let size = glyph.size
            glyph.draw(in: NSRect(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2,
                                  width: size.width, height: size.height),
                       from: .zero, operation: .sourceOver, fraction: isEnabled ? 1 : 0.4, respectFlipped: true, hints: nil)
        } else {
            let attrs: [NSAttributedString.Key: Any] = [.font: Theme.font(13, .bold), .foregroundColor: tint]
            let size = (fallback as NSString).size(withAttributes: attrs)
            (fallback as NSString).draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2),
                                        withAttributes: attrs)
        }
    }
}

/// Round colour swatch button (dock colour picker, colour popover).
final class SwatchButton: NSButton {
    var color: NSColor { didSet { needsDisplay = true } }
    var isActive = false { didSet { needsDisplay = true } }
    /// Dot diameter inside the button; the width picker uses it to show stroke sizes.
    var dot: CGFloat { didSet { needsDisplay = true } }
    private let side: CGFloat

    init(color: NSColor, dot: CGFloat = 16, side: CGFloat = 28, target: AnyObject?, action: Selector?) {
        self.color = color
        self.dot = dot
        self.side = side
        super.init(frame: NSRect(x: 0, y: 0, width: side, height: side))
        self.target = target
        self.action = action
        title = ""
        isBordered = false
        focusRingType = .none
        setButtonType(.momentaryPushIn)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    override var intrinsicContentSize: NSSize { NSSize(width: side, height: side) }

    override func draw(_ dirtyRect: NSRect) {
        if isActive {
            let ring = NSBezierPath(roundedRect: bounds.insetBy(dx: 1, dy: 1), xRadius: 7, yRadius: 7)
            Theme.surfaceHi.setFill()
            ring.fill()
        }
        let r = NSRect(x: (bounds.width - dot) / 2, y: (bounds.height - dot) / 2, width: dot, height: dot)
        let circle = NSBezierPath(ovalIn: r)
        color.setFill()
        circle.fill()
        NSColor.white.withAlphaComponent(0.35).setStroke()
        circle.lineWidth = 1
        circle.stroke()
    }
}

/// Text-fit and overlap audit used by every `--selftest` that lays out a window.
@MainActor
enum LayoutAudit {
    /// Views with this identifier may truncate (user data such as a folder path).
    static let mayTruncate = NSUserInterfaceItemIdentifier("owl.mayTruncate")

    /// Problems found under `root`: controls narrower than their content, children outside their parent,
    /// and overlapping siblings. Empty = pass.
    static func problems(in root: NSView, context: String) -> [String] {
        var out: [String] = []
        visit(root, context: context, out: &out)
        return out
    }

    private static func visit(_ view: NSView, context: String, out: inout [String]) {
        let kids = view.subviews.filter { !$0.isHidden && $0.frame.width > 0 && $0.frame.height > 0 }
        for kid in kids {
            if !view.bounds.insetBy(dx: -0.5, dy: -0.5).contains(kid.frame) {
                out.append("\(context): \(describe(kid)) \(kid.frame) outside \(describe(view)) \(view.bounds)")
            }
            if let need = requiredWidth(kid), need > kid.frame.width + 0.5 {
                out.append("\(context): \(describe(kid)) truncated (needs \(Int(need.rounded(.up))) pt, has \(Int(kid.frame.width)))")
            }
        }
        for i in kids.indices {
            for j in kids.indices where j > i {
                if kids[i].frame.insetBy(dx: 0.5, dy: 0.5).intersects(kids[j].frame.insetBy(dx: 0.5, dy: 0.5)) {
                    out.append("\(context): \(describe(kids[i])) overlaps \(describe(kids[j]))")
                }
            }
        }
        for kid in kids where kid is FlippedView {
            visit(kid, context: context, out: &out)
        }
    }

    private static func requiredWidth(_ view: NSView) -> CGFloat? {
        guard view.identifier != mayTruncate, let control = view as? NSControl else { return nil }
        if let field = control as? NSTextField, field.isEditable { return nil }
        let width = control.intrinsicContentSize.width
        return width > 0 && width != NSView.noIntrinsicMetric ? width : nil
    }

    private static func describe(_ view: NSView) -> String {
        if let field = view as? NSTextField { return "label \"\(field.stringValue)\"" }
        if let button = view as? NSButton, !button.title.isEmpty { return "button \"\(button.title)\"" }
        if let tip = view.toolTip { return "\(type(of: view)) \"\(tip)\"" }
        return "\(type(of: view))"
    }
}
