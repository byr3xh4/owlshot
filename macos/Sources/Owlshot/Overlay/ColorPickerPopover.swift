import AppKit

/// Colour & width picker opened from the dock's swatch: 12 colours (6 × 2) + "+" custom colour (system colour
/// panel: wheel, sliders and HEX field), then the stroke widths. It lives inside the overlay view (a real NSPopover
/// would sit below the screen-saver-level overlay window). Also reminds that C copies the colour under the cursor.
final class ColorPickerPopover: RoundedBox {
    var onColor: ((NSColor) -> Void)?
    var onCustom: (() -> Void)?
    var onWidth: ((Int) -> Void)?
    var onPill: ((Bool) -> Void)?
    private var colorButtons: [SwatchButton] = []
    private var widthButtons: [SwatchButton] = []
    private(set) var customButton: IconButton?
    private(set) var pillButton: IconButton?

    static let columns = 6

    init(color: NSColor, widthIndex: Int, pill: Bool) {
        super.init(frame: NSRect(x: 0, y: 0, width: 200, height: 100), fill: Theme.surface,
                   stroke: NSColor(hex: 0x2A2C32), radius: 12)
        rebuild(color: color, widthIndex: widthIndex, pill: pill)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    var buttonCount: Int { colorButtons.count + widthButtons.count + (customButton == nil ? 0 : 1) + (pillButton == nil ? 0 : 1) }

    func rebuild(color current: NSColor, widthIndex: Int, pill: Bool) {
        subviews.forEach { $0.removeFromSuperview() }
        colorButtons.removeAll()
        widthButtons.removeAll()
        customButton = nil
        pillButton = nil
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
        // Text background (pill) toggle.
        let pillToggle = IconButton(symbol: "capsule", fallback: "T", side: 30, target: self, action: #selector(pillClicked(_:)))
        pillToggle.isActive = pill
        pillToggle.toolTip = L(.toolTextPill)
        pillToggle.setAccessibilityLabel(L(.toolTextPill))
        pillToggle.setFrameOrigin(NSPoint(x: x + 12, y: y))
        addSubview(pillToggle)
        pillButton = pillToggle
        width = max(width, pillToggle.frame.maxX + pad)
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

    @objc private func pillClicked(_ sender: NSButton) {
        guard let pillButton else { return }
        pillButton.isActive.toggle()
        onPill?(pillButton.isActive)
    }

    @objc private func widthClicked(_ sender: NSButton) {
        for button in widthButtons { button.isActive = button.tag == sender.tag }
        onWidth?(sender.tag)
    }
}
