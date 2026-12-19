import AppKit
import AVFoundation

/// Wires the modules together: menu bar, hotkeys, capture overlay, OCR, recorder and windows.
@MainActor
final class AppController: NSObject {
    static let shared = AppController()

    let store: ConfigStore
    private(set) var failedHotkeys = Set<HotkeyAction>()
    private var tray: TrayController?
    private var mainWindow: MainWindowController?
    private let overlay: OverlayController
    private let recorder = VideoRecorder()
    private var pill: RecordingPill?
    private var frame: RecordingFrame?
    private var previews: [VideoPreviewWindow] = []
    private var editors: [OcrEditorWindow] = []
    private(set) var isRecording = false

    private var config: AppConfig { store.config }

    private override init() {
        store = ConfigStore.shared
        overlay = OverlayController()
        super.init()
    }

    func start() {
        store.load()
        Strings.lang = store.config.language
        tray = TrayController(hotkeys: config.hotkeyMap) { [weak self] command in
            self?.handle(command)
        }
        HotkeyCenter.shared.onHotkey = { [weak self] action in
            self?.perform(action)
        }
        installHotkeys(report: true)
        SingleInstance.listen(self, selector: #selector(showMainFromOtherInstance(_:)))
        if config.launchAtLogin != Autostart.isEnabled {
            store.update { $0.launchAtLogin = Autostart.isEnabled }
        }
        // Starts quietly in the menu bar, first launch included: the main window opens only on an explicit click.
        if !config.hasLaunchedBefore {
            store.update { $0.hasLaunchedBefore = true }
        }
        Updater.shared.onStateChange = { [weak self] in self?.mainWindow?.refresh() }
        if config.checkUpdates {
            DispatchQueue.main.asyncAfter(deadline: .now() + 8) {  // silent startup check, after the app has settled
                MainActor.assumeIsolated {
                    if AppController.shared.config.checkUpdates { Updater.shared.check(manual: false) }
                }
            }
        }
    }

    func checkForUpdates() {
        if Updater.shared.pending != nil && !Updater.shared.isBusy {
            Updater.shared.showDialog()
        } else {
            Updater.shared.check(manual: true)
        }
    }

    func shutdown() {
        HotkeyCenter.shared.uninstall()
        overlay.close()
        if isRecording { recorder.stopAndWait(timeout: 5) }
        tray?.remove()
    }

    // MARK: Commands

    private func handle(_ command: TrayController.Command) {
        switch command {
        case .action(let action): perform(action)
        case .stopRecording: stopRecording()
        case .setLanguage(let lang): setLanguage(lang)
        case .openMain: showMain()
        case .checkUpdates: checkForUpdates()
        case .quit: NSApp.terminate(nil)
        }
    }

    func perform(_ action: HotkeyAction) {
        if action == .recordVideo && isRecording {
            stopRecording()
            return
        }
        guard !overlay.isOpen, !isRecording else { return }
        guard ScreenCapture.hasPermission else {
            ScreenCapture.requestPermission()
            Toast.shared.show(L(.permScreenTitle), L(.permScreenText), accent: Theme.coral)
            return
        }
        // A capture started from the main window closes it to the menu bar (out of the freeze, never restored);
        // the overlay opens once the window server has removed it (Windows `kCaptureDelayMs`).
        if let main = mainWindow, main.window.isVisible {
            main.window.close()
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.18) {
                MainActor.assumeIsolated { AppController.shared.perform(action) }
            }
            return
        }
        overlay.settings = OverlaySettings(saveFolder: config.saveFolder, copyOnSave: config.copyToClipboard)
        switch action {
        case .captureRegion:
            overlay.open(mode: .capture) { _ in }
        case .pin:
            overlay.open(mode: .pin) { _ in }
        case .colorPicker:
            overlay.open(mode: .colorPicker) { _ in }
        case .ocrQuick, .ocrEditor:
            let quick = action == .ocrQuick
            overlay.open(mode: .ocr) { [weak self] result in
                if case .ocr(let image) = result { self?.recognize(image, quick: quick) }
            }
        case .recordVideo:
            overlay.open(mode: .video) { [weak self] result in
                if case .record(let area) = result { self?.prepareRecording(area) }
            }
        }
    }

    @objc private func showMainFromOtherInstance(_ notification: Notification) {
        showMain()
    }

    func showMain() {
        // Never during a capture / recording: only an explicit click from the idle menu bar opens it.
        guard !overlay.isOpen, !isRecording else { return }
        if mainWindow == nil {
            let window = MainWindowController(app: self, config: { [weak self] in self?.config ?? .defaults },
                                              failed: { [weak self] in self?.failedHotkeys ?? [] })
            // Released on close (minimal footprint), so nothing can bring a hidden main window back later.
            window.onClose = { [weak self] in self?.mainWindow = nil }
            mainWindow = window
        }
        mainWindow?.show()
    }

    // MARK: Settings

    func setLanguage(_ lang: Lang) {
        store.update { $0.language = lang }
        Strings.lang = lang
        tray?.rebuildMenu()
        mainWindow?.refresh()
        pill?.refresh()
        overlay.refreshLanguage()
        previews.forEach { $0.refresh() }
        editors.forEach { $0.refresh() }
    }

    func updateConfig(_ change: (inout AppConfig) -> Void) {
        if !store.update(change) { Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop) }
    }

    func setLaunchAtLogin(_ enabled: Bool) {
        if !Autostart.set(enabled) { Toast.shared.show(L(.launchAtLoginFailed), accent: Theme.stop) }
        store.update { $0.launchAtLogin = Autostart.isEnabled }
    }

    func resetDefaults() {
        let keep = config
        var fresh = AppConfig.defaults
        fresh.language = keep.language
        fresh.launchAtLogin = keep.launchAtLogin
        fresh.hasLaunchedBefore = true
        store.update { $0 = fresh }
        installHotkeys(report: true)
    }

    // MARK: Hotkeys

    func beginHotkeyEdit() {
        HotkeyCenter.shared.uninstall()
    }

    func endHotkeyEdit() {
        installHotkeys(report: false)
    }

    /// Assigns `hotkey` to `action`; refuses (with a toast) a combo another action already uses.
    @discardableResult
    func assign(_ hotkey: Hotkey, to action: HotkeyAction) -> Bool {
        if HotkeyAction.allCases.contains(where: { $0 != action && config.hotkey($0) == hotkey }) {
            Toast.shared.show(L(.toastDuplicateKey), accent: Theme.stop)
            return false
        }
        if HotkeyCenter.isReservedBySystem(hotkey) {
            Toast.shared.show(L(.toastHotkeyFailTitle), L(.hotkeyReserved) + ": " + hotkey.display, accent: Theme.stop)
            return false
        }
        store.update { $0.setHotkey(hotkey, for: action) }
        return true
    }

    private func installHotkeys(report: Bool) {
        let failed = HotkeyCenter.shared.install(config.hotkeyMap)
        failedHotkeys = Set(failed)
        tray?.update(hotkeys: config.hotkeyMap)
        if report && !failed.isEmpty {
            let names = failed.map { "\(L($0.title)) (\(config.hotkey($0).display))" }.joined(separator: ", ")
            Toast.shared.show(L(.toastHotkeyFailTitle), L(.toastHotkeyFailText) + names, accent: Theme.stop)
        }
        mainWindow?.refresh()
    }

    // MARK: Capture

    /// Quick OCR copies the text straight to the clipboard; the OCR Editor opens it for clean-up (Windows `HandleOcr`).
    private func recognize(_ image: CGImage, quick: Bool) {
        OcrEngine.recognize(image) { [weak self] output in
            guard let self else { return }
            let text = output.text.trimmingCharacters(in: .whitespacesAndNewlines)
            if output.failed {
                Toast.shared.show(L(.ocrQuick), L(.ocrNoEngine), accent: Theme.stop)
            } else if quick {
                if text.isEmpty {
                    Toast.shared.show(L(.ocrQuick), L(.ocrNoText), accent: Theme.coral)
                } else if Output.copy(text: text) {
                    Toast.shared.show(String(format: L(.ocrCopiedFmt), text.count), accent: Theme.mint)
                } else {
                    Toast.shared.show(L(.ocrQuick), L(.toastClipboardFailed), accent: Theme.stop)
                }
            } else {
                let editor = OcrEditorWindow(text: output.text, saveFolder: self.config.saveFolder)
                editor.onClose = { [weak self] closed in self?.editors.removeAll { $0 === closed } }
                editors.append(editor)
                editor.show()
            }
        }
    }

    // MARK: Recording

    private func prepareRecording(_ area: RecordingArea) {
        if config.microphone && AVCaptureDevice.authorizationStatus(for: .audio) == .notDetermined {
            AVCaptureDevice.requestAccess(for: .audio) { _ in
                DispatchQueue.main.async {
                    MainActor.assumeIsolated {
                        AppController.shared.beginRecording(area)
                    }
                }
            }
            return
        }
        beginRecording(area)
    }

    private func beginRecording(_ area: RecordingArea) {
        guard !isRecording else { return }
        let micAllowed = AVCaptureDevice.authorizationStatus(for: .audio) == .authorized
        if config.microphone && !micAllowed { Toast.shared.show(L(.permMicText), accent: Theme.coral) }
        guard Output.ensureFolder(config.saveFolder) else {
            Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop)
            return
        }
        // Even pixel sizes for H.264.
        let pixelWidth = max(2, Int(area.sourceRect.width * area.scale) / 2 * 2)
        let pixelHeight = max(2, Int(area.sourceRect.height * area.scale) / 2 * 2)
        let request = RecordingRequest(displayID: area.displayID, sourceRect: area.sourceRect,
                                       pixelWidth: pixelWidth, pixelHeight: pixelHeight, fps: config.videoFPS,
                                       systemAudio: config.systemAudio, microphone: config.microphone && micAllowed,
                                       outputURL: Output.newURL(in: config.saveFolder, ext: "mp4"))
        isRecording = true
        tray?.isRecording = true
        let frame = RecordingFrame(area: area.globalRect)
        frame.show()
        self.frame = frame
        let pill = RecordingPill(area: area.globalRect, screenFrame: area.screenFrame)
        pill.onPauseToggle = { [weak self] paused in self?.recorder.setPaused(paused) }
        pill.onStop = { [weak self] in self?.stopRecording() }
        pill.show()
        self.pill = pill
        recorder.start(request) { [weak self] event in
            self?.recorderEvent(event)
        }
    }

    func stopRecording() {
        guard isRecording else { return }
        recorder.stop()
    }

    private func recorderEvent(_ event: VideoRecorder.Event) {
        switch event {
        case .started:
            break
        case .finished(let url, let size):
            endRecordingUI()
            Toast.shared.show(L(.toastRecSavedTitle), url.lastPathComponent)
            let preview = VideoPreviewWindow(url: url, videoSize: size)
            preview.onClose = { [weak self] closed in self?.previews.removeAll { $0 === closed } }
            previews.append(preview)
            preview.show()
        case .failed:
            endRecordingUI()
            Toast.shared.show(L(.toastRecordingTitle), L(.toastRecordingText), accent: Theme.stop)
        }
    }

    private func endRecordingUI() {
        isRecording = false
        tray?.isRecording = false
        pill?.close()
        pill = nil
        frame?.close()
        frame = nil
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationDidFinishLaunching(_ notification: Notification) {
        if SingleInstance.handOffToRunningInstance() {
            NSApp.terminate(nil)
            return
        }
        AppController.shared.start()
    }

    /// Relaunching the app (Finder / Spotlight) is an explicit open; `showMain` ignores it while a capture or
    /// recording is running. Returning false keeps AppKit from un-hiding / ordering any other window itself.
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        AppController.shared.showMain()
        return false
    }

    func applicationWillTerminate(_ notification: Notification) {
        AppController.shared.shutdown()
    }
}
