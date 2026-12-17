import AppKit

/// Menu bar item: template owl, "Owlshot" tooltip and the localized EN/TR menu.
@MainActor
final class TrayController: NSObject {
    enum Command {
        case action(HotkeyAction)
        case stopRecording
        case setLanguage(Lang)
        case openMain
        case checkUpdates
        case quit
    }

    private let item: NSStatusItem
    private let handler: (Command) -> Void
    private var hotkeys: [HotkeyAction: Hotkey] = [:]

    var isRecording = false {
        didSet {
            item.button?.contentTintColor = isRecording ? Theme.stop : nil
            rebuildMenu()
        }
    }

    init(hotkeys: [HotkeyAction: Hotkey], handler: @escaping (Command) -> Void) {
        self.handler = handler
        self.hotkeys = hotkeys
        item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        super.init()
        item.isVisible = !AppEnv.headless
        if let button = item.button {
            button.image = OwlLogo.menuBarImage()
            button.toolTip = "Owlshot"
            button.setAccessibilityLabel("Owlshot")
        }
        rebuildMenu()
    }

    var menu: NSMenu? { item.menu }

    func update(hotkeys: [HotkeyAction: Hotkey]) {
        self.hotkeys = hotkeys
        rebuildMenu()
    }

    func rebuildMenu() {
        let menu = NSMenu()
        menu.autoenablesItems = false
        for (index, action) in HotkeyAction.allCases.enumerated() {
            let recordingItem = action == .recordVideo && isRecording
            let entry = NSMenuItem(title: L(recordingItem ? .trayStopRecord : action.title),
                                   action: #selector(menuAction(_:)), keyEquivalent: "")
            entry.target = self
            entry.tag = recordingItem ? 10 : index + 1
            if !recordingItem, let key = hotkeys[action]?.menuKeyEquivalent {
                entry.keyEquivalent = key.key
                entry.keyEquivalentModifierMask = key.flags
            }
            if let image = UIFactory.symbol(recordingItem ? "stop.circle" : action.symbol, size: 13, color: .labelColor) {
                entry.image = image
            }
            menu.addItem(entry)
        }
        menu.addItem(.separator())

        let language = NSMenuItem(title: L(.trayLanguage), action: nil, keyEquivalent: "")
        let languages = NSMenu()
        for (lang, tag, title) in [(Lang.en, 20, S.langEnglish), (Lang.tr, 21, S.langTurkish)] {
            let entry = NSMenuItem(title: L(title), action: #selector(menuAction(_:)), keyEquivalent: "")
            entry.target = self
            entry.tag = tag
            entry.state = Strings.lang == lang ? .on : .off
            languages.addItem(entry)
        }
        language.submenu = languages
        menu.addItem(language)

        let open = NSMenuItem(title: L(.traySettings), action: #selector(menuAction(_:)), keyEquivalent: ",")
        open.target = self
        open.tag = 30
        menu.addItem(open)
        let updates = NSMenuItem(title: L(.updCheck), action: #selector(menuAction(_:)), keyEquivalent: "")
        updates.target = self
        updates.tag = 31
        menu.addItem(updates)
        menu.addItem(.separator())

        let quit = NSMenuItem(title: L(.trayExit), action: #selector(menuAction(_:)), keyEquivalent: "q")
        quit.target = self
        quit.tag = 40
        menu.addItem(quit)
        item.menu = menu
    }

    func remove() {
        NSStatusBar.system.removeStatusItem(item)
    }

    @objc private func menuAction(_ sender: NSMenuItem) {
        switch sender.tag {
        case 1...HotkeyAction.allCases.count: handler(.action(HotkeyAction.allCases[sender.tag - 1]))
        case 10: handler(.stopRecording)
        case 20: handler(.setLanguage(.en))
        case 21: handler(.setLanguage(.tr))
        case 30: handler(.openMain)
        case 31: handler(.checkUpdates)
        case 40: handler(.quit)
        default: break
        }
    }
}
