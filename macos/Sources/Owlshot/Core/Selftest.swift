import AppKit
import ImageIO
import UniformTypeIdentifiers
import AVFoundation
import Carbon.HIToolbox
import ScreenCaptureKit

/// `--selftest <core|ui|overlay|ocr|video|all>`: builds every module's controllers and windows offscreen
/// (never shown, activated or focused), checks EN and TR layouts for truncation and overlap, exercises the
/// logic, releases everything. Never writes the user's config or the clipboard and never triggers a permission prompt.
/// Exit code: 0 pass, 1 fail, 2 usage.
@MainActor
enum SelfTest {
    static let modules = ["core", "ui", "overlay", "ocr", "video", "update"]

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
            case "update": update(report)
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
        config.checkUpdates = false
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
            r.check("core", "menu bar menu \(lang.rawValue)", titles.count == HotkeyAction.allCases.count + 4 && !titles.contains(""), titles.joined(separator: " | "))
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

    // MARK: Update

    private static func update(_ r: Report) {
        let cases: [(String, String, Int)] = [
            ("1.0.0", "1.0.0", 0), ("v1.0.0", "1.0", 0), ("v1.2.0", "1.10.0", -1), ("1.0.10", "1.0.9", 1),
            ("v2", "1.9.9", 1), ("V1.0.1-beta", "1.0.0", 1), ("1.0.0.1", "1.0.0", 1), ("0.9", "1.0.0", -1),
        ]
        let wrong = cases.filter { UpdateLogic.compare($0.0, $0.1).signum() != $0.2 }.map { "\($0.0) vs \($0.1)" }
        r.check("update", "version comparison", wrong.isEmpty, wrong.isEmpty ? "v prefix, 2-4 parts, 1.10 > 1.2, suffixes" : wrong.joined(separator: ", "))
        r.check("update", "current version parses", UpdateLogic.parseVersion(AppEnv.version) != nil
                    && UpdateLogic.parseVersion("latest") == nil && UpdateLogic.parseVersion("") == nil, AppEnv.version)

        let json = """
        {
          "url": "https://api.github.com/repos/byr3xh4/owlshot/releases/1",
          "author": { "login": "byr3xh4", "id": 1 },
          "tag_name": "v9.8.7", "name": "Owlshot v9.8.7", "draft": false,
          "assets": [
            { "name": "Owlshot.exe", "size": 111,
              "browser_download_url": "https://github.com/byr3xh4/owlshot/releases/download/v9.8.7/Owlshot.exe" },
            { "name": "Owlshot-macOS.zip", "label": null, "uploader": { "login": "x" }, "size": 523776,
              "digest": "sha256:BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
              "browser_download_url": "https://github.com/byr3xh4/owlshot/releases/download/v9.8.7/Owlshot-macOS.zip" }
          ],
          "body": "## What\\u2019s new\\r\\n- \\"Quoted\\" \\u00c7\\u0131kt\\u0131 \\ud83e\\udd89\\r\\n"
        }
        """
        let release = UpdateLogic.parseRelease(Data(json.utf8))
        r.check("update", "release JSON: tag -> version", release?.tag == "v9.8.7" && release?.version == "9.8.7")
        r.check("update", "release JSON: macOS zip asset picked", release?.assetURL?.lastPathComponent == "Owlshot-macOS.zip"
                    && release?.assetSize == 523776)
        let abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        r.check("update", "release JSON: asset SHA-256 digest read (lowercase hex)", release?.sha256 == abc)
        r.check("update", "SHA-256 (CryptoKit) matches the FIPS 180-2 test vectors", UpdateLogic.sha256(Data("abc".utf8)) == abc
                    && UpdateLogic.sha256(Data()) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
        // Untrusted assets: no digest, a malformed digest, or a non-GitHub url -> no download.
        let link = #""browser_download_url": "https://github.com/byr3xh4/owlshot/releases/download/v9.9.9/Owlshot-macOS.zip""#
        let bad: [String] = [
            #"{"tag_name":"v9.9.9","assets":[{"name":"Owlshot-macOS.zip","size":5,"# + link + "}]}",
            #"{"tag_name":"v9.9.9","assets":[{"name":"Owlshot-macOS.zip","size":5,"digest":"sha256:1234","# + link + "}]}",
            #"{"tag_name":"v9.9.9","assets":[{"name":"Owlshot-macOS.zip","size":5,"digest":"sha256:\#(abc)","#
                + #""browser_download_url":"https://evil.example/Owlshot-macOS.zip"}]}"#,
        ]
        r.check("update", "release JSON: asset without a valid SHA-256 digest or off GitHub refused",
                bad.allSatisfy { json in
                    let parsed = UpdateLogic.parseRelease(Data(json.utf8))
                    return parsed != nil && parsed?.assetURL == nil && parsed?.sha256 == ""
                })
        r.check("update", "update API pinned by repository id (rename / name-squatting safe)",
                UpdateLogic.apiURL?.path.hasPrefix("/repositories/") == true)
        r.check("update", "release JSON: notes unescaped", release?.notes == "## What\u{2019}s new\n- \"Quoted\" \u{C7}\u{131}kt\u{131} \u{1F989}")
        let none = UpdateLogic.parseRelease(Data(#"{"tag_name":"v1.0.1","assets":[],"body":null}"#.utf8))
        r.check("update", "release without a macOS asset", none != nil && none?.assetURL == nil && none?.notes == "")
        r.check("update", "API error / garbage JSON rejected", UpdateLogic.parseRelease(Data(#"{"message":"Not Found"}"#.utf8)) == nil
                    && UpdateLogic.parseRelease(Data("garbage".utf8)) == nil)
        r.check("update", "replace guard", !UpdateLogic.canReplace(URL(fileURLWithPath: "/Volumes/Owlshot/Owlshot.app"))
                    && !UpdateLogic.canReplace(URL(fileURLWithPath: "/private/var/folders/x/AppTranslocation/y/d/Owlshot.app")),
                "disk image and translocated bundles refused")

        // Real unzip + swap against temp bundles; the running app is never a target and nothing is relaunched.
        let fm = FileManager.default
        let dir = tempDirectory()
        let source = dir.appendingPathComponent("src/Owlshot.app", isDirectory: true)
        let target = dir.appendingPathComponent("Apps 'ç'/Owlshot.app", isDirectory: true)
        let work = dir.appendingPathComponent("update", isDirectory: true)
        let plist = #"<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>"#
            + (Bundle.main.bundleIdentifier ?? "io.owlshot.Owlshot") + "</string></dict></plist>"
        var staged = true
        do {
            for (bundle, marker) in [(source, "NEW"), (target, "OLD")] {
                try fm.createDirectory(at: bundle.appendingPathComponent("Contents/MacOS"), withIntermediateDirectories: true)
                try Data(plist.utf8).write(to: bundle.appendingPathComponent("Contents/Info.plist"))
                let exe = bundle.appendingPathComponent("Contents/MacOS/Owlshot")
                try Data("#!/bin/sh\n# \(marker)\n".utf8).write(to: exe)
                try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: exe.path)
            }
            try fm.createDirectory(at: work, withIntermediateDirectories: true)
        } catch {
            staged = false
        }
        let zip = work.appendingPathComponent(UpdateLogic.assetName)
        let pack = Process()
        pack.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
        pack.arguments = ["-c", "-k", "--keepParent", source.path, zip.path]
        let packed = staged && (try? pack.run()) != nil
        if packed { pack.waitUntilExit() }
        let zipHash = packed ? UpdateLogic.sha256(file: zip) : nil
        r.check("update", "SHA-256 of a file on disk: matches, missing file -> no hash",
                zipHash != nil && zipHash == (try? Data(contentsOf: zip)).map { UpdateLogic.sha256($0) }
                    && UpdateLogic.sha256(file: zip.appendingPathExtension("missing")) == nil)
        let unzipped = packed ? Updater.unzip(zip, into: work.appendingPathComponent("new", isDirectory: true)) : nil
        r.check("update", "zip extracted with ditto, bundle id verified", unzipped != nil)

        let gone = Process()
        gone.executableURL = URL(fileURLWithPath: "/usr/bin/true")
        if (try? gone.run()) != nil { gone.waitUntilExit() }
        let script = UpdateLogic.helperScript(pid: gone.processIdentifier, newApp: unzipped?.path ?? "", target: target.path,
                                              tempDir: work.path, relaunch: false)
        let withLaunch = UpdateLogic.helperScript(pid: 1, newApp: "/a", target: "/b", tempDir: "/c", relaunch: true)
        r.check("update", "helper script: relaunch optional, target is not the running app",
                !script.contains("open \"$TARGET\"") && withLaunch.contains("open \"$TARGET\"") && target != Bundle.main.bundleURL)
        let scriptURL = work.appendingPathComponent("update.sh")
        var finished = false
        if unzipped != nil, (try? Data(script.utf8).write(to: scriptURL)) != nil, let process = UpdateLogic.runScript(at: scriptURL) {
            let deadline = Date().addingTimeInterval(20)
            while process.isRunning && Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.05)) }
            finished = !process.isRunning && process.terminationStatus == 0
        }
        r.check("update", "helper script ran and exited", finished)
        let marker = (try? String(contentsOf: target.appendingPathComponent("Contents/MacOS/Owlshot"), encoding: .utf8)) ?? ""
        let exec = fm.isExecutableFile(atPath: target.appendingPathComponent("Contents/MacOS/Owlshot").path)
        r.check("update", "bundle replaced in place, permissions kept", marker.contains("NEW") && exec, "path with quote + Unicode")
        r.check("update", "temp folder and backup removed", !fm.fileExists(atPath: work.path))
        try? fm.removeItem(at: dir)

        let formats: [S] = [.updAvailableFmt, .updCurrentFmt, .updUpToDateFmt]
        r.check("update", "EN + TR update strings carry the version placeholder",
                formats.allSatisfy { $0.pair.en.contains("%@") && $0.pair.tr.contains("%@") })
    }

    // MARK: Overlay

    private static func overlay(_ r: Report) {
        // Shared emoji catalog (bundled from monorepo shared/) + GIF stickers.
        EmojiCatalog.unload()
        let loaded = EmojiCatalog.load()
        let complete = EmojiCatalog.categories.allSatisfy { cat in
            !cat.items.isEmpty && !cat.tr.isEmpty && cat.items.allSatisfy { !$0.glyph.isEmpty && !$0.en.isEmpty && !$0.tr.isEmpty }
        }
        r.check("overlay", "shared emoji catalog", loaded && EmojiCatalog.categories.count == 8 && EmojiCatalog.count >= 1000 && complete && EmojiCatalog.recent.count >= 10,
                "\(EmojiCatalog.categories.count) categories, \(EmojiCatalog.count) emoji, EN+TR keywords")
        Strings.lang = .tr
        let trHits = EmojiCatalog.search("KALP")
        Strings.lang = .en
        let enHits = EmojiCatalog.search("thumbs")
        r.check("overlay", "emoji search", trHits.contains("❤️") && enHits.first == "👍" && EmojiCatalog.search("zzzqqq").isEmpty,
                "TR \(trHits.count), EN \(enHits.count)")
        let gifURL = tempDirectory().appendingPathComponent("sticker.gif")
        var gifOK = false
        if let frame = makeImage(width: 40, height: 20, draw: { ctx in
            ctx.setFillColor(NSColor(hex: 0xFF4757).cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 40, height: 20))
        }), let dest = CGImageDestinationCreateWithURL(gifURL as CFURL, UTType.gif.identifier as CFString, 1, nil) {
            CGImageDestinationAddImage(dest, frame, nil)
            if CGImageDestinationFinalize(dest) {
                let before = GifLibrary.count
                gifOK = GifLibrary.add(gifURL) && GifLibrary.count == before + 1
                    && GifLibrary.frame(at: 0)?.width == 40 && !GifLibrary.add(URL(fileURLWithPath: "/etc/hosts"))
            }
        }
        r.check("overlay", "GIF sticker import + first-frame decode", gifOK)
        GifLibrary.remove(gifURL)
        try? FileManager.default.removeItem(at: gifURL.deletingLastPathComponent())
        r.check("overlay", "GIF search offline (no API key configured)", !GifLibrary.searchAvailable)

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
                    if let picker = view.emojiPicker {
                        r.check("overlay", "emoji picker recent \(lang.rawValue)", picker.gridCount >= 10, "\(picker.gridCount) emoji")
                        r.audit("overlay", "\(name) emoji picker \(lang.rawValue)", view)
                        picker.jump(to: 3)
                        r.check("overlay", "emoji picker category jump \(lang.rawValue)", picker.category == 3 && picker.gridCount > 50,
                                "\(picker.gridCount) emoji in view")
                        picker.jump(to: EmojiCatalog.categories.count)
                        r.check("overlay", "emoji picker last section \(lang.rawValue)", picker.category == EmojiCatalog.categories.count
                                && picker.items.count == EmojiCatalog.count + EmojiCatalog.recent.count, "\(picker.items.count) emoji in one scrolling list")
                        picker.setQuery(lang == .tr ? "kalp" : "heart")
                        r.check("overlay", "emoji picker search \(lang.rawValue)", picker.items.contains("❤️"), "\(picker.items.count) results")
                        picker.setQuery("zzzqqq")
                        r.audit("overlay", "\(name) emoji picker no results \(lang.rawValue)", view)
                    } else {
                        r.check("overlay", "emoji picker \(lang.rawValue)", false, "not opened")
                    }
                    view.testOpenColors()
                    r.check("overlay", "color popover \(lang.rawValue)",
                            view.emojiPicker == nil && (view.colorPopover?.buttonCount ?? 0) == Theme.annotationColors.count + 2 + Theme.strokeWidths.count,
                            "\(Theme.annotationColors.count) colors + custom + \(Theme.strokeWidths.count) widths + text pill")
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
        newTools(r, view: view, color: red)
        selectTool(r, view: view, color: red)
        pickerMemory(r, view: view)
        view.testAdd(Annotation(tool: .rect, color: red, width: 4, points: [CGPoint(x: 150, y: 100), CGPoint(x: 300, y: 200)]))
        view.testAdd(Annotation(tool: .arrow, color: red, width: 4, points: [CGPoint(x: 400, y: 300), CGPoint(x: 500, y: 200)]))
        view.testAdd(Annotation(tool: .pen, color: red, width: 4, points: [CGPoint(x: 420, y: 120), CGPoint(x: 460, y: 160), CGPoint(x: 500, y: 130)]))
        view.testAdd(Annotation(tool: .highlighter, color: Theme.annotationColors[1], width: 4,
                                points: [CGPoint(x: 150, y: 350), CGPoint(x: 350, y: 350)]))
        view.testAdd(Annotation(tool: .text, color: .white, width: 4, points: [CGPoint(x: 150, y: 250)], text: "Owlshot İğ"))
        let stamp = Annotation(tool: .stamp, color: red, width: 4, points: [CGPoint(x: 600, y: 380)], text: "🔥")
        r.check("overlay", "emoji stamp", stamp.isMeaningful && stamp.bounds.width > 20 && abs(stamp.bounds.midX - 600) < 1,
                "\(stamp.bounds)")
        view.testAdd(stamp)
        let gifFrame = makeImage(width: 16, height: 16, draw: { ctx in
            ctx.setFillColor(NSColor(hex: 0x2ED573).cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 16, height: 16))
        })
        let extra = [
            Annotation(tool: .step, color: red, width: 4, points: [CGPoint(x: 250, y: 400)], text: "1"),
            Annotation(tool: .spotlight, color: red, width: 4, points: [CGPoint(x: 550, y: 60), CGPoint(x: 690, y: 160)]),
            Annotation(tool: .magnifier, color: red, width: 4, points: [CGPoint(x: 620, y: 260), CGPoint(x: 670, y: 260)], zoom: 3),
            Annotation(tool: .text, color: red, width: 4, points: [CGPoint(x: 400, y: 400)], text: "Pill", pill: true),
            Annotation(tool: .sticker, color: red, width: 4, points: [CGPoint(x: 600, y: 300)], image: gifFrame),
        ]
        r.check("overlay", "step / spotlight / magnifier / pill text / GIF sticker",
                extra.allSatisfy { $0.isMeaningful && $0.bounds.width > 0 }, extra.map { "\($0.tool)" }.joined(separator: ", "))
        // Windows dock order (DSelect, DArrow, DRect, DPen, DHighlighter, DPixelate, DText, DStamp, DStep, DSpotlight, DMagnifier).
        r.check("overlay", "dock tools in Windows order", AnnotationTool.dockTools == [.select, .arrow, .rect, .pen, .highlighter,
                .pixelate, .text, .stamp, .step, .spotlight, .magnifier], AnnotationTool.dockTools.map { "\($0)" }.joined(separator: ", "))
        let mosaic = Annotation(tool: .pixelate, color: red, width: 4, points: [CGPoint(x: 700, y: 400), CGPoint(x: 760, y: 440)])
        r.check("overlay", "pixelate rect: meaningful, unpadded bounds, hit inside",
                mosaic.isMeaningful && mosaic.bounds == CGRect(x: 700, y: 400, width: 60, height: 40) && mosaic.hitTest(CGPoint(x: 730, y: 420)),
                "\(mosaic.bounds)")
        extra.forEach(view.testAdd)
        if let composed = view.composedImage() {
            r.check("overlay", "export at native resolution", composed.width == 1200 && composed.height == 800,
                    "\(composed.width) × \(composed.height) px")
            // Left edge of the rectangle: view (150, 150) → selection-local pixel (100, 200).
            let edge = PixelSampler.color(in: composed, x: 100, y: 200)?.hexString ?? "none"
            r.check("overlay", "annotations baked into export", edge == red.hexString, "rect edge \(edge)")
            // Spotlight dims the selection outside its rect: view (120, 420) → selection pixel (40, 740).
            let dimmed = PixelSampler.color(in: composed, x: 40, y: 740)?.hexString ?? "none"
            r.check("overlay", "spotlight dims outside", dimmed != "#30343C", "outside pixel \(dimmed)")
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
        r.check("overlay", "emoji catalog + GIF frames released with the overlay", !EmojiCatalog.isLoaded)
        smartDetect(r, controller: controller)
        let smiley = UIFactory.symbol(AnnotationTool.stamp.symbol, size: 14, color: Theme.icon)
        r.check("overlay", "emoji tool icon (custom smiley)", AnnotationTool.stamp.symbol == UIFactory.smileyName && (smiley?.size.width ?? 0) > 0,
                "\(smiley?.size ?? .zero)")
        try? FileManager.default.removeItem(atPath: controller.settings.saveFolder)
    }

    /// Each new tool must change the export; undo must restore it byte for byte (Windows: same check).
    private static func newTools(_ r: Report, view: OverlayView, color: NSColor) {
        func pixels() -> Data? { view.composedImage()?.dataProvider?.data as Data? }
        guard let blank = pixels() else {
            r.check("overlay", "new tools", false, "no export")
            return
        }
        let mid = CGPoint(x: 400, y: 250)
        let sticker = makeImage(width: 16, height: 16, draw: { ctx in
            ctx.setFillColor(NSColor(hex: 0x2ED573).cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 16, height: 16))
        })
        let cases: [(String, Annotation)] = [
            ("step badge", Annotation(tool: .step, color: color, width: 4, points: [mid], text: "1")),
            ("spotlight", Annotation(tool: .spotlight, color: color, width: 4,
                                     points: [CGPoint(x: 340, y: 210), CGPoint(x: 460, y: 290)])),
            ("magnifier 2x", Annotation(tool: .magnifier, color: color, width: 4, points: [mid, CGPoint(x: 450, y: 250)])),
            ("magnifier 3x", Annotation(tool: .magnifier, color: color, width: 4, points: [mid, CGPoint(x: 450, y: 250)], zoom: 3)),
            ("text pill", Annotation(tool: .text, color: color, width: 4, points: [CGPoint(x: 300, y: 250)], text: "Pill İğ", pill: true)),
            ("GIF sticker", Annotation(tool: .sticker, color: color, width: 4, points: [mid], image: sticker)),
        ]
        var rendered = 0
        for (name, annotation) in cases {
            view.testAdd(annotation)
            let with = pixels()
            if with != nil && with != blank { rendered += 1 } else { r.check("overlay", "tool \(name) renders", false) }
            if annotation.pill {
                var plain = annotation
                plain.pill = false
                view.testUndo()
                view.testAdd(plain)
                r.check("overlay", "text pill background drawn", pixels() != with)
            }
            view.testUndo()
            r.check("overlay", "undo \(name)", view.annotations.isEmpty && pixels() == blank)
            if !annotation.pill {
                view.testRedo()
                r.check("overlay", "redo \(name)", view.annotations.count == 1 && view.redoStack.isEmpty && pixels() == with)
                view.testUndo()
            }
        }
        cases.forEach { view.testAdd($0.1) }
        let all = pixels()
        cases.forEach { _ in view.testUndo() }
        let unwound = view.annotations.isEmpty && pixels() == blank
        cases.forEach { _ in view.testRedo() }
        let rewound = view.annotations.count == cases.count && pixels() == all
        view.testUndo()
        view.testUndo()
        view.testAdd(cases[0].1)   // a new layer ends the redo history
        view.testRedo()
        let cleared = view.redoStack.isEmpty && view.annotations.count == cases.count - 1
        r.check("overlay", "new tools render into the export, undo / redo restore it, new layer clears redo",
                rendered == cases.count && unwound && rewound && cleared, "\(rendered)/\(cases.count)")
        view.annotations.indices.forEach { _ in view.testUndo() }
    }

    /// Select / Move on an emoji stamp: click picks it, drag moves it, Esc / empty click deselect, Delete removes it,
    /// each change one undo step (Windows: same check).
    private static func selectTool(_ r: Report, view: OverlayView, color: NSColor) {
        func pixels() -> Data? { view.composedImage()?.dataProvider?.data as Data? }
        let blank = pixels()
        let mid = CGPoint(x: 400, y: 250), moved = CGPoint(x: 460, y: 290)
        view.testAdd(Annotation(tool: .stamp, color: color, width: 4, points: [mid], text: "🔥"))
        view.testTool(.select)
        let placed = pixels()
        var ok = true
        func expect(_ condition: Bool, _ what: String) {
            if !condition {
                ok = false
                r.check("overlay", "select tool: \(what)", false)
            }
        }
        view.testPress(mid)
        expect(view.selectedIndex == 0, "click selects the stamp")
        view.display()   // selection box drawn
        view.testDrag(CGPoint(x: 430, y: 270))
        view.testDrag(moved)
        view.testRelease()
        let shifted = pixels()
        expect(view.annotations.first?.points.first == moved, "drag moves the stamp")
        expect(view.selectedIndex == 0, "stamp stays selected after the drag")
        expect(view.undoStack.count == 2 && shifted != placed, "move is one undo step and changes the export")
        view.testUndo()
        expect(view.annotations.first?.points.first == mid && pixels() == placed, "undo restores the position")
        view.testRedo()
        expect(view.annotations.first?.points.first == moved && pixels() == shifted, "redo moves it again")
        view.testPress(CGPoint(x: 110, y: 60))   // empty space inside the selection
        view.testRelease()
        expect(view.selectedIndex == nil, "click on empty space deselects")
        view.testPress(moved)
        view.testRelease()
        expect(view.selectedIndex == 0 && view.undoStack.count == 2, "click without drag selects, adds no history")
        view.testEscape()
        expect(view.selectedIndex == nil && view.isOverlayOpen, "Esc only deselects")
        view.testPress(moved)
        view.testRelease()
        view.testDelete()
        expect(view.annotations.isEmpty && view.selectedIndex == nil && pixels() == blank, "Delete removes the stamp")
        view.testUndo()
        expect(view.annotations.first?.points.first == moved && pixels() == shifted, "undo brings the deleted stamp back")
        view.testRedo()
        expect(view.annotations.isEmpty, "redo deletes it again")
        view.testUndo()
        (0..<2).forEach { _ in view.testUndo() }
        expect(view.annotations.isEmpty && view.undoStack.isEmpty && pixels() == blank, "undo stack unwinds to blank")
        view.testTool(.select)
        r.check("overlay", "select tool: click selects, drag moves, Esc / empty click deselect, Delete removes, undo / redo each step", ok)
        selectResize(r, view: view, color: color)
    }

    /// Select tool resize handles: emoji corner scales uniformly with the opposite corner anchored, a rectangle corner
    /// stretches it, an arrow endpoint moves; each drag is one undo step undo / redo restore (Windows: same check).
    private static func selectResize(_ r: Report, view: OverlayView, color: NSColor) {
        func pixels() -> Data? { view.composedImage()?.dataProvider?.data as Data? }
        func approx(_ a: CGFloat, _ b: CGFloat) -> Bool { abs(a - b) <= 1 }
        let pad = OverlayView.handlePad
        var ok = true
        func expect(_ condition: Bool, _ what: String) {
            if !condition {
                ok = false
                r.check("overlay", "select resize: \(what)", false)
            }
        }
        func reset() {   // deselect (not Esc: with nothing picked it would close the overlay) and unwind the history
            view.testTool(.arrow)
            while !view.undoStack.isEmpty { view.testUndo() }
        }
        let mid = CGPoint(x: 400, y: 250)

        // Emoji: drag the bottom-right handle out by 40 pt.
        view.testAdd(Annotation(tool: .stamp, color: color, width: 4, points: [mid], text: "🔥"))
        view.testTool(.select)
        view.testPress(mid)
        view.testRelease()
        expect(view.selectedIndex == 0, "click selects the stamp")
        let small = pixels()
        let b0 = view.annotations.first?.bounds ?? .zero
        if let h2 = view.annotations.first?.handles(pad: pad)[2] {
            view.testPress(h2)
            view.testDrag(CGPoint(x: h2.x + 20, y: h2.y + 20))
            view.testDrag(CGPoint(x: h2.x + 40, y: h2.y + 40))
            view.testRelease()
        }
        let big = pixels()
        let bigWidth = view.annotations.first?.width ?? 0
        let b1 = view.annotations.first?.bounds ?? .zero
        expect(bigWidth > 4 && b1.width > b0.width + 20, "corner handle enlarges the emoji")
        expect(approx(b1.minX, b0.minX) && approx(b1.minY, b0.minY), "opposite (top-left) corner stays anchored")
        expect(view.undoStack.count == 2 && big != small && view.selectedIndex == 0, "resize is one undo step, changes the export, keeps the selection")
        view.testUndo()
        expect(view.annotations.first?.width == 4 && pixels() == small, "undo restores the emoji size")
        view.testRedo()
        expect(view.annotations.first?.width == bigWidth && pixels() == big, "redo resizes it again")
        reset()

        // Rectangle: drag the top-left handle 30 / 20 pt outwards, bottom-right stays put.
        view.testAdd(Annotation(tool: .rect, color: color, width: 4,
                                points: [CGPoint(x: mid.x - 60, y: mid.y - 40), CGPoint(x: mid.x + 60, y: mid.y + 40)]))
        view.testTool(.select)
        view.testPress(CGPoint(x: mid.x + 60, y: mid.y))   // on the outline
        view.testRelease()
        expect(view.selectedIndex == 0, "click on the outline selects the rectangle")
        if let h0 = view.annotations.first?.handles(pad: pad)[0] {
            view.testPress(h0)
            view.testDrag(CGPoint(x: h0.x - 30, y: h0.y - 20))
            view.testRelease()
        }
        if let p = view.annotations.first?.points, p.count == 2 {
            expect(approx(min(p[0].x, p[1].x), mid.x - 90) && approx(min(p[0].y, p[1].y), mid.y - 60) &&
                   approx(max(p[0].x, p[1].x), mid.x + 60) && approx(max(p[0].y, p[1].y), mid.y + 40),
                   "rectangle corner resizes with the opposite corner anchored")
        } else {
            expect(false, "rectangle kept its two corners")
        }
        view.testUndo()
        expect(view.annotations.first?.points.first == CGPoint(x: mid.x - 60, y: mid.y - 40), "undo restores the rectangle")
        reset()

        // Arrow: drag the end point; the start stays.
        let start = CGPoint(x: mid.x - 80, y: mid.y), end = CGPoint(x: mid.x + 80, y: mid.y)
        view.testAdd(Annotation(tool: .arrow, color: color, width: 4, points: [start, end]))
        view.testTool(.select)
        view.testPress(mid)
        view.testRelease()
        expect(view.selectedIndex == 0, "click selects the arrow")
        view.testPress(end)
        view.testDrag(CGPoint(x: end.x - 20, y: end.y + 50))
        view.testRelease()
        expect(view.annotations.first?.points == [start, CGPoint(x: end.x - 20, y: end.y + 50)], "arrow end handle changes length / angle")
        view.testUndo()
        expect(view.annotations.first?.points == [start, end], "undo restores the arrow")
        reset()
        view.testTool(.select)
        r.check("overlay", "select resize: emoji corner scales (opposite corner anchored), rectangle corner, arrow endpoint, one undo / redo step each", ok)
    }

    private static func footprintMB() -> Double {
        var info = task_vm_info_data_t()
        var count = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<integer_t>.size)
        let result = withUnsafeMutablePointer(to: &info) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
                task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count)
            }
        }
        return result == KERN_SUCCESS ? Double(info.phys_footprint) / 1_048_576 : 0
    }

    /// Picker memory: overlay idle → picker open (every category jump / search) → closed, three rounds.
    private static func pickerMemory(_ r: Report, view: OverlayView) {
        EmojiCatalog.unload()
        let idle = footprintMB()
        var peak = idle
        var released = true
        for _ in 0..<3 {
            autoreleasepool {
                view.testOpenEmoji()
                if let picker = view.emojiPicker {
                    for category in 0...EmojiCatalog.categories.count {
                        picker.jump(to: category)
                        picker.display()
                        peak = max(peak, footprintMB())
                    }
                    for query in ["kalp", "heart", "zzzqqq"] {
                        picker.setQuery(query)
                        picker.display()
                        peak = max(peak, footprintMB())
                    }
                }
                view.testClosePicker()
                released = released && view.emojiPicker == nil
            }
        }
        let closed = footprintMB()
        r.check("overlay", "Emoji picker released on close", released)
        let detail = String(format: "overlay idle %.1f MB, picker open peak %.1f MB (%+.1f), closed %.1f MB (%+.1f), 3 rounds",
                            idle, peak, peak - idle, closed, closed - idle)
        if closed - idle < 4 {
            r.check("overlay", "Emoji/GIF picker RAM (footprint)", true, detail)
        } else {
            r.warn("overlay", "Emoji/GIF picker RAM (footprint)", detail)
        }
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
        r.check("ocr", "clean spaces", OcrText.cleanSpaces("  a   b \n\n\n c\t\td  ") == "a b\nc d")
        let messy = "  Total:\t\t 1\u{00A0}250  TL \r\n\r\n   \r\nDate:   18.12.2026\rNo:\u{00A0}\u{00A0}42\n\n\t\n"
        let cleaned = OcrText.cleanSpaces(messy)
        r.check("ocr", "clean spaces: tabs, NBSP, CRLF / CR, blank lines", cleaned == "Total: 1 250 TL\nDate: 18.12.2026\nNo: 42",
                cleaned.debugDescription)
        r.check("ocr", "normalize on load (CRLF / CR / NBSP)", OcrText.normalize("a\u{00A0}b\r\nc\rd") == "a b\nc\nd")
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

    /// Smart detect (Windows: same check): window-rect cache, receipt box, hover + single-click select, all freed on close.
    private static func smartDetect(_ r: Report, controller: OverlayController) {
        let screenFrame = NSScreen.screens.first?.frame ?? CGRect(x: 0, y: 0, width: 1440, height: 900)
        let local = WindowList.local(WindowList.visibleWindows(), screenFrame: screenFrame, primaryHeight: screenFrame.height)
        let size = CGRect(origin: .zero, size: screenFrame.size)
        r.check("overlay", "smart detect: window-rect cache", local.allSatisfy { !$0.isEmpty && size.contains($0) },
                "\(local.count) windows on the main display")
        // 800 × 500 pt display at 2×: grey window, white receipt with a 1 pt border and short "text" strokes inside.
        guard let image = makeImage(width: 1600, height: 1000, draw: { ctx in
            ctx.setFillColor(NSColor(hex: 0xF0F0F0).cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 1600, height: 1000))
            ctx.setFillColor(NSColor(hex: 0x808080).cgColor)
            ctx.fill(CGRect(x: 400, y: 380, width: 480, height: 320))   // view (200, 150) 240 × 160 pt
            ctx.setFillColor(NSColor.white.cgColor)
            ctx.fill(CGRect(x: 402, y: 382, width: 476, height: 316))
            ctx.setFillColor(NSColor(hex: 0x202020).cgColor)
            for i in 0..<12 { ctx.fill(CGRect(x: 460 + i * 28, y: 560, width: 4, height: 24)) }
        }) else {
            r.check("overlay", "smart detect: receipt box", false, "no image")
            return
        }
        let view = controller.makeTestPanel(image: image, frame: CGRect(x: 0, y: 0, width: 800, height: 500), mode: .capture).overlay
        let window = CGRect(x: 100, y: 50, width: 600, height: 400)
        let box = CGRect(x: 200, y: 150, width: 240, height: 160)
        view.windowRects = [window]
        view.updateHover(CGPoint(x: 323, y: 265))
        let found = view.hover ?? .null
        let near = abs(found.minX - box.minX) <= 2 && abs(found.minY - box.minY) <= 2 && abs(found.maxX - box.maxX) <= 2 && abs(found.maxY - box.maxY) <= 2
        r.check("overlay", "smart detect: receipt box", near, "\(found)")
        view.updateHover(CGPoint(x: 120, y: 70))
        r.check("overlay", "smart detect: window outside the box", view.hover == window, "\(view.hover ?? .null)")
        view.testClick(CGPoint(x: 120, y: 70))
        r.check("overlay", "smart detect: single click selects the highlight", view.selection == window, "\(view.selection ?? .null)")
        controller.close()
        r.check("overlay", "smart detect: cache cleared on close", view.smartDetectReleased && controller.panels.isEmpty)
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
