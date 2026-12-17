import AppKit

/// Compact charcoal main window: custom title bar with the owl, EN/TR toggle, four quick-action cards with
/// their shortcut pickers, and settings (output folder, clipboard, frame rate, audio, Launch at Login).
/// Laid out by hand from the measured strings, so nothing is cut or overlaps in either language.
@MainActor
final class MainWindowController: NSObject, NSWindowDelegate {
    let window: NSWindow
    let root: FlippedView
    private weak var app: AppController?
    private let configSource: () -> AppConfig
    private let failedSource: () -> Set<HotkeyAction>
    private let recorder: HotkeyRecorder
    private var chips: [HotkeyAction: PillButton] = [:]

    private static let pad: CGFloat = 20
    private static let gap: CGFloat = 12
    private static let minWidth: CGFloat = 640

    init(app: AppController?, config: @escaping () -> AppConfig, failed: @escaping () -> Set<HotkeyAction>) {
        self.app = app
        configSource = config
        failedSource = failed
        recorder = HotkeyRecorder()
        root = FlippedView()
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: MainWindowController.minWidth, height: 600),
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
        refresh()
        window.center()
    }

    func show() {
        guard !AppEnv.headless else { return }
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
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

        // Header (traffic lights sit on the left of it).
        let logo = NSImageView(image: OwlLogo.image(points: 26))
        logo.frame = NSRect(x: 80, y: 13, width: 26, height: 26)
        let title = UIFactory.label("Owlshot", font: Theme.font(15, .bold))
        let version = UIFactory.label("v\(AppEnv.version)", font: Theme.font(11), color: Theme.textMuted)
        let languages = NSSegmentedControl(labels: ["EN", "TR"], trackingMode: .selectOne, target: self,
                                           action: #selector(languageChanged(_:)))
        languages.selectedSegment = Strings.lang == .tr ? 1 : 0
        languages.toolTip = L(.language)
        languages.sizeToFit()
        let headerNeed = logo.frame.maxX + 10 + title.frame.width + 8 + version.frame.width + 24 + languages.frame.width + pad

        // Cards: measure first.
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

        // Settings rows: measure first.
        let rows = makeRows(config)
        let rowsNeed = rows.map { $0.need }.max() ?? 0

        let hint = UIFactory.label(L(.shortcutsHint), font: Theme.font(11), color: Theme.textMuted)
        let reset = PillButton(title: L(.resetDefaults), fill: Theme.surface, titleColor: Theme.textDim,
                               target: self, action: #selector(resetDefaults))
        let footerNeed = pad + hint.frame.width + 16 + reset.frame.width + pad

        let width = ceil(max(MainWindowController.minWidth, headerNeed, pad * 2 + cardWidthNeed * 2 + gap,
                             pad * 2 + rowsNeed, footerNeed))
        let cardWidth = floor((width - pad * 2 - gap) / 2)

        // Header placement.
        title.setFrameOrigin(NSPoint(x: logo.frame.maxX + 10, y: 26 - title.frame.height / 2))
        version.setFrameOrigin(NSPoint(x: title.frame.maxX + 8, y: title.frame.maxY - version.frame.height - 1))
        languages.setFrameOrigin(NSPoint(x: width - pad - languages.frame.width, y: 26 - languages.frame.height / 2))
        for view in [logo, title, version, languages] as [NSView] { root.addSubview(view) }

        var y: CGFloat = 56
        y = addSectionTitle(L(.quickActions), y: y)
        let cardHeight: CGFloat = cardPad + 34 + 12 + PillButton.height + cardPad
        for (index, action) in HotkeyAction.allCases.enumerated() {
            let column = CGFloat(index % 2), row = CGFloat(index / 2)
            let frame = NSRect(x: pad + column * (cardWidth + gap), y: y + row * (cardHeight + gap), width: cardWidth, height: cardHeight)
            root.addSubview(makeCard(action, frame: frame, hotkey: config.hotkey(action), chipWidth: chipWidth,
                                     failed: failed.contains(action)))
        }
        y += cardHeight * 2 + gap + 22

        y = addSectionTitle(L(.settingsTitle), y: y)
        let box = RoundedBox(frame: NSRect(x: pad, y: y, width: width - pad * 2, height: 10), fill: Theme.surface, radius: 12)
        var rowY: CGFloat = 0
        for (index, row) in rows.enumerated() {
            if index > 0 {
                box.addSubview(RoundedBox(frame: NSRect(x: 16, y: rowY, width: box.frame.width - 32, height: 1),
                                          fill: Theme.border, stroke: nil, radius: 0))
                rowY += 1
            }
            let view = layoutRow(row, width: box.frame.width)
            view.setFrameOrigin(NSPoint(x: 0, y: rowY))
            box.addSubview(view)
            rowY += view.frame.height
        }
        box.setFrameSize(NSSize(width: box.frame.width, height: rowY))
        root.addSubview(box)
        y += rowY + 16

        hint.setFrameOrigin(NSPoint(x: pad, y: y + (PillButton.height - hint.frame.height) / 2))
        reset.setFrameOrigin(NSPoint(x: width - pad - reset.frame.width, y: y))
        root.addSubview(hint)
        root.addSubview(reset)
        y += PillButton.height + 18

        resizeKeepingTopLeft(to: NSSize(width: width, height: ceil(y)))
    }

    private func addSectionTitle(_ text: String, y: CGFloat) -> CGFloat {
        let label = UIFactory.label(text.uppercased(with: Strings.lang.locale), font: Theme.font(11, .semibold), color: Theme.textMuted)
        label.setFrameOrigin(NSPoint(x: MainWindowController.pad + 2, y: y))
        root.addSubview(label)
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
        let guide = PillButton(title: L(.guideOpen), fill: Theme.surfaceHi, titleColor: Theme.text,
                               target: self, action: #selector(openGuide))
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
            Row(title: L(.trayGuide), subtitle: L(.guideSub), subtitleMayTruncate: false, control: guide),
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

    @objc private func openGuide() {
        app?.showGuide()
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
