import AppKit

/// Colour & width picker opened from the dock's swatch: 12 colours (6 × 2) + "+" custom colour (system colour
/// panel: wheel, sliders and HEX field), then the stroke widths. It lives inside the overlay view (a real NSPopover
/// would sit below the screen-saver-level overlay window). Also reminds that C copies the colour under the cursor.
final class ColorPickerPopover: RoundedBox {
    var onColor: ((NSColor) -> Void)?
    var onCustom: (() -> Void)?
    var onWidth: ((Int) -> Void)?
    private var colorButtons: [SwatchButton] = []
    private var widthButtons: [SwatchButton] = []
    private(set) var customButton: IconButton?

    static let columns = 6

    init(color: NSColor, widthIndex: Int) {
        super.init(frame: NSRect(x: 0, y: 0, width: 200, height: 100), fill: Theme.surface,
                   stroke: NSColor(hex: 0x2A2C32), radius: 12)
        rebuild(color: color, widthIndex: widthIndex)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    var buttonCount: Int { colorButtons.count + widthButtons.count + (customButton == nil ? 0 : 1) }

    func rebuild(color current: NSColor, widthIndex: Int) {
        subviews.forEach { $0.removeFromSuperview() }
        colorButtons.removeAll()
        widthButtons.removeAll()
        customButton = nil
        let pad: CGFloat = 12
        let step: CGFloat = 32
        var y: CGFloat = 10
        let currentHex = current.hexString

        let colorTitle = UIFactory.label(L(.toolColorTitle), font: Theme.font(11, .semibold), color: Theme.textDim)
        colorTitle.setFrameOrigin(NSPoint(x: pad, y: y))
        addSubview(colorTitle)
        y += colorTitle.frame.height + 4
        var isPreset = false
        for (index, color) in Theme.annotationColors.enumerated() {
            let button = SwatchButton(color: color, dot: 18, side: 30, target: self, action: #selector(colorClicked(_:)))
            button.tag = index
            button.isActive = color.hexString == currentHex
            isPreset = isPreset || button.isActive
            button.toolTip = color.hexString
            let col = CGFloat(index % ColorPickerPopover.columns), row = CGFloat(index / ColorPickerPopover.columns)
            button.setFrameOrigin(NSPoint(x: pad + col * step, y: y + row * step))
            addSubview(button)
            colorButtons.append(button)
        }
        let rows = CGFloat((Theme.annotationColors.count + ColorPickerPopover.columns - 1) / ColorPickerPopover.columns)
        let plus = IconButton(symbol: "plus", fallback: "+", side: 30, target: self, action: #selector(customClicked(_:)))
        plus.isActive = !isPreset
        plus.toolTip = L(.toolCustomColor) + (isPreset ? "" : "  " + currentHex)
        plus.setAccessibilityLabel(L(.toolCustomColor))
        plus.setFrameOrigin(NSPoint(x: pad + CGFloat(ColorPickerPopover.columns) * step + 6, y: y + (rows * step - 2 - 30) / 2))
        addSubview(plus)
        customButton = plus
        var width = plus.frame.maxX + pad
        y += rows * step + 6

        let widthTitle = UIFactory.label(L(.toolWidthTitle), font: Theme.font(11, .semibold), color: Theme.textDim)
        widthTitle.setFrameOrigin(NSPoint(x: pad, y: y))
        addSubview(widthTitle)
        y += widthTitle.frame.height + 4
        var x = pad
        for (index, stroke) in Theme.strokeWidths.enumerated() {
            let button = SwatchButton(color: current, dot: min(22, stroke + 4), side: 30, target: self, action: #selector(widthClicked(_:)))
            button.tag = index
            button.isActive = index == widthIndex
            button.toolTip = "\(Int(stroke)) pt"
            button.setFrameOrigin(NSPoint(x: x, y: y))
            addSubview(button)
            widthButtons.append(button)
            x += step
        }
        y += 30 + 8

        let hint = UIFactory.label(L(.eyedropperHint), font: Theme.font(11), color: Theme.textMuted)
        hint.setFrameOrigin(NSPoint(x: pad, y: y))
        addSubview(hint)
        y += hint.frame.height + 10
        width = max(width, pad + colorTitle.frame.width + pad, pad + widthTitle.frame.width + pad, pad + hint.frame.width + pad)
        setFrameSize(NSSize(width: ceil(width), height: ceil(y)))
        needsDisplay = true
    }

    /// Marks `color` as current (palette swatch or the custom "+").
    func select(_ color: NSColor) {
        let hex = color.hexString
        var isPreset = false
        for button in colorButtons {
            button.isActive = button.color.hexString == hex
            isPreset = isPreset || button.isActive
        }
        customButton?.isActive = !isPreset
        customButton?.toolTip = L(.toolCustomColor) + (isPreset ? "" : "  " + hex)
        for button in widthButtons { button.color = color }
    }

    @objc private func colorClicked(_ sender: NSButton) {
        let color = Theme.annotationColors[sender.tag]
        select(color)
        onColor?(color)
    }

    @objc private func customClicked(_ sender: NSButton) {
        onCustom?()
    }

    @objc private func widthClicked(_ sender: NSButton) {
        for button in widthButtons { button.isActive = button.tag == sender.tag }
        onWidth?(sender.tag)
    }
}

/// Emoji / stamp picker opened from the dock's stamp tool: 10 popular emoji + "…" (macOS Character Viewer).
final class EmojiPopover: RoundedBox {
    var onEmoji: ((String) -> Void)?
    var onMore: (() -> Void)?
    private var emojiButtons: [EmojiButton] = []
    private(set) var moreButton: IconButton?

    init(selected: String) {
        super.init(frame: NSRect(x: 0, y: 0, width: 200, height: 50), fill: Theme.surface,
                   stroke: NSColor(hex: 0x2A2C32), radius: 12)
        rebuild(selected: selected)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    var buttonCount: Int { emojiButtons.count + (moreButton == nil ? 0 : 1) }

    func rebuild(selected: String) {
        subviews.forEach { $0.removeFromSuperview() }
        emojiButtons.removeAll()
        let pad: CGFloat = 8
        let side: CGFloat = 34
        var x = pad
        for (index, emoji) in Theme.stampEmojis.enumerated() {
            let button = EmojiButton(emoji: emoji, side: side, target: self, action: #selector(emojiClicked(_:)))
            button.tag = index
            button.isActive = emoji == selected
            button.setAccessibilityLabel(emoji)
            button.setFrameOrigin(NSPoint(x: x, y: pad))
            addSubview(button)
            emojiButtons.append(button)
            x += side
        }
        x += 6
        let line = RoundedBox(frame: NSRect(x: x, y: 12, width: 1, height: side + 2 * pad - 24), fill: Theme.border, stroke: nil, radius: 0)
        addSubview(line)
        x += 7
        let more = IconButton(symbol: "ellipsis", fallback: "…", side: side, target: self, action: #selector(moreClicked(_:)))
        more.toolTip = L(.toolMoreEmoji) + "  ⌃⌘Space"
        more.setAccessibilityLabel(L(.toolMoreEmoji))
        more.setFrameOrigin(NSPoint(x: x, y: pad))
        addSubview(more)
        moreButton = more
        x += side + pad
        setFrameSize(NSSize(width: x, height: side + 2 * pad))
        needsDisplay = true
    }

    @objc private func emojiClicked(_ sender: NSButton) {
        for button in emojiButtons { button.isActive = button.tag == sender.tag }
        onEmoji?(Theme.stampEmojis[sender.tag])
    }

    @objc private func moreClicked(_ sender: NSButton) {
        onMore?()
    }
}

/// One emoji in the stamp picker.
private final class EmojiButton: NSButton {
    var isActive = false { didSet { needsDisplay = true } }
    private let emoji: String
    private let side: CGFloat
    private var hovering = false

    init(emoji: String, side: CGFloat, target: AnyObject?, action: Selector?) {
        self.emoji = emoji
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
            let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 1, dy: 1), xRadius: 8, yRadius: 8)
            (isActive ? Theme.coral.withAlphaComponent(0.22) : Theme.surfaceHi).setFill()
            path.fill()
        }
        let attrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 19)]
        let size = (emoji as NSString).size(withAttributes: attrs)
        (emoji as NSString).draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2),
                                 withAttributes: attrs)
    }
}
