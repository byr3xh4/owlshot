import AppKit

/// Friendly 5-card onboarding guide (Back / Next / Skip / Done). Shown once on first launch and from the
/// menu bar / Settings anytime. Shortcut chips come from the live hotkey config (macOS symbols).
@MainActor
final class GuideWindow: NSObject, NSWindowDelegate {
    struct Card {
        let symbol: String
        let title: S
        let body: S
        let keys: [HotkeyAction]
    }

    static let cards: [Card] = [
        Card(symbol: "camera.viewfinder", title: .guide1Title, body: .guide1Body, keys: [.captureRegion]),
        Card(symbol: "scribble", title: .guide2Title, body: .guide2Body, keys: []),
        Card(symbol: "text.viewfinder", title: .guide3Title, body: .guide3Body, keys: [.ocrCapture]),
        Card(symbol: "record.circle", title: .guide4Title, body: .guide4Body, keys: [.recordVideo]),
        Card(symbol: "keyboard", title: .guide5Title, body: .guide5Body, keys: [.captureFullscreen]),
    ]

    let window: NSWindow
    let root: FlippedView
    private let configSource: () -> AppConfig
    private(set) var index = 0
    /// False when the wrapped body text of the current card does not fit its box (selftest).
    private(set) var bodyFits = true
    /// Done / Skip was pressed.
    private(set) var finished = false
    var onClose: (() -> Void)?

    private static let width: CGFloat = 540
    private static let height: CGFloat = 430
    private static let bodyHeight: CGFloat = 66

    init(config: @escaping () -> AppConfig) {
        configSource = config
        root = FlippedView()
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: GuideWindow.width, height: GuideWindow.height),
                          styleMask: [.titled, .closable, .fullSizeContentView], backing: .buffered, defer: false)
        super.init()
        window.isReleasedWhenClosed = false
        window.titlebarAppearsTransparent = true
        window.titleVisibility = .hidden
        window.title = L(.trayGuide)
        window.backgroundColor = Theme.bg
        window.appearance = NSAppearance(named: .darkAqua)
        window.isMovableByWindowBackground = true
        window.delegate = self
        window.contentView = root
        root.frame = NSRect(x: 0, y: 0, width: GuideWindow.width, height: GuideWindow.height)
        refresh()
        window.center()
    }

    func show() {
        guard !AppEnv.headless else { return }
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
    }

    func close() {
        window.close()
    }

    func windowWillClose(_ notification: Notification) {
        onClose?()
    }

    func go(_ card: Int) {
        index = max(0, min(card, GuideWindow.cards.count - 1))
        refresh()
    }

    /// Lays out the current card for the current language and hotkeys.
    func refresh() {
        window.title = L(.trayGuide)
        root.subviews.forEach { $0.removeFromSuperview() }
        let width = GuideWindow.width, height = GuideWindow.height, pad: CGFloat = 22
        let card = GuideWindow.cards[index]
        let config = configSource()

        let title = UIFactory.label(L(.trayGuide), font: Theme.font(14, .semibold))
        title.setFrameOrigin(NSPoint(x: 80, y: (44 - title.frame.height) / 2))
        root.addSubview(title)

        // Hero: soft coral disc with the card's symbol.
        let hero = RoundedBox(frame: NSRect(x: (width - 84) / 2, y: 58, width: 84, height: 84),
                              fill: Theme.coral.withAlphaComponent(0.14), stroke: Theme.coral.withAlphaComponent(0.35), radius: 42)
        if let symbol = UIFactory.symbol(card.symbol, size: 32, color: Theme.coral) {
            let image = NSImageView(image: symbol)
            image.frame = hero.bounds
            image.imageScaling = .scaleNone
            hero.addSubview(image)
        }
        root.addSubview(hero)

        let headline = UIFactory.label(L(card.title), font: Theme.font(21, .bold))
        headline.setFrameOrigin(NSPoint(x: (width - headline.frame.width) / 2, y: 160))
        root.addSubview(headline)

        let bodyText = L(card.body)
        let bodyFont = Theme.font(14)
        let bodyWidth = width - 96
        let body = NSTextField(wrappingLabelWithString: bodyText)
        body.font = bodyFont
        body.textColor = Theme.textDim
        body.alignment = .center
        body.identifier = LayoutAudit.mayTruncate   // wrapped: checked by height below instead
        body.frame = NSRect(x: 48, y: 200, width: bodyWidth, height: GuideWindow.bodyHeight)
        root.addSubview(body)
        let needed = (bodyText as NSString).boundingRect(with: NSSize(width: bodyWidth - 8, height: 1000),
                                                         options: [.usesLineFragmentOrigin, .usesFontLeading],
                                                         attributes: [.font: bodyFont]).height
        bodyFits = ceil(needed) <= GuideWindow.bodyHeight

        // Shortcut chips: [label  keycap], centred.
        let chips = card.keys.map { makeChip(L($0.title), config.hotkey($0).display) }
        let chipGap: CGFloat = 10
        let chipsWidth = chips.reduce(0) { $0 + $1.frame.width } + chipGap * CGFloat(max(0, chips.count - 1))
        var x = (width - chipsWidth) / 2
        for chip in chips {
            chip.setFrameOrigin(NSPoint(x: x, y: 282))
            root.addSubview(chip)
            x += chip.frame.width + chipGap
        }

        // Progress dots.
        let count = GuideWindow.cards.count
        let dotStep: CGFloat = 18
        let dotsX = width / 2 - dotStep * CGFloat(count - 1) / 2
        for i in 0..<count {
            let on = i == index
            let w: CGFloat = on ? 18 : 8
            let dot = RoundedBox(frame: NSRect(x: dotsX + dotStep * CGFloat(i) - w / 2, y: 336, width: w, height: 8),
                                 fill: on ? Theme.coral : Theme.border, stroke: nil, radius: 4)
            root.addSubview(dot)
        }

        // Footer: Skip on the left, Back + Next/Done on the right.
        let last = index == count - 1
        let rowY = height - 16 - PillButton.height - 4
        let next = PillButton(title: L(last ? .guideDone : .guideNext), fill: Theme.mint, titleColor: NSColor(hex: 0x0B1A12),
                              target: self, action: #selector(nextCard))
        next.minWidth = 96
        next.sizeToIntrinsic()
        next.keyEquivalent = "\r"
        next.setFrameOrigin(NSPoint(x: width - pad - next.frame.width, y: rowY))
        root.addSubview(next)
        if index > 0 {
            let back = PillButton(title: L(.guideBack), fill: Theme.surfaceHi, titleColor: Theme.text,
                                  target: self, action: #selector(previousCard))
            back.minWidth = 80
            back.sizeToIntrinsic()
            back.keyEquivalent = "\u{F702}"   // NSLeftArrowFunctionKey
            back.setFrameOrigin(NSPoint(x: next.frame.minX - 10 - back.frame.width, y: rowY))
            root.addSubview(back)
        }
        if !last {
            let skip = PillButton(title: L(.guideSkip), fill: Theme.bg, titleColor: Theme.textMuted,
                                  target: self, action: #selector(skip))
            skip.keyEquivalent = "\u{1b}"
            skip.setFrameOrigin(NSPoint(x: pad - 8, y: rowY))
            root.addSubview(skip)
        }
    }

    private func makeChip(_ label: String, _ key: String) -> RoundedBox {
        let text = UIFactory.label(label, font: Theme.font(12.5), color: Theme.textDim)
        let keyLabel = UIFactory.label(key, font: Theme.mono(12, .semibold))
        let cap = RoundedBox(frame: NSRect(x: 0, y: 0, width: keyLabel.frame.width + 16, height: 22),
                             fill: Theme.surfaceHi, stroke: Theme.border, radius: 5)
        keyLabel.setFrameOrigin(NSPoint(x: 8, y: (22 - keyLabel.frame.height) / 2))
        cap.addSubview(keyLabel)
        let chip = RoundedBox(frame: NSRect(x: 0, y: 0, width: 12 + text.frame.width + 8 + cap.frame.width + 5, height: 32),
                              fill: Theme.surface, stroke: Theme.border, radius: 8)
        text.setFrameOrigin(NSPoint(x: 12, y: (32 - text.frame.height) / 2))
        cap.setFrameOrigin(NSPoint(x: text.frame.maxX + 8, y: 5))
        chip.addSubview(text)
        chip.addSubview(cap)
        return chip
    }

    // MARK: Actions

    @objc func nextCard() {
        if index == GuideWindow.cards.count - 1 {
            finished = true
            close()
        } else {
            go(index + 1)
        }
    }

    @objc func previousCard() {
        go(index - 1)
    }

    @objc private func skip() {
        finished = true
        close()
    }
}
