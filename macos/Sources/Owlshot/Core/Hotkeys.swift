import AppKit
import Carbon.HIToolbox

/// A global shortcut: Carbon virtual key code + Carbon modifier mask.
struct Hotkey: Codable, Equatable, Hashable {
    var keyCode: UInt32
    var modifiers: UInt32

    static let command = UInt32(cmdKey)
    static let shift = UInt32(shiftKey)
    static let option = UInt32(optionKey)
    static let control = UInt32(controlKey)
    static let modifierMask = command | shift | option | control

    init(keyCode: UInt32, modifiers: UInt32) {
        self.keyCode = keyCode
        self.modifiers = modifiers & Hotkey.modifierMask
    }

    /// Shortcut from a key press; nil for keys without a name, or a plain key without ⌘/⌃/⌥ (function keys excepted).
    init?(event: NSEvent) {
        self.init(keyCode: UInt32(event.keyCode), modifiers: Hotkey.carbonModifiers(event.modifierFlags))
        guard isValid else { return nil }
    }

    var isValid: Bool {
        guard Hotkey.keyNames[Int(keyCode)] != nil else { return false }
        let strong = modifiers & (Hotkey.command | Hotkey.option | Hotkey.control) != 0
        return strong || Hotkey.functionKeys.contains(Int(keyCode))
    }

    /// "⌃⇧4" (Apple's modifier order).
    var display: String {
        Hotkey.modifierSymbols(modifiers) + (Hotkey.keyNames[Int(keyCode)] ?? "?")
    }

    /// Key equivalent for an `NSMenuItem`, when the key is a single printable character.
    var menuKeyEquivalent: (key: String, flags: NSEvent.ModifierFlags)? {
        guard let name = Hotkey.keyNames[Int(keyCode)], name.count == 1 else { return nil }
        var flags: NSEvent.ModifierFlags = []
        if modifiers & Hotkey.command != 0 { flags.insert(.command) }
        if modifiers & Hotkey.shift != 0 { flags.insert(.shift) }
        if modifiers & Hotkey.option != 0 { flags.insert(.option) }
        if modifiers & Hotkey.control != 0 { flags.insert(.control) }
        return (name.lowercased(), flags)
    }

    static func modifierSymbols(_ mods: UInt32) -> String {
        var s = ""
        if mods & control != 0 { s += "⌃" }
        if mods & option != 0 { s += "⌥" }
        if mods & shift != 0 { s += "⇧" }
        if mods & command != 0 { s += "⌘" }
        return s
    }

    static func carbonModifiers(_ flags: NSEvent.ModifierFlags) -> UInt32 {
        var m: UInt32 = 0
        if flags.contains(.command) { m |= command }
        if flags.contains(.shift) { m |= shift }
        if flags.contains(.option) { m |= option }
        if flags.contains(.control) { m |= control }
        return m
    }

    static let functionKeys: Set<Int> = [
        kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6, kVK_F7, kVK_F8, kVK_F9, kVK_F10,
        kVK_F11, kVK_F12, kVK_F13, kVK_F14, kVK_F15, kVK_F16, kVK_F17, kVK_F18, kVK_F19,
    ]

    /// Names of the keys a shortcut may use (ANSI positions).
    static let keyNames: [Int: String] = [
        kVK_ANSI_A: "A", kVK_ANSI_B: "B", kVK_ANSI_C: "C", kVK_ANSI_D: "D", kVK_ANSI_E: "E", kVK_ANSI_F: "F",
        kVK_ANSI_G: "G", kVK_ANSI_H: "H", kVK_ANSI_I: "I", kVK_ANSI_J: "J", kVK_ANSI_K: "K", kVK_ANSI_L: "L",
        kVK_ANSI_M: "M", kVK_ANSI_N: "N", kVK_ANSI_O: "O", kVK_ANSI_P: "P", kVK_ANSI_Q: "Q", kVK_ANSI_R: "R",
        kVK_ANSI_S: "S", kVK_ANSI_T: "T", kVK_ANSI_U: "U", kVK_ANSI_V: "V", kVK_ANSI_W: "W", kVK_ANSI_X: "X",
        kVK_ANSI_Y: "Y", kVK_ANSI_Z: "Z",
        kVK_ANSI_0: "0", kVK_ANSI_1: "1", kVK_ANSI_2: "2", kVK_ANSI_3: "3", kVK_ANSI_4: "4",
        kVK_ANSI_5: "5", kVK_ANSI_6: "6", kVK_ANSI_7: "7", kVK_ANSI_8: "8", kVK_ANSI_9: "9",
        kVK_ANSI_Minus: "-", kVK_ANSI_Equal: "=", kVK_ANSI_LeftBracket: "[", kVK_ANSI_RightBracket: "]",
        kVK_ANSI_Semicolon: ";", kVK_ANSI_Quote: "'", kVK_ANSI_Comma: ",", kVK_ANSI_Period: ".",
        kVK_ANSI_Slash: "/", kVK_ANSI_Backslash: "\\", kVK_ANSI_Grave: "`",
        kVK_Space: "Space", kVK_Return: "↩", kVK_Tab: "⇥", kVK_Delete: "⌫", kVK_ForwardDelete: "⌦",
        kVK_Home: "↖", kVK_End: "↘", kVK_PageUp: "⇞", kVK_PageDown: "⇟",
        kVK_LeftArrow: "←", kVK_RightArrow: "→", kVK_UpArrow: "↑", kVK_DownArrow: "↓",
        kVK_F1: "F1", kVK_F2: "F2", kVK_F3: "F3", kVK_F4: "F4", kVK_F5: "F5", kVK_F6: "F6", kVK_F7: "F7",
        kVK_F8: "F8", kVK_F9: "F9", kVK_F10: "F10", kVK_F11: "F11", kVK_F12: "F12", kVK_F13: "F13",
        kVK_F14: "F14", kVK_F15: "F15", kVK_F16: "F16", kVK_F17: "F17", kVK_F18: "F18", kVK_F19: "F19",
    ]
}

/// The six global shortcuts, in the Windows `HotkeyId` order (Capture, Record, Pin, Color Picker, Quick OCR, OCR Editor).
enum HotkeyAction: String, Codable, CaseIterable {
    case captureRegion, recordVideo, pin, colorPicker, ocrQuick, ocrEditor

    /// Capture page card order (Windows `PageCapture`): 3 × 2 grid.
    static let cardOrder: [HotkeyAction] = [.captureRegion, .recordVideo, .ocrQuick, .ocrEditor, .pin, .colorPicker]

    var defaultHotkey: Hotkey {
        let ctrlShift = Hotkey.control | Hotkey.shift
        switch self {
        case .captureRegion: return Hotkey(keyCode: UInt32(kVK_ANSI_4), modifiers: ctrlShift)
        case .recordVideo: return Hotkey(keyCode: UInt32(kVK_ANSI_R), modifiers: ctrlShift)
        case .pin: return Hotkey(keyCode: UInt32(kVK_ANSI_P), modifiers: ctrlShift)
        case .colorPicker: return Hotkey(keyCode: UInt32(kVK_ANSI_C), modifiers: ctrlShift)
        case .ocrQuick: return Hotkey(keyCode: UInt32(kVK_ANSI_T), modifiers: ctrlShift)
        case .ocrEditor: return Hotkey(keyCode: UInt32(kVK_ANSI_E), modifiers: ctrlShift)
        }
    }

    /// Shortcut list / menu label (Windows `ShortcutRows`).
    var title: S {
        switch self {
        case .captureRegion: return .screenshot
        case .recordVideo: return .screenVideo
        case .pin: return .pinToScreen
        case .colorPicker: return .colorPicker
        case .ocrQuick: return .ocrQuick
        case .ocrEditor: return .ocrEditor
        }
    }

    /// Capture page card title (Windows `PageCapture`).
    var cardTitle: S {
        switch self {
        case .captureRegion: return .captureImage
        case .recordVideo: return .recordVideo
        case .pin: return .pinToScreen
        case .colorPicker: return .colorPicker
        case .ocrQuick: return .ocrQuick
        case .ocrEditor: return .ocrEditor
        }
    }

    var subtitle: S {
        switch self {
        case .captureRegion: return .captureImageSub
        case .recordVideo: return .recordVideoSub
        case .pin: return .pinSub
        case .colorPicker: return .colorPickerSub
        case .ocrQuick: return .ocrQuickSub
        case .ocrEditor: return .ocrEditorSub
        }
    }

    var symbol: String {
        switch self {
        case .captureRegion: return "camera"
        case .recordVideo: return "video"
        case .pin: return "pin"
        case .colorPicker: return "eyedropper"
        case .ocrQuick: return "text.viewfinder"
        case .ocrEditor: return "doc.text.magnifyingglass"
        }
    }
}

/// Carbon `RegisterEventHotKey` shortcuts, delivered on the main thread.
@MainActor
final class HotkeyCenter {
    static let shared = HotkeyCenter()

    var onHotkey: ((HotkeyAction) -> Void)?
    private var registered: [UInt32: (ref: EventHotKeyRef, action: HotkeyAction)] = [:]
    private var handler: EventHandlerRef?

    /// Registers every valid shortcut. Returns the actions that could not be bound: duplicates, combos
    /// macOS reserves (System Settings › Keyboard Shortcuts) and combos `RegisterEventHotKey` refuses.
    @discardableResult
    func install(_ hotkeys: [HotkeyAction: Hotkey]) -> [HotkeyAction] {
        uninstall()
        installHandlerIfNeeded()
        var failed: [HotkeyAction] = []
        var seen = Set<Hotkey>()
        for (index, action) in HotkeyAction.allCases.enumerated() {
            guard let hotkey = hotkeys[action], hotkey.isValid else { continue }
            guard seen.insert(hotkey).inserted, !HotkeyCenter.isReservedBySystem(hotkey) else {
                failed.append(action)
                continue
            }
            let id = UInt32(index + 1)
            if let ref = HotkeyCenter.register(hotkey, id: id) {
                registered[id] = (ref, action)
            } else {
                failed.append(action)
            }
        }
        return failed
    }

    func uninstall() {
        for entry in registered.values { _ = UnregisterEventHotKey(entry.ref) }
        registered.removeAll()
    }

    var isInstalled: Bool { !registered.isEmpty }

    fileprivate func fire(_ id: UInt32) {
        guard let action = registered[id]?.action else { return }
        onHotkey?(action)
    }

    private func installHandlerIfNeeded() {
        guard handler == nil else { return }
        var spec = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
        _ = InstallEventHandler(GetApplicationEventTarget(), owlHotkeyHandler, 1, &spec, nil, &handler)
    }

    private static func register(_ hotkey: Hotkey, id: UInt32) -> EventHotKeyRef? {
        var ref: EventHotKeyRef?
        let hotkeyID = EventHotKeyID(signature: owlHotkeySignature, id: id)
        let status = RegisterEventHotKey(hotkey.keyCode, hotkey.modifiers, hotkeyID, GetApplicationEventTarget(), 0, &ref)
        return status == OSStatus(noErr) ? ref : nil
    }

    /// Registers and immediately releases `hotkey` (selftest).
    static func canRegister(_ hotkey: Hotkey) -> Bool {
        guard let ref = register(hotkey, id: 99) else { return false }
        _ = UnregisterEventHotKey(ref)
        return true
    }

    /// True when an enabled macOS symbolic hotkey (screenshots, Spotlight, Mission Control...) uses `hotkey`.
    static func isReservedBySystem(_ hotkey: Hotkey) -> Bool {
        var array: Unmanaged<CFArray>?
        guard CopySymbolicHotKeys(&array) == OSStatus(noErr),
              let list = array?.takeRetainedValue() as? [[String: Any]] else { return false }
        for entry in list {
            guard (entry[kHISymbolicHotKeyEnabled as String] as? Bool) ?? false,
                  let code = entry[kHISymbolicHotKeyCode as String] as? Int,
                  let mods = entry[kHISymbolicHotKeyModifiers as String] as? Int else { continue }
            // Carbon masks are below 0x10000; NSEvent-style flags (0x100000 = ⌘...) are converted.
            let carbon = mods >= 0x10000
                ? carbonModifiers(NSEvent.ModifierFlags(rawValue: UInt(mods)))
                : UInt32(mods) & Hotkey.modifierMask
            if UInt32(code) == hotkey.keyCode && carbon == hotkey.modifiers { return true }
        }
        return false
    }

    private static func carbonModifiers(_ flags: NSEvent.ModifierFlags) -> UInt32 {
        Hotkey.carbonModifiers(flags)
    }
}

private let owlHotkeySignature: OSType = 0x4F57_4C53   // 'OWLS'

/// Carbon callback: runs on the main thread (application event target).
private func owlHotkeyHandler(_ next: EventHandlerCallRef?, _ event: EventRef?, _ userData: UnsafeMutableRawPointer?) -> OSStatus {
    guard let event else { return OSStatus(eventNotHandledErr) }
    var hotkeyID = EventHotKeyID()
    let status = GetEventParameter(event, EventParamName(kEventParamDirectObject), EventParamType(typeEventHotKeyID),
                                   nil, MemoryLayout<EventHotKeyID>.size, nil, &hotkeyID)
    guard status == OSStatus(noErr), hotkeyID.signature == owlHotkeySignature else { return OSStatus(eventNotHandledErr) }
    let id = hotkeyID.id
    MainActor.assumeIsolated {
        HotkeyCenter.shared.fire(id)
    }
    return OSStatus(noErr)
}

/// Captures the next shortcut typed while a hotkey chip is armed (Esc cancels).
@MainActor
final class HotkeyRecorder {
    private var monitor: Any?
    private var completion: ((Hotkey?) -> Void)?
    /// Live modifier preview ("⌃⇧…") while keys are held.
    var onPreview: ((String) -> Void)?

    var isRecording: Bool { monitor != nil }

    func begin(_ completion: @escaping (Hotkey?) -> Void) {
        cancel()
        self.completion = completion
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .flagsChanged]) { [weak self] event in
            let consumed = MainActor.assumeIsolated { self?.handle(event) ?? false }
            return consumed ? nil : event
        }
    }

    func cancel() {
        finish(nil, notify: false)
    }

    private func handle(_ event: NSEvent) -> Bool {
        if event.type == .flagsChanged {
            onPreview?(Hotkey.modifierSymbols(Hotkey.carbonModifiers(event.modifierFlags)) + "…")
            return false
        }
        if Int(event.keyCode) == kVK_Escape {
            finish(nil, notify: true)
        } else if let hotkey = Hotkey(event: event) {
            finish(hotkey, notify: true)
        } else {
            NSSound.beep()
        }
        return true
    }

    private func finish(_ hotkey: Hotkey?, notify: Bool) {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        let done = completion
        completion = nil
        if notify { done?(hotkey) }
    }
}
