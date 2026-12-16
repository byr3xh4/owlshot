import AppKit

/// Colour & width picker opened from the dock's swatch. It lives inside the overlay view (a real NSPopover
/// would sit below the screen-saver-level overlay window). Also reminds that C copies the colour under the cursor.
final class ColorPickerPopover: RoundedBox {
    var onColor: ((Int) -> Void)?
    var onWidth: ((Int) -> Void)?
    private var colorButtons: [SwatchButton] = []
    private var widthButtons: [SwatchButton] = []

    init(colorIndex: Int, widthIndex: Int) {
        super.init(frame: NSRect(x: 0, y: 0, width: 200, height: 100), fill: Theme.surface,
                   stroke: NSColor(hex: 0x2A2C32), radius: 12)
        rebuild(colorIndex: colorIndex, widthIndex: widthIndex)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    func rebuild(colorIndex: Int, widthIndex: Int) {
        subviews.forEach { $0.removeFromSuperview() }
        colorButtons.removeAll()
        widthButtons.removeAll()
        let pad: CGFloat = 12
        var y: CGFloat = 10

        let colorTitle = UIFactory.label(L(.toolColorTitle), font: Theme.font(11, .semibold), color: Theme.textDim)
        colorTitle.setFrameOrigin(NSPoint(x: pad, y: y))
        addSubview(colorTitle)
        y += colorTitle.frame.height + 4
        var x = pad
        for (index, color) in Theme.annotationColors.enumerated() {
            let button = SwatchButton(color: color, dot: 18, side: 30, target: self, action: #selector(colorClicked(_:)))
            button.tag = index
            button.isActive = index == colorIndex
            button.toolTip = color.hexString
            button.setFrameOrigin(NSPoint(x: x, y: y))
            addSubview(button)
            colorButtons.append(button)
            x += 32
        }
        var width = x - 2 + pad
        y += 30 + 8

        let widthTitle = UIFactory.label(L(.toolWidthTitle), font: Theme.font(11, .semibold), color: Theme.textDim)
        widthTitle.setFrameOrigin(NSPoint(x: pad, y: y))
        addSubview(widthTitle)
        y += widthTitle.frame.height + 4
        x = pad
        let color = Theme.annotationColors[min(max(colorIndex, 0), Theme.annotationColors.count - 1)]
        for (index, stroke) in Theme.strokeWidths.enumerated() {
            let button = SwatchButton(color: color, dot: min(22, stroke + 4), side: 30, target: self, action: #selector(widthClicked(_:)))
            button.tag = index
            button.isActive = index == widthIndex
            button.toolTip = "\(Int(stroke)) pt"
            button.setFrameOrigin(NSPoint(x: x, y: y))
            addSubview(button)
            widthButtons.append(button)
            x += 32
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

    @objc private func colorClicked(_ sender: NSButton) {
        for button in colorButtons { button.isActive = button.tag == sender.tag }
        let color = Theme.annotationColors[sender.tag]
        for button in widthButtons { button.color = color }
        onColor?(sender.tag)
    }

    @objc private func widthClicked(_ sender: NSButton) {
        for button in widthButtons { button.isActive = button.tag == sender.tag }
        onWidth?(sender.tag)
    }
}
