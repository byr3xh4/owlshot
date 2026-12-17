import Foundation

enum AppEnv {
    /// `--selftest`: nothing is shown or activated, the user's config is never written, the clipboard is never touched.
    static var headless = false

    static var version: String {
        (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "1.0.0"
    }
}

/// Persistent settings: `~/Library/Application Support/Owlshot/config.json`.
struct AppConfig: Codable, Equatable {
    var language: Lang
    var hotkeys: [String: Hotkey]      // keyed by HotkeyAction.rawValue
    var saveFolder: String
    var copyToClipboard: Bool
    var videoFPS: Int                  // 30 or 60
    var systemAudio: Bool
    var microphone: Bool
    var launchAtLogin: Bool
    var hasLaunchedBefore: Bool
    var checkUpdates: Bool             // one silent GitHub Releases check per launch

    static let supportedFPS = [30, 60]

    static var defaults: AppConfig {
        AppConfig(language: Lang.system,
                  hotkeys: defaultHotkeys,
                  saveFolder: defaultSaveFolder,
                  copyToClipboard: true,
                  videoFPS: 60,
                  systemAudio: true,
                  microphone: false,
                  launchAtLogin: false,
                  hasLaunchedBefore: false,
                  checkUpdates: true)
    }

    static var defaultHotkeys: [String: Hotkey] {
        Dictionary(uniqueKeysWithValues: HotkeyAction.allCases.map { ($0.rawValue, $0.defaultHotkey) })
    }

    static var defaultSaveFolder: String {
        let pictures = FileManager.default.urls(for: .picturesDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Pictures")
        return pictures.appendingPathComponent("Owlshot").path
    }

    func hotkey(_ action: HotkeyAction) -> Hotkey {
        hotkeys[action.rawValue] ?? action.defaultHotkey
    }

    var hotkeyMap: [HotkeyAction: Hotkey] {
        Dictionary(uniqueKeysWithValues: HotkeyAction.allCases.map { ($0, hotkey($0)) })
    }

    mutating func setHotkey(_ hotkey: Hotkey, for action: HotkeyAction) {
        hotkeys[action.rawValue] = hotkey
    }
}

extension AppConfig {
    /// Missing or invalid fields fall back to their defaults, so old or hand-edited files keep working.
    init(from decoder: Decoder) throws {
        let d = AppConfig.defaults
        let c = try decoder.container(keyedBy: CodingKeys.self)
        language = (try? c.decode(Lang.self, forKey: .language)) ?? d.language
        var keys = d.hotkeys
        if let stored = try? c.decode([String: Hotkey].self, forKey: .hotkeys) {
            for action in HotkeyAction.allCases {
                if let hotkey = stored[action.rawValue], hotkey.isValid { keys[action.rawValue] = hotkey }
            }
        }
        hotkeys = keys
        let folder = (try? c.decode(String.self, forKey: .saveFolder)) ?? ""
        saveFolder = folder.isEmpty ? d.saveFolder : folder
        copyToClipboard = (try? c.decode(Bool.self, forKey: .copyToClipboard)) ?? d.copyToClipboard
        let fps = (try? c.decode(Int.self, forKey: .videoFPS)) ?? d.videoFPS
        videoFPS = AppConfig.supportedFPS.contains(fps) ? fps : d.videoFPS
        systemAudio = (try? c.decode(Bool.self, forKey: .systemAudio)) ?? d.systemAudio
        microphone = (try? c.decode(Bool.self, forKey: .microphone)) ?? d.microphone
        launchAtLogin = (try? c.decode(Bool.self, forKey: .launchAtLogin)) ?? d.launchAtLogin
        hasLaunchedBefore = (try? c.decode(Bool.self, forKey: .hasLaunchedBefore)) ?? d.hasLaunchedBefore
        checkUpdates = (try? c.decode(Bool.self, forKey: .checkUpdates)) ?? d.checkUpdates
    }
}

@MainActor
final class ConfigStore {
    static let shared = ConfigStore(url: ConfigStore.defaultURL)

    static var defaultURL: URL {
        let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Library/Application Support")
        return support.appendingPathComponent("Owlshot", isDirectory: true).appendingPathComponent("config.json")
    }

    let url: URL
    private(set) var config = AppConfig.defaults

    init(url: URL) {
        self.url = url
    }

    /// Reads the file; a missing or unreadable file gives the defaults.
    func load() {
        guard let data = try? Data(contentsOf: url),
              let decoded = try? JSONDecoder().decode(AppConfig.self, from: data) else {
            config = AppConfig.defaults
            return
        }
        config = decoded
    }

    @discardableResult
    func save() -> Bool {
        do {
            try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            let encoder = JSONEncoder()
            encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
            try encoder.encode(config).write(to: url, options: .atomic)
            return true
        } catch {
            return false
        }
    }

    /// Changes the config and writes it.
    @discardableResult
    func update(_ change: (inout AppConfig) -> Void) -> Bool {
        change(&config)
        return save()
    }

    /// Replaces the in-memory config without writing (selftest).
    func replace(with config: AppConfig) {
        self.config = config
    }
}
