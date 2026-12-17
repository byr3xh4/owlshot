import AppKit

/// Emoji picker opened from the dock's emoji tool (Windows `DrawPicker`): search field, category row
/// (Recent + the shared catalog, a small "GIF" import button, "…" Character Viewer) and one vertically scrolling
/// 10-column grid holding every section under its own header (or the search hits). The category row jumps to a
/// section and follows the scroll position. The grid is a single view that draws only the rows in view with the
/// system color emoji font. Built only while open; the catalog is loaded by the overlay before it is created.
final class EmojiPicker: RoundedBox, NSSearchFieldDelegate {
    var onEmoji: ((String) -> Void)?
    var onImport: (() -> Void)?
    var onMore: (() -> Void)?
    var onClose: (() -> Void)?

    private(set) var category = 0     // section in view: 0 Recent, 1… catalog categories
    private(set) var query = ""
    private(set) var items: [String] = []
    private(set) var sections: [EmojiGridView.Section] = []   // empty while searching
    private var selectedEmoji: String
    private var pinnedOrigin: CGFloat?  // a category tab was clicked: keep it highlighted until the user scrolls
    private(set) var searchField: NSSearchField?
    private var categoryButtons: [EmojiButton] = []
    private var grid: EmojiGridView?
    private var emptyLabel: NSTextField?

    static let pad: CGFloat = 8
    static let cell: CGFloat = 32
    static let header: CGFloat = 24
    static let columns = 10
    static let rows = 8
    static let width = pad * 2 + cell * CGFloat(columns)
    static let height = pad + 30 + 6 + cell + 6 + cell * CGFloat(rows) + pad

    init(selectedEmoji: String) {
        self.selectedEmoji = selectedEmoji
        super.init(frame: NSRect(x: 0, y: 0, width: EmojiPicker.width, height: EmojiPicker.height), fill: Theme.surface,
                   stroke: NSColor(hex: 0x2A2C32), radius: 12)
        refreshItems()
        rebuild()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    /// Emoji currently visible in the grid's viewport (selftest).
    var gridCount: Int { grid?.visibleItemCount ?? 0 }

    func setQuery(_ text: String) {
        query = text
        searchField?.stringValue = text
        refreshItems()
        reloadGrid()
    }

    /// Category tab: clears the search and scrolls to that section.
    func jump(to index: Int) {
        if !query.isEmpty || sections.isEmpty {
            query = ""
            searchField?.stringValue = ""
            refreshItems()
            reloadGrid()
        }
        guard let grid, let scroll = grid.enclosingScrollView else { return }
        let maxY = max(0, grid.frame.height - scroll.contentSize.height)
        let y = min(grid.sectionTop(index), maxY)
        scroll.contentView.scroll(to: NSPoint(x: 0, y: y))
        scroll.reflectScrolledClipView(scroll.contentView)
        category = index
        pinnedOrigin = y
        updateCategoryButtons()
    }

    private func refreshItems() {
        sections = []
        category = 0
        pinnedOrigin = nil
        if !query.trimmingCharacters(in: .whitespaces).isEmpty {
            items = EmojiCatalog.search(query)
            return
        }
        items = EmojiCatalog.recent
        sections.append(.init(title: L(.emojiRecent), range: 0..<items.count))
        for cat in EmojiCatalog.categories {
            let first = items.count
            items += cat.items.map { $0.glyph }
            sections.append(.init(title: cat.title, range: first..<items.count))
        }
    }

    func rebuild() {
        subviews.forEach { $0.removeFromSuperview() }
        NotificationCenter.default.removeObserver(self)
        searchField = nil
        grid = nil
        emptyLabel = nil
        categoryButtons = []
        if query.isEmpty { refreshItems() }  // section titles follow the UI language
        let pad = EmojiPicker.pad, cell = EmojiPicker.cell, inner = EmojiPicker.width - 2 * pad
        var y = pad

        let field = NSSearchField(frame: NSRect(x: pad, y: y, width: inner, height: 28))
        field.placeholderString = L(.emojiSearch)
        field.stringValue = query
        field.delegate = self
        field.focusRingType = .none
        field.sendsSearchStringImmediately = true
        addSubview(field)
        searchField = field
        y += 30 + 6

        let cats = EmojiCatalog.categories
        let count = min(cats.count + 1, 10)
        let side = floor((inner - 2 * cell) / CGFloat(count))
        for i in 0..<count {
            let icon = i == 0 ? "🕘" : cats[i - 1].icon
            let button = EmojiButton(emoji: icon, side: side, target: self, action: #selector(categoryClicked(_:)))
            button.tag = i
            button.toolTip = i == 0 ? L(.emojiRecent) : cats[i - 1].title
            button.setAccessibilityLabel(button.toolTip)
            button.setFrameOrigin(NSPoint(x: pad + side * CGFloat(i), y: y + (cell - side) / 2))
            addSubview(button)
            categoryButtons.append(button)
        }
        let gif = GifImportButton(target: self, action: #selector(importClicked(_:)))
        gif.frame = NSRect(x: EmojiPicker.width - pad - 2 * cell, y: y, width: cell, height: cell)
        gif.toolTip = L(.gifImport) + "  •  " + L(.gifHint)
        gif.setAccessibilityLabel(L(.gifImport))
        addSubview(gif)
        let more = IconButton(symbol: "ellipsis", fallback: "…", side: cell, target: self, action: #selector(moreClicked(_:)))
        more.toolTip = L(.toolMoreEmoji) + "  ⌃⌘Space"
        more.setAccessibilityLabel(L(.toolMoreEmoji))
        more.setFrameOrigin(NSPoint(x: EmojiPicker.width - pad - cell, y: y))
        addSubview(more)
        let rule = NSBox(frame: NSRect(x: pad, y: y + cell + 3, width: inner, height: 1))
        rule.boxType = .custom
        rule.borderWidth = 0
        rule.fillColor = NSColor(hex: 0x2A2C32)
        addSubview(rule)
        y += cell + 6

        let scroll = NSScrollView(frame: NSRect(x: pad, y: y, width: inner, height: cell * CGFloat(EmojiPicker.rows)))
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.scrollerStyle = .overlay
        scroll.autohidesScrollers = true
        let doc = EmojiGridView(frame: NSRect(origin: .zero, size: scroll.contentSize))
        doc.onPick = { [weak self] index in
            guard let self, self.items.indices.contains(index) else { return }
            self.onEmoji?(self.items[index])
        }
        scroll.documentView = doc
        scroll.contentView.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(scrolled(_:)), name: NSView.boundsDidChangeNotification,
                                               object: scroll.contentView)
        addSubview(scroll)
        grid = doc
        reloadGrid()
        needsDisplay = true
    }

    private func reloadGrid() {
        guard let grid, let scroll = grid.enclosingScrollView else { return }
        emptyLabel?.removeFromSuperview()
        emptyLabel = nil
        grid.load(items: items, sections: query.isEmpty ? sections : [], selected: selectedEmoji,
                  minHeight: scroll.contentSize.height)
        scroll.contentView.scroll(to: .zero)
        scroll.reflectScrolledClipView(scroll.contentView)
        if items.isEmpty {
            let label = UIFactory.label(L(.emojiNoResults), font: Theme.font(12), color: Theme.textMuted)
            label.setFrameOrigin(NSPoint(x: scroll.frame.midX - label.frame.width / 2, y: scroll.frame.midY - label.frame.height / 2))
            scroll.isHidden = true
            addSubview(label)
            emptyLabel = label
        } else {
            scroll.isHidden = false
        }
        category = 0
        pinnedOrigin = nil
        updateCategoryButtons()
    }

    private func updateCategoryButtons() {
        for (i, button) in categoryButtons.enumerated() { button.isActive = query.isEmpty && i == category }
    }

    @objc private func scrolled(_ note: Notification) {
        guard query.isEmpty, let grid, let clip = grid.enclosingScrollView?.contentView else { return }
        let y = clip.bounds.origin.y
        if let pinned = pinnedOrigin, abs(pinned - y) < 0.5 { return }
        pinnedOrigin = nil
        var current = 0
        for i in sections.indices where grid.sectionTop(i) <= y + 1 { current = i }
        if current != category {
            category = current
            updateCategoryButtons()
        }
    }

    // MARK: Actions

    @objc private func categoryClicked(_ sender: NSButton) {
        jump(to: sender.tag)
    }

    @objc private func importClicked(_ sender: NSButton) {
        onImport?()
    }

    @objc private func moreClicked(_ sender: NSButton) {
        onMore?()
    }

    // MARK: Search field

    func controlTextDidChange(_ obj: Notification) {
        guard let field = searchField else { return }
        let text = field.stringValue
        // An emoji typed or picked in the Character Viewer is a stamp, not a search term.
        if let last = text.last, !last.isASCII, last.unicodeScalars.contains(where: {
            $0.properties.isEmojiPresentation || ($0.properties.isEmoji && $0.value > 0x238C)
        }) {
            field.stringValue = query
            onEmoji?(String(last))
            return
        }
        query = text
        refreshItems()
        reloadGrid()
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
        if commandSelector == #selector(NSResponder.cancelOperation(_:)) {
            if query.isEmpty { onClose?() } else { setQuery("") }
            return true
        }
        if commandSelector == #selector(NSResponder.insertNewline(_:)) {
            if let first = items.first { onEmoji?(first) }
            return true
        }
        return false
    }
}

/// The picker's scrolling grid: one view that lays out every section (header + 10-column rows) and draws only
/// what intersects the dirty rect, so the full catalog costs no per-emoji views.
final class EmojiGridView: FlippedView {
    struct Section {
        let title: String
        let range: Range<Int>
    }

    var onPick: ((Int) -> Void)?
    private var items: [String] = []
    private var sections: [Section] = []
    private var tops: [CGFloat] = []
    private var selected = ""
    private var hover: Int?
    private var pressed: Int?

    private static let cell = EmojiPicker.cell
    private static let columns = EmojiPicker.columns
    private static let header = EmojiPicker.header
    private static let emojiAttrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: EmojiPicker.cell * 0.56)]
    private static let headerAttrs: [NSAttributedString.Key: Any] = [.font: Theme.font(11, .semibold), .foregroundColor: Theme.textDim]

    func load(items: [String], sections: [Section], selected: String, minHeight: CGFloat) {
        self.items = items
        self.sections = sections
        self.selected = selected
        hover = nil
        pressed = nil
        tops = []
        var y: CGFloat = 0
        if sections.isEmpty {
            y = rowsHeight(items.count)
        } else {
            for s in sections {
                tops.append(y)
                y += EmojiGridView.header + rowsHeight(s.range.count)
            }
        }
        setFrameSize(NSSize(width: frame.width, height: max(y, minHeight)))
        needsDisplay = true
    }

    private func rowsHeight(_ count: Int) -> CGFloat {
        CGFloat((count + EmojiGridView.columns - 1) / EmojiGridView.columns) * EmojiGridView.cell
    }

    /// Top of section `i` in grid coordinates (0 while searching).
    func sectionTop(_ i: Int) -> CGFloat { tops.indices.contains(i) ? tops[i] : 0 }

    /// (first item, count, y of the first row) for every block of rows.
    private var blocks: [(Range<Int>, CGFloat)] {
        if sections.isEmpty { return [(items.indices, 0)] }
        return sections.indices.map { (sections[$0].range, tops[$0] + EmojiGridView.header) }
    }

    func cellRect(_ index: Int) -> NSRect? {
        for (range, top) in blocks where range.contains(index) {
            let k = index - range.lowerBound
            return NSRect(x: CGFloat(k % EmojiGridView.columns) * EmojiGridView.cell,
                          y: top + CGFloat(k / EmojiGridView.columns) * EmojiGridView.cell,
                          width: EmojiGridView.cell, height: EmojiGridView.cell)
        }
        return nil
    }

    func index(at p: NSPoint) -> Int? {
        let col = Int(p.x / EmojiGridView.cell)
        guard p.x >= 0, col < EmojiGridView.columns else { return nil }
        for (range, top) in blocks where p.y >= top {
            let row = Int((p.y - top) / EmojiGridView.cell)
            let i = range.lowerBound + row * EmojiGridView.columns + col
            if range.contains(i) { return i }
        }
        return nil
    }

    var visibleItemCount: Int {
        items.indices.reduce(0) { n, i in n + ((cellRect(i)?.intersects(visibleRect) ?? false) ? 1 : 0) }
    }

    override func draw(_ dirtyRect: NSRect) {
        let cell = EmojiGridView.cell
        for (i, s) in sections.enumerated() {
            let hy = tops[i]
            guard hy + EmojiGridView.header > dirtyRect.minY, hy < dirtyRect.maxY else { continue }
            (s.title as NSString).draw(at: NSPoint(x: 6, y: hy + 6), withAttributes: EmojiGridView.headerAttrs)
        }
        for (range, top) in blocks {
            let rows = (range.count + EmojiGridView.columns - 1) / EmojiGridView.columns
            let r0 = max(0, Int((dirtyRect.minY - top) / cell))
            let r1 = min(rows, Int((dirtyRect.maxY - top) / cell) + 1)
            guard r0 < r1 else { continue }
            for row in r0..<r1 {
                for col in 0..<EmojiGridView.columns {
                    let i = range.lowerBound + row * EmojiGridView.columns + col
                    guard range.contains(i) else { break }
                    let rect = NSRect(x: CGFloat(col) * cell, y: top + CGFloat(row) * cell, width: cell, height: cell)
                    let emoji = items[i]
                    if emoji == selected || i == hover {
                        (emoji == selected ? Theme.coral.withAlphaComponent(0.22) : Theme.surfaceHi).setFill()
                        NSBezierPath(roundedRect: rect.insetBy(dx: 1, dy: 1), xRadius: 8, yRadius: 8).fill()
                    }
                    let size = (emoji as NSString).size(withAttributes: EmojiGridView.emojiAttrs)
                    (emoji as NSString).draw(at: NSPoint(x: rect.midX - size.width / 2, y: rect.midY - size.height / 2),
                                             withAttributes: EmojiGridView.emojiAttrs)
                }
            }
        }
    }

    // MARK: Mouse

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    private func setHover(_ i: Int?) {
        guard i != hover else { return }
        for old in [hover, i].compactMap({ $0 }) { if let r = cellRect(old) { setNeedsDisplay(r) } }
        hover = i
    }

    override func mouseMoved(with event: NSEvent) { setHover(index(at: convert(event.locationInWindow, from: nil))) }
    override func mouseExited(with event: NSEvent) { setHover(nil) }
    override func scrollWheel(with event: NSEvent) {
        super.scrollWheel(with: event)
        setHover(index(at: convert(event.locationInWindow, from: nil)))
    }

    override func mouseDown(with event: NSEvent) { pressed = index(at: convert(event.locationInWindow, from: nil)) }

    override func mouseUp(with event: NSEvent) {
        defer { pressed = nil }
        guard let i = index(at: convert(event.locationInWindow, from: nil)), i == pressed else { return }
        onPick?(i)
    }
}

/// Small outlined "GIF" button in the picker's category row: imports .gif stickers.
final class GifImportButton: NSButton {
    private var hovering = false

    init(target: AnyObject?, action: Selector?) {
        super.init(frame: .zero)
        self.target = target
        self.action = action
        title = ""
        isBordered = false
        focusRingType = .none
        setButtonType(.momentaryPushIn)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    override func mouseEntered(with event: NSEvent) { hovering = true; needsDisplay = true }
    override func mouseExited(with event: NSEvent) { hovering = false; needsDisplay = true }

    override func draw(_ dirtyRect: NSRect) {
        if hovering || isHighlighted {
            Theme.surfaceHi.setFill()
            NSBezierPath(roundedRect: bounds.insetBy(dx: 1, dy: 1), xRadius: 8, yRadius: 8).fill()
        }
        let color = hovering ? Theme.coral : Theme.textDim
        let pill = NSBezierPath(roundedRect: bounds.insetBy(dx: 3, dy: 8), xRadius: 4, yRadius: 4)
        pill.lineWidth = 1
        (hovering ? Theme.coral : Theme.textMuted).setStroke()
        pill.stroke()
        let attrs: [NSAttributedString.Key: Any] = [.font: Theme.font(10, .semibold), .foregroundColor: color]
        let text = L(.pickerGif) as NSString
        let size = text.size(withAttributes: attrs)
        text.draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2), withAttributes: attrs)
    }
}

/// One emoji in the picker's category row.
final class EmojiButton: NSButton {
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
        if isActive {
            Theme.coral.setFill()
            NSBezierPath(rect: NSRect(x: 7, y: bounds.height - 2, width: bounds.width - 14, height: 2)).fill()
        }
        let attrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: side * 0.6)]
        let size = (emoji as NSString).size(withAttributes: attrs)
        (emoji as NSString).draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2),
                                 withAttributes: attrs)
    }
}
