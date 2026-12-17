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
    private var guide: GuideWindow?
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
        if !config.hasLaunchedBefore {
            store.update { $0.hasLaunchedBefore = true }
            showMain()
        }
        if !config.guideShown {   // first launch: friendly tour, once
            store.update { $0.guideShown = true }
            showGuide()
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
        case .openGuide: showGuide()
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
        overlay.settings = OverlaySettings(saveFolder: config.saveFolder, copyOnSave: config.copyToClipboard)
        switch action {
        case .captureRegion:
            overlay.open(mode: .capture) { _ in }
        case .captureFullscreen:
            captureFullscreen()
        case .ocrCapture:
            overlay.open(mode: .ocr) { [weak self] result in
                if case .ocr(let image) = result { self?.recognize(image) }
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
        if mainWindow == nil {
            mainWindow = MainWindowController(app: self, config: { [weak self] in self?.config ?? .defaults },
                                              failed: { [weak self] in self?.failedHotkeys ?? [] })
        }
        mainWindow?.show()
    }

    func showGuide() {
        if let guide {
            guide.go(0)
            guide.show()
            return
        }
        let window = GuideWindow(config: { [weak self] in self?.config ?? .defaults })
        window.onClose = { [weak self] in self?.guide = nil }
        guide = window
        window.show()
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
        guide?.refresh()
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
        fresh.guideShown = true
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
        guide?.refresh()
    }

    // MARK: Capture

    private func captureFullscreen() {
        guard let screen = NSScreen.underMouse, let target = screen.captureTarget else { return }
        let folder = config.saveFolder, copy = config.copyToClipboard, size = screen.frame.size
        ScreenCapture.snapshot([target]) { images in
            guard let image = images[target.id] else {
                Toast.shared.show(L(.permScreenTitle), L(.permScreenText), accent: Theme.coral)
                return
            }
            if let url = Output.savePNG(image, folder: folder) {
                if copy { Output.copy(image: image, pointSize: size) }
                Toast.shared.show(L(.toastSavedTitle), url.lastPathComponent)
            } else {
                Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop)
            }
        }
    }

    private func recognize(_ image: CGImage) {
        OcrEngine.recognize(image) { [weak self] output in
            guard let self else { return }
            if output.failed {
                Toast.shared.show(L(.ocrNoEngine), accent: Theme.stop)
            } else if output.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                Toast.shared.show(L(.ocrNoText), accent: Theme.coral)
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

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        AppController.shared.showMain()
        return true
    }

    func applicationWillTerminate(_ notification: Notification) {
        AppController.shared.shutdown()
    }
}
