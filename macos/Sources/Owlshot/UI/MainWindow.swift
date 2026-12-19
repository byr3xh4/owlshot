import AppKit

/// Compact charcoal main window, laid out like the Windows app: a left sidebar (owl, Capture / Shortcuts /
/// Video & Audio / Settings) and the selected page on the right.
/// Capture: the six action cards in a 3 × 2 grid + Quick Settings. Shortcuts: the six shortcut pickers + reset.
/// Video & Audio: record card, audio sources, frame rate, output folder. Settings: language, login, clipboard, folder, about.
/// Laid out by hand from the measured strings, so nothing is cut or overlaps in either language.
@MainActor
final class MainWindowController: NSObject, NSWindowDelegate {
    enum Page: Int, CaseIterable {
        case capture, shortcuts, video, settings

        var title: S {
            switch self {
            case .capture: return .navCapture
            case .shortcuts: return .navShortcuts
            case .video: return .navVideo
            case .settings: return .navSettings
            }
        }

        var symbol: String {
            switch self {
            case .capture: return "crop"
            case .shortcuts: return "keyboard"
            case .video: return "video"
            case .settings: return "gearshape"
            }
        }
    }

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
    /// Runs once the window has closed (the app drops its reference).
    var onClose: (@MainActor () -> Void)?

    /// Shortcut pickers on the Shortcuts page (selftest).
    var shortcutCount: Int { chips.count }

    private static let pad: CGFloat = 20
    private static let gap: CGFloat = 12
    private static let headerHeight: CGFloat = 52
    private static let minContentWidth: CGFloat = 480
    private static let cardColumns = 3
    private static let cardInset: CGFloat = 16
    private static let cardMinWidth: CGFloat = 196
    private static let tileSize: CGFloat = 36
    private static let wideCardHeight: CGFloat = 72
    private static let badgeHeight: CGFloat = 24
    private static let cardTitleFont = Theme.font(14, .semibold)
    private static let cardSubFont = Theme.font(11.5)
    private static let badgeFont = Theme.font(11.5, .medium)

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

    /// Switches the right-hand content to `page` (sidebar click).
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
        // Released after the close finishes (never mid-callback), so the app idles in the menu bar.
        DispatchQueue.main.async { [weak self] in
            MainActor.assumeIsolated { self?.onClose?() }
        }
    }

    // MARK: Layout

    func refresh() {
        let config = configSource()
        let failed = failedSource()
        root.subviews.forEach { $0.removeFromSuperview() }
        chips.removeAll()
        let pad = MainWindowController.pad, gap = MainWindowController.gap
        let inset = MainWindowController.cardInset

        // Sidebar: measure.
        let navFont = Theme.font(13, .medium)
        let navNeed = Page.allCases.map { L($0.title).width(navFont) }.max() ?? 0
        let sidebarWidth = ceil(max(176, 16 + 46 + navNeed + 12 + 12))

        // Header (right of the sidebar): page title + EN/TR.
        let pageTitle = UIFactory.label(L(page.title), font: Theme.font(17, .semibold))
        let languages = languageControl()
        languages.toolTip = L(.language)
        let headerNeed = pad + pageTitle.frame.width + 24 + languages.frame.width + pad

        // Capture cards: widest title, hotkey badge and subtitle word decide the card width.
        var badgeNeed: CGFloat = 0
        for action in HotkeyAction.allCases {
            badgeNeed = max(badgeNeed, config.hotkey(action).display.width(MainWindowController.badgeFont) + 4 + 18)
        }
        var cardInner = MainWindowController.cardMinWidth - inset * 2
        cardInner = max(cardInner, MainWindowController.tileSize + 12 + badgeNeed)
        for action in HotkeyAction.allCases {
            cardInner = max(cardInner, L(action.cardTitle).width(MainWindowController.cardTitleFont) + 4)
            for word in L(action.subtitle).split(separator: " ") {
                cardInner = max(cardInner, String(word).width(MainWindowController.cardSubFont) + 4)
            }
        }
        let gridNeed = pad * 2 + (cardInner + inset * 2) * CGFloat(MainWindowController.cardColumns)
            + gap * CGFloat(MainWindowController.cardColumns - 1)
        let record = HotkeyAction.recordVideo
        let wideNeed = pad * 2 + inset + MainWindowController.tileSize + 14
            + max(L(record.cardTitle).width(MainWindowController.cardTitleFont), L(record.subtitle).width(MainWindowController.cardSubFont))
            + 4 + 12 + badgeNeed + inset

        // Shortcut chips share one width.
        var chipWidth: CGFloat = 0
        for action in HotkeyAction.allCases {
            for text in [config.hotkey(action).display, L(.pressKeys), "⌃⌥⇧⌘F12"] {
                chipWidth = max(chipWidth, PillButton(title: text, fill: Theme.bg, titleColor: Theme.text, target: nil, action: nil).frame.width)
            }
        }
        let hint = UIFactory.label(L(.shortcutsHint), font: Theme.font(11), color: Theme.textDim)
        let reset = PillButton(title: L(.resetDefaults), fill: Theme.surface, titleColor: Theme.textDim,
                               target: self, action: #selector(resetDefaults))

        // Rows of every page (fresh controls per page).
        let quickRows = makeQuickRows(config)
        let shortcutRows = makeShortcutRows(config, failed: failed, chipWidth: chipWidth)
        let videoRows = makeVideoRows(config)
        let settingsRows = makeSettingsRows(config)
        let rowsNeed = (quickRows + shortcutRows + videoRows + settingsRows).map { $0.need }.max() ?? 0

        let contentWidth = ceil(max(MainWindowController.minContentWidth, headerNeed, gridNeed, wideNeed,
                                    pad * 2 + rowsNeed, pad * 2 + 2 + hint.frame.width))

        // Build every page (the window height fits all of them).
        let pages = [
            buildCapturePage(width: contentWidth, config: config, failed: failed, rows: quickRows),
            buildShortcutsPage(width: contentWidth, rows: shortcutRows, hint: hint, reset: reset),
            buildVideoPage(width: contentWidth, config: config, failed: failed, rows: videoRows),
            buildSettingsPage(width: contentWidth, rows: settingsRows),
        ]
        let headerHeight = MainWindowController.headerHeight
        let contentHeight = max(pages.map { $0.frame.height }.max() ?? 0, 420)
        let width = sidebarWidth + contentWidth
        let height = ceil(headerHeight + contentHeight)

        pageView = pages[page.rawValue]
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

    // MARK: Pages

    /// Six bento cards (3 × 2, Windows card order) and Quick Settings below.
    private func buildCapturePage(width: CGFloat, config: AppConfig, failed: Set<HotkeyAction>, rows: [Row]) -> FlippedView {
        let pad = MainWindowController.pad, gap = MainWindowController.gap
        let columns = MainWindowController.cardColumns
        let view = FlippedView()
        var y: CGFloat = 4
        let cardWidth = floor((width - pad * 2 - gap * CGFloat(columns - 1)) / CGFloat(columns))
        let cards = HotkeyAction.cardOrder.map {
            makeBentoCard($0, width: cardWidth, hotkey: config.hotkey($0), failed: failed.contains($0))
        }
        let cardHeight = cards.map { $0.frame.height }.max() ?? 0
        for (index, card) in cards.enumerated() {
            card.frame = NSRect(x: pad + CGFloat(index % columns) * (cardWidth + gap),
                                y: y + CGFloat(index / columns) * (cardHeight + gap), width: cardWidth, height: cardHeight)
            view.addSubview(card)
        }
        let gridRows = (cards.count + columns - 1) / columns
        y += CGFloat(gridRows) * cardHeight + CGFloat(max(0, gridRows - 1)) * gap + 22
        y = addSectionTitle(L(.quickSettings), y: y, in: view)
        y = addRowsBox(rows, y: y, width: width, in: view)
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y))
        return view
    }

    private func buildShortcutsPage(width: CGFloat, rows: [Row], hint: NSTextField, reset: PillButton) -> FlippedView {
        let pad = MainWindowController.pad
        let view = FlippedView()
        var y: CGFloat = 4
        y = addSectionTitle(L(.shortcuts), y: y, in: view)
        hint.setFrameOrigin(NSPoint(x: pad + 2, y: y))
        view.addSubview(hint)
        y += hint.frame.height + 12
        y = addRowsBox(rows, y: y, width: width, in: view)
        reset.setFrameOrigin(NSPoint(x: pad, y: y))
        view.addSubview(reset)
        y += PillButton.height + 18
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y))
        return view
    }

    private func buildVideoPage(width: CGFloat, config: AppConfig, failed: Set<HotkeyAction>, rows: [Row]) -> FlippedView {
        let pad = MainWindowController.pad
        let view = FlippedView()
        var y: CGFloat = 4
        let card = makeWideCard(.recordVideo, width: width - pad * 2, hotkey: config.hotkey(.recordVideo),
                                failed: failed.contains(.recordVideo))
        card.setFrameOrigin(NSPoint(x: pad, y: y))
        view.addSubview(card)
        y = card.frame.maxY + 22
        y = addSectionTitle(L(.audioSources), y: y, in: view)
        y = addRowsBox(rows, y: y, width: width, in: view)
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y))
        return view
    }

    private func buildSettingsPage(width: CGFloat, rows: [Row]) -> FlippedView {
        let view = FlippedView()
        var y: CGFloat = 4
        y = addSectionTitle(L(.settingsTitle), y: y, in: view)
        y = addRowsBox(rows, y: y, width: width, in: view)
        view.frame = NSRect(x: 0, y: 0, width: width, height: ceil(y))
        return view
    }

    private func addSectionTitle(_ text: String, y: CGFloat, in view: NSView) -> CGFloat {
        let label = UIFactory.label(text.uppercased(with: Strings.lang.locale), font: Theme.font(11, .semibold), color: Theme.textMuted)
        label.setFrameOrigin(NSPoint(x: MainWindowController.pad + 2, y: y))
        view.addSubview(label)
        return y + label.frame.height + 8
    }

    /// Rounded surface box with the rows separated by hairlines; returns the y below it.
    private func addRowsBox(_ rows: [Row], y: CGFloat, width: CGFloat, in view: NSView) -> CGFloat {
        let pad = MainWindowController.pad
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
        return y + rowY + 18
    }

    // MARK: Cards

    /// Bento card: icon tile and shortcut badge on top, title and (wrapped) subtitle below. Click runs the action.
    private func makeBentoCard(_ action: HotkeyAction, width: CGFloat, hotkey: Hotkey, failed: Bool) -> ActionCard {
        let inset = MainWindowController.cardInset
        let card = ActionCard(rect: NSRect(x: 0, y: 0, width: width, height: 100))
        card.onClick = { [weak self] in self?.app?.perform(action) }
        card.toolTip = L(action.subtitle)
        let tile = makeTile(action, origin: NSPoint(x: inset, y: inset))
        card.addSubview(tile)
        let badge = hotkeyBadge(hotkey, failed: failed)
        badge.setFrameOrigin(NSPoint(x: width - inset - badge.frame.width, y: tile.frame.midY - badge.frame.height / 2))
        card.addSubview(badge)

        let title = UIFactory.label(L(action.cardTitle), font: MainWindowController.cardTitleFont)
        title.setFrameOrigin(NSPoint(x: inset, y: tile.frame.maxY + 12))
        card.addSubview(title)
        var y = title.frame.maxY + 3
        let subFont = MainWindowController.cardSubFont
        for line in MainWindowController.wrap(L(action.subtitle), font: subFont, width: width - inset * 2 - 4) {
            let label = UIFactory.label(line, font: subFont, color: Theme.textDim)
            label.setFrameOrigin(NSPoint(x: inset, y: y))
            card.addSubview(label)
            y = label.frame.maxY
        }
        card.setFrameSize(NSSize(width: width, height: ceil(y + inset)))
        return card
    }

    /// Full-width card (Windows `Card`): tile, title + subtitle, shortcut badge on the right.
    private func makeWideCard(_ action: HotkeyAction, width: CGFloat, hotkey: Hotkey, failed: Bool) -> ActionCard {
        let inset = MainWindowController.cardInset, height = MainWindowController.wideCardHeight
        let card = ActionCard(rect: NSRect(x: 0, y: 0, width: width, height: height))
        card.onClick = { [weak self] in self?.app?.perform(action) }
        card.toolTip = L(action.subtitle)
        let tile = makeTile(action, origin: NSPoint(x: inset, y: (height - MainWindowController.tileSize) / 2))
        card.addSubview(tile)
        let textX = tile.frame.maxX + 14
        let title = UIFactory.label(L(action.cardTitle), font: MainWindowController.cardTitleFont)
        title.setFrameOrigin(NSPoint(x: textX, y: height / 2 - title.frame.height - 1))
        let sub = UIFactory.label(L(action.subtitle), font: MainWindowController.cardSubFont, color: Theme.textDim)
        sub.setFrameOrigin(NSPoint(x: textX, y: height / 2 + 1))
        card.addSubview(title)
        card.addSubview(sub)
        let badge = hotkeyBadge(hotkey, failed: failed)
        badge.setFrameOrigin(NSPoint(x: width - inset - badge.frame.width, y: (height - badge.frame.height) / 2))
        card.addSubview(badge)
        return card
    }

    private func makeTile(_ action: HotkeyAction, origin: NSPoint) -> RoundedBox {
        let side = MainWindowController.tileSize
        let tile = RoundedBox(frame: NSRect(origin: origin, size: NSSize(width: side, height: side)),
                              fill: Theme.coral.withAlphaComponent(0.16), stroke: nil, radius: 9)
        if let symbol = UIFactory.symbol(action.symbol, size: 16, color: Theme.coral) {
            let image = NSImageView(image: symbol)
            image.frame = tile.bounds
            image.imageScaling = .scaleNone
            tile.addSubview(image)
        }
        return tile
    }

    /// Read-only shortcut pill (shortcuts are changed on the Shortcuts page, as on Windows). Red when unavailable.
    private func hotkeyBadge(_ hotkey: Hotkey, failed: Bool) -> RoundedBox {
        let height = MainWindowController.badgeHeight
        let label = UIFactory.label(hotkey.display, font: MainWindowController.badgeFont, color: failed ? Theme.stop : Theme.textDim)
        let box = RoundedBox(frame: NSRect(x: 0, y: 0, width: ceil(label.frame.width + 18), height: height),
                             fill: Theme.bg, stroke: Theme.border, radius: height / 2)
        label.setFrameOrigin(NSPoint(x: 9, y: (height - label.frame.height) / 2))
        box.addSubview(label)
        if failed { box.toolTip = L(.toastHotkeyFailTitle) }
        return box
    }

    /// Greedy word wrap so every line fits `width` (each line becomes its own single-line label).
    static func wrap(_ text: String, font: NSFont, width: CGFloat) -> [String] {
        var lines: [String] = []
        var current = ""
        for word in text.split(separator: " ").map(String.init) {
            let candidate = current.isEmpty ? word : current + " " + word
            if current.isEmpty || candidate.width(font) <= width {
                current = candidate
            } else {
                lines.append(current)
                current = word
            }
        }
        if !current.isEmpty { lines.append(current) }
        return lines
    }

    // MARK: Rows

    @MainActor
    private struct Row {
        let title: String
        let subtitle: String?
        let subtitleMayTruncate: Bool
        let control: NSView?
        var need: CGFloat {
            let titleWidth = title.width(Theme.font(13, .medium)) + 4
            let subWidth = subtitleMayTruncate ? 120 : (subtitle?.width(Theme.font(11.5)) ?? 0) + 4
            return 16 + max(titleWidth, subWidth) + 24 + (control?.frame.width ?? 0) + 16
        }
    }

    private func folderRow(_ config: AppConfig) -> Row {
        let choose = PillButton(title: L(.chooseButton), fill: Theme.surfaceHi, titleColor: Theme.text,
                                target: self, action: #selector(chooseFolder))
        let folder = (config.saveFolder as NSString).abbreviatingWithTildeInPath
        return Row(title: L(.outputFolder), subtitle: folder, subtitleMayTruncate: true, control: choose)
    }

    private func micRow(_ config: AppConfig) -> Row {
        Row(title: L(.includeMic), subtitle: nil, subtitleMayTruncate: false,
            control: toggle(config.microphone, #selector(micToggled(_:))))
    }

    private func systemAudioRow(_ config: AppConfig) -> Row {
        Row(title: L(.systemAudio), subtitle: nil, subtitleMayTruncate: false,
            control: toggle(config.systemAudio, #selector(systemAudioToggled(_:))))
    }

    private func makeQuickRows(_ config: AppConfig) -> [Row] {
        [
            micRow(config),
            systemAudioRow(config),
            Row(title: L(.copyToClipboard), subtitle: nil, subtitleMayTruncate: false,
                control: toggle(config.copyToClipboard, #selector(copyToggled(_:)))),
            folderRow(config),
        ]
    }

    private func makeShortcutRows(_ config: AppConfig, failed: Set<HotkeyAction>, chipWidth: CGFloat) -> [Row] {
        HotkeyAction.allCases.map { action in
            let isFailed = failed.contains(action)
            let chip = PillButton(title: config.hotkey(action).display, fill: Theme.bg,
                                  titleColor: isFailed ? Theme.stop : Theme.text, target: self, action: #selector(chipClicked(_:)))
            chip.minWidth = chipWidth
            chip.sizeToIntrinsic()
            chip.toolTip = isFailed ? L(.toastHotkeyFailTitle) : L(.tipChangeShortcut)
            chips[action] = chip
            return Row(title: L(action.title), subtitle: nil, subtitleMayTruncate: false, control: chip)
        }
    }

    private func makeVideoRows(_ config: AppConfig) -> [Row] {
        let fps = NSSegmentedControl(labels: AppConfig.supportedFPS.map { String(format: L(.fpsFormat), $0) },
                                     trackingMode: .selectOne, target: self, action: #selector(fpsChanged(_:)))
        fps.selectedSegment = AppConfig.supportedFPS.firstIndex(of: config.videoFPS) ?? 1
        fps.sizeToFit()
        return [
            micRow(config),
            systemAudioRow(config),
            Row(title: L(.frameRate), subtitle: L(.videoFormat) + ": " + L(.videoFormatValue), subtitleMayTruncate: false, control: fps),
            folderRow(config),
        ]
    }

    private func makeSettingsRows(_ config: AppConfig) -> [Row] {
        [
            Row(title: L(.language), subtitle: L(.languageSub), subtitleMayTruncate: false, control: languageControl()),
            Row(title: L(.launchAtLogin), subtitle: L(.launchAtLoginSub), subtitleMayTruncate: false,
                control: toggle(config.launchAtLogin, #selector(launchAtLoginToggled(_:)))),
            Row(title: L(.copyToClipboard), subtitle: L(.copyToClipboardSub), subtitleMayTruncate: false,
                control: toggle(config.copyToClipboard, #selector(copyToggled(_:)))),
            folderRow(config),
            Row(title: L(.updAuto), subtitle: L(.updAutoSub), subtitleMayTruncate: false,
                control: toggle(config.checkUpdates, #selector(checkUpdatesToggled(_:)))),
            updateRow(),
            Row(title: L(.titleVersion),
                subtitle: L(.configFile) + ":  " + (ConfigStore.shared.url.path as NSString).abbreviatingWithTildeInPath,
                subtitleMayTruncate: true, control: nil),
        ]
    }

    private func updateRow() -> Row {
        let busy = Updater.shared.isBusy
        let button = PillButton(title: L(busy ? .updChecking : .updCheck), fill: Theme.surfaceHi, titleColor: Theme.text,
                                target: self, action: #selector(checkForUpdates))
        button.isEnabled = !busy
        return Row(title: L(.updSection), subtitle: String(format: L(.updCurrentFmt), AppEnv.version),
                   subtitleMayTruncate: false, control: button)
    }

    private func languageControl() -> NSSegmentedControl {
        let languages = NSSegmentedControl(labels: ["EN", "TR"], trackingMode: .selectOne, target: self,
                                           action: #selector(languageChanged(_:)))
        languages.selectedSegment = Strings.lang == .tr ? 1 : 0
        languages.sizeToFit()
        return languages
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
        if let control = row.control {
            control.setFrameOrigin(NSPoint(x: width - 16 - control.frame.width, y: (height - control.frame.height) / 2))
            view.addSubview(control)
        }
        if let text = row.subtitle {
            title.setFrameOrigin(NSPoint(x: 16, y: 10))
            let sub = UIFactory.label(text, font: Theme.font(11.5), color: Theme.textDim)
            if row.subtitleMayTruncate {
                sub.identifier = LayoutAudit.mayTruncate
                sub.lineBreakMode = .byTruncatingMiddle
                sub.toolTip = text
                let right = row.control.map { $0.frame.minX - 24 } ?? width - 16
                sub.frame.size.width = min(sub.frame.width, right - 16)
            }
            sub.setFrameOrigin(NSPoint(x: 16, y: title.frame.maxY + 2))
            view.addSubview(sub)
        } else {
            title.setFrameOrigin(NSPoint(x: 16, y: (height - title.frame.height) / 2))
        }
        view.addSubview(title)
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
        refresh()
    }

    @objc private func fpsChanged(_ sender: NSSegmentedControl) {
        let index = max(0, min(sender.selectedSegment, AppConfig.supportedFPS.count - 1))
        app?.updateConfig { $0.videoFPS = AppConfig.supportedFPS[index] }
    }

    @objc private func systemAudioToggled(_ sender: NSSwitch) {
        app?.updateConfig { $0.systemAudio = sender.state == .on }
        refresh()
    }

    @objc private func micToggled(_ sender: NSSwitch) {
        app?.updateConfig { $0.microphone = sender.state == .on }
        refresh()
    }

    @objc private func launchAtLoginToggled(_ sender: NSSwitch) {
        app?.setLaunchAtLogin(sender.state == .on)
        refresh()
    }

    @objc private func checkUpdatesToggled(_ sender: NSSwitch) {
        app?.updateConfig { $0.checkUpdates = sender.state == .on }
        refresh()
    }

    @objc private func checkForUpdates() {
        app?.checkForUpdates()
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
            // 24 pt box: wide symbols (keyboard, video) are ~22 pt at 14 pt.
            icon.frame = NSRect(x: 12, y: (frame.height - 24) / 2, width: 24, height: 24)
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
