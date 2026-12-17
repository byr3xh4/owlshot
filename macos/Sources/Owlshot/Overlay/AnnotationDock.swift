import AppKit

@MainActor
protocol AnnotationDockDelegate: AnyObject {
    func dock(_ dock: AnnotationDock, selected tool: AnnotationTool)
    func dock(_ dock: AnnotationDock, command: AnnotationDock.Command, sender: NSView)
}

/// Floating tool dock under the selection.
/// Annotate: Select/Move, Arrow, Pen, Rectangle, Text, Highlighter | Color, Undo | Pin, Save PNG | Cancel, Copy (mint).
/// Record: Cancel, Record (coral).
final class AnnotationDock: RoundedBox {
    enum Kind { case annotate, record }
    enum Command: Int { case colors = 100, undo, redo, pin, save, cancel, copy, record }

    let kind: Kind
    private var canRedo = false
    private(set) var redoButton: IconButton?
    weak var delegate: AnnotationDockDelegate?
    private(set) var toolButtons: [AnnotationTool: IconButton] = [:]
    private(set) var colorButton: SwatchButton?

    static let height: CGFloat = 44
    private static let pad: CGFloat = 6
    private static let gap: CGFloat = 2

    init(kind: Kind, delegate: AnnotationDockDelegate?) {
        self.kind = kind
        self.delegate = delegate
        super.init(frame: NSRect(x: 0, y: 0, width: 100, height: AnnotationDock.height), fill: Theme.surface,
                   stroke: NSColor(hex: 0x2A2C32), radius: 12)
        shadow = NSShadow()
        wantsLayer = true
        layer?.shadowOpacity = 0.35
        layer?.shadowRadius = 12
        layer?.shadowOffset = CGSize(width: 0, height: -4)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    /// (Re)creates the buttons for the current language, tool and colour; resizes the dock to fit.
    func rebuild(activeTool: AnnotationTool, color: NSColor) {
        subviews.forEach { $0.removeFromSuperview() }
        toolButtons.removeAll()
        colorButton = nil
        redoButton = nil
        var items: [NSView?] = []   // nil = separator
        switch kind {
        case .annotate:
            for tool in AnnotationTool.dockTools {
                let button = IconButton(symbol: tool.symbol, fallback: tool.fallback, target: self, action: #selector(toolClicked(_:)))
                button.tag = tool.rawValue
                button.toolTip = L(tool.label)
                button.isActive = tool == activeTool
                button.setAccessibilityLabel(L(tool.label))
                toolButtons[tool] = button
                items.append(button)
            }
            items.append(nil)
            let swatch = SwatchButton(color: color, dot: 16, side: 32, target: self, action: #selector(commandClicked(_:)))
            swatch.tag = Command.colors.rawValue
            swatch.toolTip = L(.toolColor)
            colorButton = swatch
            items.append(swatch)
            items.append(icon("arrow.uturn.backward", "↶", .undo, .toolUndo))
            let redo = icon("arrow.uturn.forward", "↷", .redo, .toolRedo)
            redo.alphaValue = canRedo ? 1 : 0.4
            redoButton = redo
            items.append(redo)
            items.append(nil)
            items.append(icon("pin", "P", .pin, .ovPin))
            items.append(icon("square.and.arrow.down", "S", .save, .ovSave))
            items.append(nil)
            items.append(icon("xmark", "✕", .cancel, .ovCancel))
            let copy = PillButton(title: L(.ovCopy), fill: Theme.mint, titleColor: NSColor(hex: 0x0B1A12),
                                  target: self, action: #selector(commandClicked(_:)))
            copy.tag = Command.copy.rawValue
            items.append(copy)
        case .record:
            let cancel = PillButton(title: L(.ovCancel), fill: Theme.surfaceHi, titleColor: Theme.text,
                                    target: self, action: #selector(commandClicked(_:)))
            cancel.tag = Command.cancel.rawValue
            let record = PillButton(title: L(.ovRecord), fill: Theme.coral, titleColor: .white,
                                    target: self, action: #selector(commandClicked(_:)))
            record.tag = Command.record.rawValue
            items.append(cancel)
            items.append(record)
        }

        var x = AnnotationDock.pad
        for item in items {
            if let view = item {
                view.setFrameOrigin(NSPoint(x: x, y: (AnnotationDock.height - view.frame.height) / 2))
                addSubview(view)
                x += view.frame.width + AnnotationDock.gap
            } else {
                x += 4
                let line = RoundedBox(frame: NSRect(x: x, y: 12, width: 1, height: AnnotationDock.height - 24),
                                      fill: Theme.border, stroke: nil, radius: 0)
                addSubview(line)
                x += 1 + 4 + AnnotationDock.gap
            }
        }
        setFrameSize(NSSize(width: x - AnnotationDock.gap + AnnotationDock.pad, height: AnnotationDock.height))
        needsDisplay = true
    }

    func setActive(_ tool: AnnotationTool) {
        for (key, button) in toolButtons { button.isActive = key == tool }
    }

    /// Redo dims while there is nothing to bring back.
    func setCanRedo(_ can: Bool) {
        canRedo = can
        redoButton?.alphaValue = can ? 1 : 0.4
    }

    func setColor(_ color: NSColor) {
        colorButton?.color = color
    }

    private func icon(_ symbol: String, _ fallback: String, _ command: Command, _ tip: S) -> IconButton {
        let button = IconButton(symbol: symbol, fallback: fallback, target: self, action: #selector(commandClicked(_:)))
        button.tag = command.rawValue
        button.toolTip = L(tip)
        button.setAccessibilityLabel(L(tip))
        return button
    }

    @objc private func toolClicked(_ sender: NSButton) {
        guard let tool = AnnotationTool(rawValue: sender.tag) else { return }
        setActive(tool)
        delegate?.dock(self, selected: tool)
    }

    @objc private func commandClicked(_ sender: NSButton) {
        guard let command = Command(rawValue: sender.tag) else { return }
        delegate?.dock(self, command: command, sender: sender)
    }
}
