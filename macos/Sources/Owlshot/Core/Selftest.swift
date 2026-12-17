import AppKit
import AVFoundation
import Carbon.HIToolbox
import ScreenCaptureKit

/// `--selftest <core|ui|overlay|ocr|video|all>`: builds every module's controllers and windows offscreen
/// (never shown, activated or focused), checks EN and TR layouts for truncation and overlap, exercises the
/// logic, releases everything. Never writes the user's config or the clipboard and never triggers a permission prompt.
/// Exit code: 0 pass, 1 fail, 2 usage.
@MainActor
enum SelfTest {
    static let modules = ["core", "ui", "overlay", "ocr", "video"]

    static func run(_ target: String) -> Int32 {
        let selected = target == "all" ? modules : modules.filter { $0 == target }
        guard !selected.isEmpty else {
            print("usage: Owlshot --selftest <\(modules.joined(separator: "|"))|all>")
            return 2
        }
        AppEnv.headless = true
        _ = NSApplication.shared.setActivationPolicy(.prohibited)
        let savedLang = Strings.lang
        let report = Report()
        for module in selected {
            let started = Date()
            switch module {
            case "core": core(report)
            case "ui": ui(report)
            case "overlay": overlay(report)
            case "ocr": ocr(report)
            case "video": video(report)
            default: break
            }
            Strings.lang = savedLang
            print(String(format: "[%@] done in %.2f s", module, Date().timeIntervalSince(started)))
        }
        print(report.failed ? "selftest: FAIL" : "selftest: PASS")
        return report.failed ? 1 : 0
    }

    @MainActor
    final class Report {
        private(set) var failed = false

        func check(_ module: String, _ name: String, _ ok: Bool, _ detail: String = "") {
            print("[\(module)] \(name): \(ok ? "PASS" : "FAIL")" + (detail.isEmpty ? "" : " (\(detail))"))
            if !ok { failed = true }
        }

        func warn(_ module: String, _ name: String, _ detail: String) {
            print("[\(module)] \(name): WARN (\(detail))")
        }

        func audit(_ module: String, _ name: String, _ root: NSView) {
            let problems = LayoutAudit.problems(in: root, context: name)
            check(module, "\(name) layout", problems.isEmpty,
                  problems.isEmpty ? "no truncation or overlap" : problems.prefix(6).joined(separator: "; "))
        }
    }

    private static func tempDirectory() -> URL {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("owlshot-selftest-\(UUID().uuidString)", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    // MARK: Core

    private static func core(_ r: Report) {
        for check in OwlLogo.selfTest() { r.check("core", check.name, check.ok, check.detail) }

        var missing: [String] = []
        for id in S.allCases {
            let pair = id.pair
            if pair.en.trimmingCharacters(in: .whitespaces).isEmpty || pair.tr.trimmingCharacters(in: .whitespaces).isEmpty {
                missing.append("\(id)")
            }
        }
        let formatsMatch = [S.ocrCopiedFmt, .fpsFormat].allSatisfy { $0.pair.en.contains("%d") && $0.pair.tr.contains("%d") }
        r.check("core", "localization EN/TR", missing.isEmpty && formatsMatch,
                missing.isEmpty ? "\(S.allCases.count) strings, format strings match" : "empty: " + missing.joined(separator: ", "))

        let dir = tempDirectory()
        let store = ConfigStore(url: dir.appendingPathComponent("config.json"))
        var config = AppConfig.defaults
        config.language = .tr
        config.videoFPS = 30
        config.microphone = true
        config.saveFolder = dir.path
        config.setHotkey(Hotkey(keyCode: UInt32(kVK_F5), modifiers: 0), for: .ocrEditor)
        store.replace(with: config)
        let saved = store.save()
        let reread = ConfigStore(url: store.url)
        reread.load()
        r.check("core", "config JSON round-trip", saved && reread.config == config, "temp file, user config untouched")
        try? Data(#"{"language":"tr","videoFPS":45,"saveFolder":""}"#.utf8).write(to: store.url)
        reread.load()
        r.check("core", "config fallback for missing/invalid fields",
                reread.config.language == .tr && reread.config.videoFPS == 60 && reread.config.hotkeys == AppConfig.defaultHotkeys
                    && reread.config.saveFolder == AppConfig.defaultSaveFolder)
        try? FileManager.default.removeItem(at: dir)

        let defaults = HotkeyAction.allCases.map { $0.defaultHotkey }
        r.check("core", "default hotkeys valid and unique", defaults.allSatisfy { $0.isValid } && Set(defaults).count == defaults.count,
                defaults.map { $0.display }.joined(separator: " "))
        for action in HotkeyAction.allCases {
            let hotkey = action.defaultHotkey
            if HotkeyCenter.isReservedBySystem(hotkey) {
                r.warn("core", "hotkey \(action.rawValue)", "\(hotkey.display) is reserved by macOS on this Mac")
            } else if HotkeyCenter.canRegister(hotkey) {
                r.check("core", "hotkey \(action.rawValue)", true, "\(hotkey.display) registers")
            } else {
                r.warn("core", "hotkey \(action.rawValue)", "\(hotkey.display) is taken (another Owlshot running?)")
            }
        }
        let parsed = keyEvent(keyCode: UInt16(kVK_ANSI_4), flags: [.control, .shift]).flatMap { Hotkey(event: $0) }
        let plain = keyEvent(keyCode: UInt16(kVK_ANSI_4), flags: []).flatMap { Hotkey(event: $0) }
        r.check("core", "six shortcuts in Windows order", HotkeyAction.allCases.map { $0.rawValue }
                    == ["captureRegion", "recordVideo", "pin", "colorPicker", "ocrQuick", "ocrEditor"]
                    && Set(HotkeyAction.cardOrder) == Set(HotkeyAction.allCases) && HotkeyAction.cardOrder.count == 6,
                "capture, record, pin, color picker, quick OCR, OCR editor")
        r.check("core", "hotkey capture from key events", parsed == HotkeyAction.captureRegion.defaultHotkey && plain == nil,
                "⌃⇧4 accepted, plain 4 refused")

        for lang in Lang.allCases {
            Strings.lang = lang
            let tray = TrayController(hotkeys: AppConfig.defaults.hotkeyMap) { _ in }
            let titles = tray.menu?.items.filter { !$0.isSeparatorItem }.map { $0.title } ?? []
            tray.remove()
            r.check("core", "menu bar menu \(lang.rawValue)", titles.count == HotkeyAction.allCases.count + 3 && !titles.contains(""), titles.joined(separator: " | "))
            let toast = Toast.makeContent(title: L(.toastHotkeyFailTitle),
                                          text: L(.toastHotkeyFailText) + L(.screenshot) + " (⌃⇧4)", accent: Theme.stop)
            r.audit("core", "toast \(lang.rawValue)", toast)
        }
        Toast.shared.show("selftest")
        r.check("core", "toast stays hidden in selftest", Toast.shared.lastMessage?.title == "selftest")
        r.check("core", "single instance check skipped in selftest", SingleInstance.otherInstance() == nil)
        r.check("core", "launch at login status readable", true, Autostart.statusDescription)
        r.check("core", "screen recording permission", true, ScreenCapture.hasPermission ? "granted" : "not granted (not requested)")
    }

    private static func keyEvent(keyCode: UInt16, flags: NSEvent.ModifierFlags) -> NSEvent? {
        NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: flags, timestamp: 0, windowNumber: 0, context: nil,
                         characters: "4", charactersIgnoringModifiers: "4", isARepeat: false, keyCode: keyCode)
    }

    // MARK: UI

    private static func ui(_ r: Report) {
        for lang in Lang.allCases {
            Strings.lang = lang
            let normal = MainWindowController(app: nil, config: { AppConfig.defaults }, failed: { [] })
            r.audit("ui", "main window \(lang.rawValue)", normal.root)
            let size = normal.root.frame.size
            r.check("ui", "main window \(lang.rawValue) compact", size.width <= 1000 && size.height <= 860,
                    "\(Int(size.width)) × \(Int(size.height)) pt")
            r.check("ui", "main window \(lang.rawValue) offscreen", !normal.window.isVisible)

            var long = AppConfig.defaults
            long.saveFolder = "/Volumes/Archive/Very Long Folder Name/Screenshots and Recordings/Owlshot Captures 2026"
            for action in HotkeyAction.allCases {
                long.setHotkey(Hotkey(keyCode: UInt32(kVK_F12), modifiers: Hotkey.modifierMask), for: action)
            }
            let stressed = MainWindowController(app: nil, config: { long }, failed: { Set(HotkeyAction.allCases) })
            r.audit("ui", "main window \(lang.rawValue) long values + failed shortcuts", stressed.root)
            stressed.window.close()

            r.check("ui", "main window \(lang.rawValue) sidebar tabs", MainWindowController.Page.allCases.map { L($0.title) }
                        == [L(.navCapture), L(.navShortcuts), L(.navVideo), L(.navSettings)],
                    MainWindowController.Page.allCases.map { L($0.title) }.joined(separator: " | "))
            let cards = normal.pageView.subviews.compactMap { $0 as? ActionCard }
            let columns = Set(cards.map { Int($0.frame.minX) }).count, rows = Set(cards.map { Int($0.frame.minY) }).count
            r.check("ui", "main window \(lang.rawValue) capture grid", cards.count == 6 && columns == 3 && rows == 2,
                    "\(cards.count) cards, \(columns) × \(rows)")
            r.check("ui", "main window \(lang.rawValue) shortcut pickers", normal.shortcutCount == HotkeyAction.allCases.count,
                    "\(normal.shortcutCount) pickers")
            for page in MainWindowController.Page.allCases {
                normal.select(page)
                r.audit("ui", "main window \(lang.rawValue) page \(page)", normal.root)
                r.audit("ui", "main window \(lang.rawValue) page \(page) content", normal.pageView)
            }
            normal.window.close()
        }
    }

    // MARK: Overlay

    private static func overlay(_ r: Report) {
        let marker = NSColor(hex: 0x3CD094)
        guard let image = makeImage(width: 2560, height: 1600, draw: { ctx in
            ctx.setFillColor(NSColor(hex: 0x30343C).cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 2560, height: 1600))
            ctx.setFillColor(marker.cgColor)
            ctx.fill(CGRect(x: 200, y: 1600 - 100 - 40, width: 40, height: 40))   // pixels (200...240, 100...140) top-down
        }) else {
            r.check("overlay", "synthetic capture", false)
            return
        }
        let frame = CGRect(x: 0, y: 0, width: 1280, height: 800)
        let controller = OverlayController()
        controller.settings = OverlaySettings(saveFolder: tempDirectory().path, copyOnSave: false)
        for lang in Lang.allCases {
            Strings.lang = lang
            for (mode, name) in [(OverlayMode.capture, "capture"), (OverlayMode.ocr, "ocr"), (OverlayMode.video, "video"),
                                 (OverlayMode.pin, "pin"), (OverlayMode.colorPicker, "color picker")] {
                let view = controller.makeTestPanel(image: image, frame: frame, mode: mode).overlay
                view.testSetMouse(CGPoint(x: 640, y: 400))
                r.audit("overlay", "\(name) hint \(lang.rawValue)", view)
                view.testSelect(CGRect(x: 100, y: 50, width: 600, height: 400))
                if mode == .capture {
                    view.testOpenEmoji()
                    r.check("overlay", "emoji popover \(lang.rawValue)", (view.emojiPopover?.buttonCount ?? 0) == Theme.stampEmojis.count + 1,
                            "\(view.emojiPopover?.buttonCount ?? 0) buttons")
                    r.audit("overlay", "\(name) emoji popover \(lang.rawValue)", view)
                    view.testOpenColors()
                    r.check("overlay", "color popover \(lang.rawValue)",
                            view.emojiPopover == nil && (view.colorPopover?.buttonCount ?? 0) == Theme.annotationColors.count + 1 + Theme.strokeWidths.count,
                            "\(Theme.annotationColors.count) colors + custom + \(Theme.strokeWidths.count) widths")
                }
                r.audit("overlay", "\(name) dock \(lang.rawValue)", view)
                if mode == .ocr || mode == .colorPicker {
                    r.check("overlay", "\(name) has no dock \(lang.rawValue)", view.dock == nil && view.hint != nil)
                } else {
                    let inside = view.dock.map { view.bounds.contains($0.frame) } ?? false
                    r.check("overlay", "\(name) dock on screen \(lang.rawValue)", inside, view.dock.map { "\($0.frame)" } ?? "no dock")
                }
                controller.close()
            }
        }

        let pinView = controller.makeTestPanel(image: image, frame: frame, mode: .pin).overlay
        let pickerView = controller.makeTestPanel(image: image, frame: frame, mode: .colorPicker).overlay
        let picked = pickerView.colorAt(CGPoint(x: 105, y: 55))?.hexString ?? "none"
        r.check("overlay", "pin and color picker modes", pinView.annotates && !pickerView.annotates && picked == "#3CD094",
                "pin annotates, picker samples \(picked)")
        controller.close()

        let view = controller.makeTestPanel(image: image, frame: frame, mode: .capture).overlay
        r.check("overlay", "retina scale", view.scale == 2, "\(view.scale) px/pt")
        let sampled = view.colorAt(CGPoint(x: 105, y: 55))?.hexString ?? "none"
        r.check("overlay", "color picker sampling", sampled == "#3CD094", sampled)
        view.testSelect(CGRect(x: 100, y: 50, width: 600, height: 400))
        let red = Theme.annotationColors[0]
        view.testAdd(Annotation(tool: .rect, color: red, width: 4, points: [CGPoint(x: 150, y: 100), CGPoint(x: 300, y: 200)]))
        view.testAdd(Annotation(tool: .arrow, color: red, width: 4, points: [CGPoint(x: 400, y: 300), CGPoint(x: 500, y: 200)]))
        view.testAdd(Annotation(tool: .pen, color: red, width: 4, points: [CGPoint(x: 420, y: 120), CGPoint(x: 460, y: 160), CGPoint(x: 500, y: 130)]))
        view.testAdd(Annotation(tool: .highlighter, color: Theme.annotationColors[1], width: 4,
                                points: [CGPoint(x: 150, y: 350), CGPoint(x: 350, y: 350)]))
        view.testAdd(Annotation(tool: .text, color: .white, width: 4, points: [CGPoint(x: 150, y: 250)], text: "Owlshot İğ"))
        let stamp = Annotation(tool: .stamp, color: red, width: 4, points: [CGPoint(x: 600, y: 380)], text: Theme.stampEmojis[0])
        r.check("overlay", "emoji stamp", stamp.isMeaningful && stamp.bounds.width > 20 && abs(stamp.bounds.midX - 600) < 1,
                "\(stamp.bounds)")
        view.testAdd(stamp)
        if let composed = view.composedImage() {
            r.check("overlay", "export at native resolution", composed.width == 1200 && composed.height == 800,
                    "\(composed.width) × \(composed.height) px")
            // Left edge of the rectangle: view (150, 150) → selection-local pixel (100, 200).
            let edge = PixelSampler.color(in: composed, x: 100, y: 200)?.hexString ?? "none"
            r.check("overlay", "annotations baked into export", edge == red.hexString, "rect edge \(edge)")
            let pin = PinWindow.create(image: composed, frame: CGRect(x: 100, y: 100, width: 600, height: 400),
                                       saveFolder: controller.settings.saveFolder)
            let menuItems = pin.contextMenu().items.filter { !$0.isSeparatorItem }.count
            r.check("overlay", "pin window", PinWindow.count == 1 && !pin.isVisible && pin.level == .floating && menuItems == 5,
                    "floating, hidden in selftest, \(menuItems) menu items")
            PinWindow.closeAll()
            r.check("overlay", "pin windows released", PinWindow.count == 0)
        } else {
            r.check("overlay", "export at native resolution", false, "no image")
        }
        controller.close()
        r.check("overlay", "overlay windows released", controller.panels.isEmpty)
        try? FileManager.default.removeItem(atPath: controller.settings.saveFolder)
    }

    // MARK: OCR

    private static func ocr(_ r: Report) {
        let supported = OcrEngine.supportedLanguages()
        r.check("ocr", "Vision recognition languages", !supported.isEmpty, supported.prefix(10).joined(separator: ", "))
        if supported.contains("tr-TR") {
            r.check("ocr", "Turkish recognition", true, "tr-TR + en-US")
        } else {
            r.warn("ocr", "Turkish recognition", "tr-TR not offered by Vision on this macOS, en-US is used")
        }
        if let image = makeImage(width: 900, height: 200, draw: { ctx in
            ctx.setFillColor(NSColor.white.cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 900, height: 200))
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)
            ("OWLSHOT 2026" as NSString).draw(at: NSPoint(x: 40, y: 50),
                                              withAttributes: [.font: NSFont.systemFont(ofSize: 80, weight: .bold),
                                                               .foregroundColor: NSColor.black])
            NSGraphicsContext.restoreGraphicsState()
        }) {
            let output = OcrEngine.recognizeSync(image)
            let text = output.text.uppercased()
            r.check("ocr", "recognize rendered text", !output.failed && text.contains("OWLSHOT") && text.contains("2026"),
                    "\"\(output.text)\" [\(output.languages.joined(separator: ","))]")
        } else {
            r.check("ocr", "recognize rendered text", false, "no image")
        }

        r.check("ocr", "join lines", OcrText.joinLines("exam-\nple line\nnext\n\npara") == "example line next\n\npara")
        r.check("ocr", "clean spaces", OcrText.cleanSpaces("  a   b \n\n\n c\t\td  ") == "a b\n\nc d")
        r.check("ocr", "Turkish case mapping", OcrText.upper("istanbul ılık", .tr) == "İSTANBUL ILIK"
                    && OcrText.lower("İSTANBUL", .tr) == "istanbul")

        for lang in Lang.allCases {
            Strings.lang = lang
            let editor = OcrEditorWindow(text: "Owlshot\nİğne ışık", saveFolder: NSTemporaryDirectory())
            r.audit("ocr", "editor \(lang.rawValue)", editor.root)
            r.check("ocr", "editor \(lang.rawValue) offscreen", !editor.window.isVisible)
            editor.close()
        }
    }

    // MARK: Video

    private static func video(_ r: Report) {
        let dir = tempDirectory()
        let url = dir.appendingPathComponent("selftest.mp4")
        let encoder = VideoRecorder.encoderSelfTest(to: url)
        r.check("video", "H.264 MP4 + AAC encoders", encoder.ok, encoder.detail)

        if ScreenCapture.hasPermission {
            let done = DispatchSemaphore(value: 0)
            let box = CountBox()
            SCShareableContent.getExcludingDesktopWindows(false, onScreenWindowsOnly: true) { content, _ in
                box.value = content?.displays.count ?? -1
                done.signal()
            }
            let finished = done.wait(timeout: .now() + 5) == .success
            r.check("video", "ScreenCaptureKit displays", finished && box.value > 0, "\(box.value) display(s)")
        } else {
            r.warn("video", "ScreenCaptureKit", "no Screen Recording permission, stream not opened (no prompt in selftest)")
        }
        let mic: String
        switch AVCaptureDevice.authorizationStatus(for: .audio) {
        case .authorized: mic = "authorized"
        case .denied: mic = "denied"
        case .restricted: mic = "restricted"
        case .notDetermined: mic = "not determined (not requested)"
        @unknown default: mic = "unknown"
        }
        r.check("video", "microphone permission readable", true, mic)
        r.check("video", "timer format", RecordingPill.format(65) == "01:05" && RecordingPill.format(3725) == "1:02:05")

        for lang in Lang.allCases {
            Strings.lang = lang
            let pill = RecordingPill(area: CGRect(x: 200, y: 200, width: 800, height: 450), screenFrame: CGRect(x: 0, y: 0, width: 1440, height: 900))
            pill.show()
            r.audit("video", "recording pill \(lang.rawValue)", pill.root)
            r.check("video", "recording pill \(lang.rawValue) hidden from capture", pill.panel.sharingType == .none && !pill.panel.isVisible)
            pill.close()
            let frame = RecordingFrame(area: CGRect(x: 200, y: 200, width: 800, height: 450))
            frame.show()
            r.check("video", "recording frame \(lang.rawValue) hidden from capture", frame.window.sharingType == .none)
            frame.close()
            if encoder.ok {
                let preview = VideoPreviewWindow(url: url, videoSize: CGSize(width: 320, height: 180))
                r.audit("video", "preview window \(lang.rawValue)", preview.root)
                preview.close()
            }
        }
        try? FileManager.default.removeItem(at: dir)
    }

    private final class CountBox: @unchecked Sendable {
        var value = 0
    }

    // MARK: Helpers

    private static func makeImage(width: Int, height: Int, draw: (CGContext) -> Void) -> CGImage? {
        guard let space = CGColorSpace(name: CGColorSpace.sRGB),
              let ctx = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        draw(ctx)
        return ctx.makeImage()
    }
}
