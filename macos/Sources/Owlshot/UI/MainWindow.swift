import AppKit

/// Compact charcoal main window: a left sidebar (owl, Capture / Settings / Guide) and the selected page on the right.
/// Capture holds the four quick-action cards with their shortcut pickers; Settings the output folder, clipboard,
/// frame rate, audio and Launch at Login; Guide a friendly, scrollable tour of every tool.
/// Laid out by hand from the measured strings, so nothing is cut or overlaps in either language.
@MainActor
final class MainWindowController: NSObject, NSWindowDelegate {
    enum Page: Int, CaseIterable {
        case capture, settings, guide

        var title: S {
            switch self {
            case .capture: return .navCapture
            case .settings: return .navSettings
            case .guide: return .navGuide
            }
        }

        var symbol: String {
            switch self {
            case .capture: return "crop"
            case .settings: return "gearshape"
            case .guide: return "info.circle"
            }
        }
    }

    /// Guide sections: SF Symbol, title, body and the shortcuts shown as chips (live from the config).
    struct GuideSection {
        let symbol: String
        let title: S
        let body: S
        let keys: [HotkeyAction]
    }

    static let guideSections: [GuideSection] = [
        GuideSection(symbol: "camera.viewfinder", title: .guide1Title, body: .guide1Body, keys: [.captureRegion, .captureFullscreen]),
        GuideSection(symbol: "scribble", title: .guide2Title, body: .guide2Body, keys: []),
        GuideSection(symbol: "text.viewfinder", title: .guide3Title, body: .guide3Body, keys: [.ocrCapture]),
        GuideSection(symbol: "record.circle", title: .guide4Title, body: .guide4Body, keys: [.recordVideo]),
        GuideSection(symbol: "keyboard", title: .guide5Title, body: .guide5Body, keys: []),
    ]

    let window: NSWindow
    let root: FlippedView
    /// The selected page's content (inside the scroll view; audited separately by the selftest).
    private(set) var pageView = FlippedView()
    private(set) var page: Page = .capture
    private let scroll = NSScrollView()
    private weak var app: AppController?
    private let configSource: () -> AppConfig
    private let failedSource: () -> Set<HotkeyAction>
    private let recorder: HotkeyRecorder
    private var chips: [HotkeyAction: PillButton] = [:]

    private static let pad: CGFloat = 20
    private static let gap: CGFloat = 12
    private static let headerHeight: CGFloat = 52
    private static let minContentWidth: CGFloat = 480

    init(app: AppController?, config: @escaping () -> AppConfig, failed: @escaping () -> Set<HotkeyAction>) {
        self.app = app
        configSource = config
        failedSource = failed
        recorder = HotkeyRecorder()
        root = FlippedView()
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 600),
                          styleMask: [.titled, .closable, .miniaturizable, .fullSizeContentView], backing: .buffered, defer: false)
        super.init()
        window.isReleasedWhenClosed = false
        window.title = "Owlshot"
        window.titlebarAppearsTransparent = true
        window.titleVisibility = .hidden
        window.backgroundColor = Theme.bg
        window.appearance = NSAppearance(named: .darkAqua)
        window.isMovableByWindowBackground = true
        window.delegate = self
        window.contentView = root
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.borderType = .noBorder
        scroll.drawsBackground = false
        refresh()
        window.center()
    }

    func show() {
        guard !AppEnv.headless else { return }
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
    }

    /// Switches the right-hand content to `page` (sidebar click, menu bar Guide item, first launch).
    func select(_ page: Page) {
        guard page != self.page else { return }
        if recorder.isRecording {
            recorder.cancel()
            app?.endHotkeyEdit()
        }
        self.page = page
        refresh()
    }

    func windowWillClose(_ notification: Notification) {
        if recorder.isRecording {
            recorder.cancel()
            app?.endHotkeyEdit()
        }
    }

    // MARK: Layout

    func refresh() {
        let config = configSource()
        let failed = failedSource()
        root.subviews.forEach { $0.removeFromSuperview() }
        chips.removeAll()
        let pad = MainWindowController.pad, gap = MainWindowController.gap

        // Sidebar: measure.
        let navFont = Theme.font(13, .medium)
        let navNeed = Page.allCases.map { L($0.title).width(navFont) }.max() ?? 0
        let sidebarWidth = ceil(max(176, 16 + 46 + navNeed + 12 + 12))

        // Header (right of the sidebar): page title + EN/TR.
        let pageTitle = UIFactory.label(L(page.title), font: Theme.font(17, .semibold))
        let languages = NSSegmentedControl(labels: ["EN", "TR"], trackingMode: .selectOne, target: self,
                                           action: #selector(languageChanged(_:)))
        languages.selectedSegment = Strings.lang == .tr ? 1 : 0
        languages.toolTip = L(.language)
        languages.sizeToFit()
        let headerNeed = pad + pageTitle.frame.width + 24 + languages.frame.width + pad

        // Capture page: measure cards.
        let cardPad: CGFloat = 14, icon: CGFloat = 32
        let titleFont = Theme.font(13, .semibold), subFont = Theme.font(11.5)
        var chipWidth: CGFloat = 0
        for action in HotkeyAction.allCases {
            for text in [config.hotkey(action).display, L(.pressKeys), "⌃⌥⇧⌘F12"] {
                chipWidth = max(chipWidth, PillButton(title: text, fill: Theme.bg, titleColor: Theme.text, target: nil, action: nil).frame.width)
            }
        }
        var cardNeed = chipWidth
        for action in HotkeyAction.allCases {
            cardNeed = max(cardNeed, icon + 12 + max(L(action.title).width(titleFont), L(action.subtitle).width(subFont)) + 4)
        }
        let cardWidthNeed = cardNeed + cardPad * 2
        let hint = UIFactory.label(L(.shortcutsHint), font: Theme.font(11), color: Theme.textMuted)
        let reset = PillButton(title: L(.resetDefaults), fill: Theme.surface, titleColor: Theme.textDim,
                               target: self, action: #selector(resetDefaults))
        let footerNeed = pad + hint.frame.width + 16 + reset.frame.width + pad

        // Settings page: measure rows.
        let rows = makeRows(config)
        let rowsNeed = rows.map { $0.need }.max() ?? 0

        // Guide page: intro line and the widest shortcut chip.
        let guideNeed = pad * 2 + L(.guideSub).width(Theme.font(12.5)) + 4

        let contentWidth = ceil(max(MainWindowController.minContentWidth, headerNeed, pad * 2 + cardWidthNeed * 2 + gap,
                                    pad * 2 + rowsNeed, footerNeed, guideNeed))

        // Build every page (the window height fits Capture and Settings; the Guide scrolls when taller).
        let capture = buildCapturePage(width: contentWidth, config: config, failed: failed, chipWidth: chipWidth,
                                       hint: hint, reset: reset)
        let settings = buildSettingsPage(width: contentWidth, rows: rows)
        let guide = buildGuidePage(width: contentWidth, config: config)
        let headerHeight = MainWindowController.headerHeight
        let contentHeight = max(capture.frame.height, settings.frame.height, 420)
        let width = sidebarWidth + contentWidth
        let height = ceil(headerHeight + contentHeight)

        pageView = [capture, settings, guide][page.rawValue]
        buildSidebar(width: sidebarWidth, height: height)

        pageTitle.setFrameOrigin(NSPoint(x: sidebarWidth + pad, y: 28 - pageTitle.frame.height / 2))
        languages.setFrameOrigin(NSPoint(x: width - pad - languages.frame.width, y: 28 - languages.frame.height / 2))
        root.addSubview(pageTitle)
        root.addSubview(languages)

        scroll.frame = NSRect(x: sidebarWidth, y: headerHeight, width: contentWidth, height: height - headerHeight)
        pageView.frame.size.width = contentWidth
        scroll.documentView = pageView
        root.addSubview(scroll)

        resizeKeepingTopLeft(to: NSSize(width: width, height: height))
    }

    private func buildSidebar(width: CGFloat, height: CGFloat) {
        let sidebar = FlippedView(frame: NSRect(x: 0, y: 0, width: width, height: height))
        let line = RoundedBox(frame: NSRect(x: width - 1, y: 0, width: 1, height: height), fill: Theme.border, stroke: nil, radius: 0)
        sidebar.addSubview(line)

        let logo = NSImageView(image: OwlLogo.image(points: 28))
        logo.frame = NSRect(x: 18, y: 42, width: 28, height: 28)
        let title = UIFactory.label("Owlshot", font: Theme.font(16, .bold))
        title.setFrameOrigin(NSPoint(x: logo.frame.maxX + 10, y: logo.frame.midY - title.frame.height / 2))
        sidebar.addSubview(logo)
        sidebar.addSubview(title)

        var y: CGFloat = 92
        for item in Page.allCases {
            let entry = SidebarItem(frame: NSRect(x: 12, y: y, width: width - 24, height: 36), symbol: item.symbol,
                                    title: L(item.title), active: item == page)
            entry.onClick = { [weak self] in self?.select(item) }
            sidebar.addSubview(entry)
            y += 36 + 6
        }

        let version = UIFactory.label("v\(AppEnv.version)", font: Theme.font(11), color: Theme.textMuted)
        version.setFrameOrigin(NSPoint(x: 20, y: height - 16 - version.frame.height))
        sidebar.addSubview(version)
        root.addSubview(sidebar)
    }

    private func buildCapturePage(width: CGFloat, config: AppConfig, failed: Set<HotkeyAction>, chipWidth: CGFloat,
                                  hint: NSTextField, reset: PillButton) -> FlippedView {
        let pad = MainWindowController.pad, gap = MainWindowController.gap
        let view = FlippedView()
        var y: CGFloat = 4
        y = addSectionTitle(L(.quickActions), y: y, in: view)
        let cardPad: CGFloat = 14
        let cardWidth = floor((width - pad * 2 - gap) / 2)
        let cardHeight: CGFloat = cardPad + 34 + 12 + PillButton.height + cardPad
        for (index, action) in HotkeyAction.allCases.enumerated() {
            let column = CGFloat(index % 2), row = CGFloat(index / 2)
            let frame = NSRect(x: pad + column * (cardWidth + gap), y: y + row * (cardHeight + gap), width: cardWidth, height: cardHeight)
            view.addSubview(makeCard(action, frame: frame, hotkey: config.hotkey(action), chipWidth: chipWidth,
                                     failed: failed.contains(action)))
        }
        y += cardHeight * 2 + gap + 16

        hint.setFrameOrigin(NSPoint(x: pad, y: y + (PillButton.height - hint.frame.height) / 2))
        reset.setFrameOrigin(NSPoint(x: width - pad - reset.frame.width, y: y))
        view.addSubview(hint)
        view.addSubview(reset)
        y += PillButton.height + 18
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y))
        return view
    }

    private func buildSettingsPage(width: CGFloat, rows: [Row]) -> FlippedView {
        let pad = MainWindowController.pad
        let view = FlippedView()
        var y: CGFloat = 4
        y = addSectionTitle(L(.settingsTitle), y: y, in: view)
        let box = RoundedBox(frame: NSRect(x: pad, y: y, width: width - pad * 2, height: 10), fill: Theme.surface, radius: 12)
        var rowY: CGFloat = 0
        for (index, row) in rows.enumerated() {
            if index > 0 {
                box.addSubview(RoundedBox(frame: NSRect(x: 16, y: rowY, width: box.frame.width - 32, height: 1),
                                          fill: Theme.border, stroke: nil, radius: 0))
                rowY += 1
            }
            let rowView = layoutRow(row, width: box.frame.width)
            rowView.setFrameOrigin(NSPoint(x: 0, y: rowY))
            box.addSubview(rowView)
            rowY += rowView.frame.height
        }
        box.setFrameSize(NSSize(width: box.frame.width, height: rowY))
        view.addSubview(box)
        y += rowY + 18
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y))
        return view
    }

    /// Guide: friendly section cards, [coral disc] title / wrapped body / shortcut chips. Each card's height follows
    /// its measured body text, so nothing is cut in either language.
    private func buildGuidePage(width: CGFloat, config: AppConfig) -> FlippedView {
        let pad = MainWindowController.pad, gap = MainWindowController.gap
        let view = FlippedView()
        let intro = UIFactory.label(L(.guideSub), font: Theme.font(12.5), color: Theme.textDim)
        intro.setFrameOrigin(NSPoint(x: pad + 2, y: 4))
        view.addSubview(intro)
        var y = intro.frame.maxY + 14

        let cardWidth = width - pad * 2
        let textX: CGFloat = 72
        let textWidth = cardWidth - textX - 16
        let bodyFont = Theme.font(13)
        for section in MainWindowController.guideSections {
            let card = RoundedBox(frame: NSRect(x: pad, y: y, width: cardWidth, height: 10), fill: Theme.surface, radius: 12)

            let disc = RoundedBox(frame: NSRect(x: 16, y: 16, width: 42, height: 42), fill: Theme.coral.withAlphaComponent(0.14),
                                  stroke: nil, radius: 21)
            if let symbol = UIFactory.symbol(section.symbol, size: 18, color: Theme.coral) {
                let image = NSImageView(image: symbol)
                image.frame = disc.bounds
                image.imageScaling = .scaleNone
                disc.addSubview(image)
            }
            card.addSubview(disc)

            let title = UIFactory.label(L(section.title), font: Theme.font(14, .semibold))
            title.setFrameOrigin(NSPoint(x: textX, y: 16))
            card.addSubview(title)

            let bodyText = L(section.body)
            let bodyHeight = ceil((bodyText as NSString).boundingRect(with: NSSize(width: textWidth - 6, height: 2000),
                                                                      options: [.usesLineFragmentOrigin, .usesFontLeading],
                                                                      attributes: [.font: bodyFont]).height) + 4
            let body = NSTextField(wrappingLabelWithString: bodyText)
            body.font = bodyFont
            body.textColor = Theme.textDim
            body.identifier = LayoutAudit.mayTruncate   // wraps; its height is measured above
            body.frame = NSRect(x: textX, y: title.frame.maxY + 4, width: textWidth, height: bodyHeight)
            card.addSubview(body)

            var bottom = body.frame.maxY
            var chipX = textX, chipY = body.frame.maxY + 10
            for action in section.keys {
                let chip = makeGuideChip(L(action.title), config.hotkey(action).display)
                if chipX > textX && chipX + chip.frame.width > textX + textWidth {
                    chipX = textX
                    chipY += chip.frame.height + 8
                }
                chip.setFrameOrigin(NSPoint(x: chipX, y: chipY))
                card.addSubview(chip)
                chipX += chip.frame.width + 10
                bottom = chip.frame.maxY
            }
            card.setFrameSize(NSSize(width: cardWidth, height: ceil(max(bottom, disc.frame.maxY) + 16)))
            view.addSubview(card)
            y = card.frame.maxY + gap
        }
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y + 6))
        return view
    }

    private func makeGuideChip(_ label: String, _ key: String) -> RoundedBox {
        let text = UIFactory.label(label, font: Theme.font(12), color: Theme.textDim)
        let keyLabel = UIFactory.label(key, font: Theme.mono(12, .semibold))
        let cap = RoundedBox(frame: NSRect(x: 0, y: 0, width: keyLabel.frame.width + 16, height: 22),
                             fill: Theme.surfaceHi, stroke: Theme.border, radius: 5)
        keyLabel.setFrameOrigin(NSPoint(x: 8, y: (22 - keyLabel.frame.height) / 2))
        cap.addSubview(keyLabel)
        let chip = RoundedBox(frame: NSRect(x: 0, y: 0, width: 12 + text.frame.width + 8 + cap.frame.width + 5, height: 30),
                              fill: Theme.bg, stroke: Theme.border, radius: 8)
        text.setFrameOrigin(NSPoint(x: 12, y: (30 - text.frame.height) / 2))
        cap.setFrameOrigin(NSPoint(x: text.frame.maxX + 8, y: 4))
        chip.addSubview(text)
        chip.addSubview(cap)
        return chip
    }

    private func addSectionTitle(_ text: String, y: CGFloat, in view: NSView) -> CGFloat {
        let label = UIFactory.label(text.uppercased(with: Strings.lang.locale), font: Theme.font(11, .semibold), color: Theme.textMuted)
        label.setFrameOrigin(NSPoint(x: MainWindowController.pad + 2, y: y))
        view.addSubview(label)
        return y + label.frame.height + 8
    }

    private func makeCard(_ action: HotkeyAction, frame: NSRect, hotkey: Hotkey, chipWidth: CGFloat, failed: Bool) -> NSView {
        let card = ActionCard(rect: frame)
        card.onClick = { [weak self] in self?.app?.perform(action) }
        card.toolTip = L(action.subtitle)

        let iconBox = RoundedBox(frame: NSRect(x: 14, y: 14, width: 32, height: 32), fill: Theme.coral.withAlphaComponent(0.16),
                                 stroke: nil, radius: 8)
        if let symbol = UIFactory.symbol(action.symbol, size: 15, color: Theme.coral) {
            let image = NSImageView(image: symbol)
            image.frame = iconBox.bounds
            image.imageScaling = .scaleNone
            iconBox.addSubview(image)
        }
        card.addSubview(iconBox)

        let title = UIFactory.label(L(action.title), font: Theme.font(13, .semibold))
        title.setFrameOrigin(NSPoint(x: 58, y: 13))
        let subtitle = UIFactory.label(L(action.subtitle), font: Theme.font(11.5), color: Theme.textDim)
        subtitle.setFrameOrigin(NSPoint(x: 58, y: title.frame.maxY + 2))
        card.addSubview(title)
        card.addSubview(subtitle)

        let chip = PillButton(title: hotkey.display, fill: Theme.bg, titleColor: failed ? Theme.stop : Theme.text,
                              target: self, action: #selector(chipClicked(_:)))
        chip.minWidth = chipWidth
        chip.sizeToIntrinsic()
        chip.toolTip = failed ? L(.toastHotkeyFailTitle) : L(.tipChangeShortcut)
        chip.setFrameOrigin(NSPoint(x: 14, y: frame.height - 14 - PillButton.height))
        card.addSubview(chip)
        chips[action] = chip
        return card
    }

    // MARK: Settings rows

    @MainActor
    private struct Row {
        let title: String
        let subtitle: String?
        let subtitleMayTruncate: Bool
        let control: NSView
        var need: CGFloat {
            let titleWidth = title.width(Theme.font(13, .medium)) + 4
            let subWidth = subtitleMayTruncate ? 120 : (subtitle?.width(Theme.font(11.5)) ?? 0) + 4
            return 16 + max(titleWidth, subWidth) + 24 + control.frame.width + 16
        }
    }

    private func makeRows(_ config: AppConfig) -> [Row] {
        let choose = PillButton(title: L(.chooseButton), fill: Theme.surfaceHi, titleColor: Theme.text,
                                target: self, action: #selector(chooseFolder))
        let fps = NSSegmentedControl(labels: AppConfig.supportedFPS.map { String(format: L(.fpsFormat), $0) },
                                     trackingMode: .selectOne, target: self, action: #selector(fpsChanged(_:)))
        fps.selectedSegment = AppConfig.supportedFPS.firstIndex(of: config.videoFPS) ?? 1
        fps.sizeToFit()
        let folder = (config.saveFolder as NSString).abbreviatingWithTildeInPath
        return [
            Row(title: L(.outputFolder), subtitle: folder, subtitleMayTruncate: true, control: choose),
            Row(title: L(.copyToClipboard), subtitle: L(.copyToClipboardSub), subtitleMayTruncate: false,
                control: toggle(config.copyToClipboard, #selector(copyToggled(_:)))),
            Row(title: L(.frameRate), subtitle: L(.videoFormatValue), subtitleMayTruncate: false, control: fps),
            Row(title: L(.systemAudio), subtitle: nil, subtitleMayTruncate: false,
                control: toggle(config.systemAudio, #selector(systemAudioToggled(_:)))),
            Row(title: L(.includeMic), subtitle: nil, subtitleMayTruncate: false,
                control: toggle(config.microphone, #selector(micToggled(_:)))),
            Row(title: L(.launchAtLogin), subtitle: L(.launchAtLoginSub), subtitleMayTruncate: false,
                control: toggle(config.launchAtLogin, #selector(launchAtLoginToggled(_:)))),
        ]
    }

    private func toggle(_ on: Bool, _ action: Selector) -> NSSwitch {
        let control = NSSwitch()
        control.state = on ? .on : .off
        control.target = self
        control.action = action
        control.setFrameSize(control.intrinsicContentSize)
        return control
    }

    private func layoutRow(_ row: Row, width: CGFloat) -> FlippedView {
        let height: CGFloat = row.subtitle == nil ? 44 : 56
        let view = FlippedView(frame: NSRect(x: 0, y: 0, width: width, height: height))
        let title = UIFactory.label(row.title, font: Theme.font(13, .medium))
        let control = row.control
        control.setFrameOrigin(NSPoint(x: width - 16 - control.frame.width, y: (height - control.frame.height) / 2))
        if let text = row.subtitle {
            title.setFrameOrigin(NSPoint(x: 16, y: 10))
            let sub = UIFactory.label(text, font: Theme.font(11.5), color: Theme.textDim)
            if row.subtitleMayTruncate {
                sub.identifier = LayoutAudit.mayTruncate
                sub.lineBreakMode = .byTruncatingMiddle
                sub.toolTip = text
                sub.frame.size.width = min(sub.frame.width, control.frame.minX - 24 - 16)
            }
            sub.setFrameOrigin(NSPoint(x: 16, y: title.frame.maxY + 2))
            view.addSubview(sub)
        } else {
            title.setFrameOrigin(NSPoint(x: 16, y: (height - title.frame.height) / 2))
        }
        view.addSubview(title)
        view.addSubview(control)
        return view
    }

    private func resizeKeepingTopLeft(to size: NSSize) {
        let old = window.frame
        var frame = window.frameRect(forContentRect: NSRect(origin: .zero, size: size))
        frame.origin = NSPoint(x: old.minX, y: old.maxY - frame.height)
        window.setFrame(frame, display: true)
        root.frame = NSRect(origin: .zero, size: size)
    }

    // MARK: Actions

    @objc private func languageChanged(_ sender: NSSegmentedControl) {
        app?.setLanguage(sender.selectedSegment == 1 ? .tr : .en)
    }

    @objc private func chipClicked(_ sender: NSButton) {
        guard let action = HotkeyAction.allCases.first(where: { chips[$0] === sender }) else { return }
        if recorder.isRecording {
            recorder.cancel()
            app?.endHotkeyEdit()
            refresh()
        }
        app?.beginHotkeyEdit()
        chips[action]?.title = L(.pressKeys)
        recorder.onPreview = { [weak self] text in
            self?.chips[action]?.title = text
        }
        recorder.begin { [weak self] hotkey in
            if let hotkey { self?.app?.assign(hotkey, to: action) }
            self?.app?.endHotkeyEdit()
            self?.refresh()
        }
    }

    @objc private func chooseFolder() {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.canCreateDirectories = true
        panel.allowsMultipleSelection = false
        panel.prompt = L(.chooseButton)
        panel.message = L(.chooseFolder)
        panel.directoryURL = URL(fileURLWithPath: (configSource().saveFolder as NSString).expandingTildeInPath, isDirectory: true)
        panel.beginSheetModal(for: window) { [weak self] response in
            guard response == .OK, let url = panel.url else { return }
            self?.app?.updateConfig { $0.saveFolder = url.path }
            self?.refresh()
        }
    }

    @objc private func copyToggled(_ sender: NSSwitch) {
        app?.updateConfig { $0.copyToClipboard = sender.state == .on }
    }

    @objc private func fpsChanged(_ sender: NSSegmentedControl) {
        let index = max(0, min(sender.selectedSegment, AppConfig.supportedFPS.count - 1))
        app?.updateConfig { $0.videoFPS = AppConfig.supportedFPS[index] }
    }

    @objc private func systemAudioToggled(_ sender: NSSwitch) {
        app?.updateConfig { $0.systemAudio = sender.state == .on }
    }

    @objc private func micToggled(_ sender: NSSwitch) {
        app?.updateConfig { $0.microphone = sender.state == .on }
    }

    @objc private func launchAtLoginToggled(_ sender: NSSwitch) {
        app?.setLaunchAtLogin(sender.state == .on)
        refresh()
    }

    @objc private func resetDefaults() {
        app?.resetDefaults()
        refresh()
    }
}

/// Clickable quick-action card with a hover highlight.
final class ActionCard: RoundedBox {
    var onClick: (() -> Void)?
    private var hovering = false

    init(rect: NSRect) {
        super.init(frame: rect, fill: Theme.surface, stroke: Theme.border, radius: 12)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    override func mouseEntered(with event: NSEvent) {
        hovering = true
        fill = Theme.surfaceHi
        stroke = Theme.coral.withAlphaComponent(0.45)
    }

    override func mouseExited(with event: NSEvent) {
        hovering = false
        fill = Theme.surface
        stroke = Theme.border
    }

    override func mouseUp(with event: NSEvent) {
        let p = convert(event.locationInWindow, from: nil)
        if hovering, bounds.contains(p) { onClick?() }
    }

    override func mouseDown(with event: NSEvent) {
        // Keep the click (do not start a window drag).
    }
}

/// Sidebar navigation entry: symbol + label; the active page gets the surface fill and a coral dot (as on Windows).
final class SidebarItem: FlippedView {
    var onClick: (() -> Void)?
    private let active: Bool
    private var hovering = false

    init(frame: NSRect, symbol: String, title: String, active: Bool) {
        self.active = active
        super.init(frame: frame)
        let color = active ? Theme.coral : Theme.icon
        if let image = UIFactory.symbol(symbol, size: 14, color: color) {
            let icon = NSImageView(image: image)
            icon.frame = NSRect(x: 14, y: (frame.height - 20) / 2, width: 20, height: 20)
            icon.imageScaling = .scaleNone
            addSubview(icon)
        }
        let label = UIFactory.label(title, font: Theme.font(13, .medium), color: active ? Theme.text : Theme.textDim)
        label.setFrameOrigin(NSPoint(x: 44, y: (frame.height - label.frame.height) / 2))
        addSubview(label)
        setAccessibilityRole(.button)
        setAccessibilityLabel(title)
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
        guard active || hovering else { return }
        let path = NSBezierPath(roundedRect: bounds, xRadius: 8, yRadius: 8)
        (active ? Theme.surface : Theme.surface.withAlphaComponent(0.6)).setFill()
        path.fill()
        if active {
            Theme.coral.setFill()
            NSBezierPath(ovalIn: NSRect(x: 4, y: bounds.midY - 2.5, width: 5, height: 5)).fill()
        }
    }

    override func mouseDown(with event: NSEvent) {
        // Keep the click (do not start a window drag).
    }

    override func mouseUp(with event: NSEvent) {
        if bounds.contains(convert(event.locationInWindow, from: nil)) { onClick?() }
    }
}
