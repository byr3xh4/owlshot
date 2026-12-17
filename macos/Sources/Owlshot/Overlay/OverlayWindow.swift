import AppKit
import Carbon.HIToolbox

enum OverlayMode {
    case capture   // select, annotate, copy / save / pin
    case ocr       // select, then recognize
    case video     // select, then record
    case pin       // select, annotate, then pin (Return / double-click)
    case colorPicker   // click or C copies the HEX colour under the pointer
}

/// The area chosen for a recording.
struct RecordingArea {
    let displayID: CGDirectDisplayID
    /// Display-local points, top-left origin (`SCStreamConfiguration.sourceRect`).
    let sourceRect: CGRect
    /// Same area in AppKit global coordinates (bottom-left origin), for the pill and frame windows.
    let globalRect: CGRect
    let scale: CGFloat
    let screenFrame: CGRect
}

enum OverlayResult {
    case cancelled
    case done
    case ocr(CGImage)
    case record(RecordingArea)
}

/// Settings the overlay needs from the config.
struct OverlaySettings {
    var saveFolder: String
    var copyOnSave: Bool
}

/// One frozen full-screen overlay per display; the selection lives on the display where the drag started.
@MainActor
final class OverlayController {
    private(set) var panels: [OverlayPanel] = []
    private var completion: ((OverlayResult) -> Void)?
    private var capturing = false
    var settings = OverlaySettings(saveFolder: AppConfig.defaultSaveFolder, copyOnSave: true)

    var isOpen: Bool { !panels.isEmpty || capturing }

    /// Freezes every display, then shows the overlays. `completion` runs once, when the overlay closes.
    func open(mode: OverlayMode, completion: @escaping (OverlayResult) -> Void) {
        guard !isOpen else { return }
        let screens = NSScreen.screens
        let targets = screens.compactMap { $0.captureTarget }
        capturing = true
        ScreenCapture.snapshot(targets) { [weak self] images in
            self?.present(mode: mode, screens: screens, images: images, completion: completion)
        }
    }

    private func present(mode: OverlayMode, screens: [NSScreen], images: [CGDirectDisplayID: CGImage],
                         completion: @escaping (OverlayResult) -> Void) {
        capturing = false
        self.completion = completion
        for screen in screens {
            guard let id = screen.displayID, let image = images[id] else { continue }
            let panel = OverlayPanel(frame: screen.frame, image: image, displayID: id, mode: mode, controller: self)
            panels.append(panel)
        }
        guard !panels.isEmpty else {
            finish(.cancelled)
            return
        }
        NSApp.activate()
        let mouse = NSEvent.mouseLocation
        for panel in panels { panel.orderFrontRegardless() }
        let key = panels.first { NSMouseInRect(mouse, $0.frame, false) } ?? panels[0]
        key.makeKey()
        key.makeFirstResponder(key.overlay)
    }

    /// Hidden overlay over a synthetic capture (selftest).
    func makeTestPanel(image: CGImage, frame: CGRect, mode: OverlayMode) -> OverlayPanel {
        let panel = OverlayPanel(frame: frame, image: image, displayID: 0, mode: mode, controller: self)
        panels.append(panel)
        return panel
    }

    func selectionStarted(in view: OverlayView) {
        for panel in panels where panel.overlay !== view { panel.overlay.clearSelection() }
        if let panel = view.window, panel.isVisible, !panel.isKeyWindow {
            panel.makeKey()
            panel.makeFirstResponder(view)
        }
    }

    func finish(_ result: OverlayResult) {
        let done = completion
        close()
        done?(result)
    }

    func close() {
        completion = nil
        for panel in panels {
            panel.overlay.teardown()
            panel.orderOut(nil)
            panel.close()
        }
        panels.removeAll()
    }

    func refreshLanguage() {
        for panel in panels { panel.overlay.refreshLanguage() }
    }
}

/// Borderless full-screen window above everything (including the menu bar).
final class OverlayPanel: NSWindow {
    let overlay: OverlayView

    init(frame: CGRect, image: CGImage, displayID: CGDirectDisplayID, mode: OverlayMode, controller: OverlayController) {
        overlay = OverlayView(frame: NSRect(origin: .zero, size: frame.size), image: image, displayID: displayID,
                              screenFrame: frame, mode: mode, controller: controller)
        super.init(contentRect: frame, styleMask: [.borderless], backing: .buffered, defer: false)
        isReleasedWhenClosed = false
        level = .screenSaver
        isOpaque = true
        backgroundColor = .black
        hasShadow = false
        acceptsMouseMovedEvents = true
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        contentView = overlay
        setFrame(frame, display: false)
    }

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
}

/// Frozen capture + dim backdrop, crosshair and loupe, selection with W × H pill, annotations and the dock.
final class OverlayView: NSView, AnnotationDockDelegate {
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    let image: CGImage
    let displayID: CGDirectDisplayID
    let screenFrame: CGRect
    let mode: OverlayMode
    /// Capture pixels per view point.
    let scale: CGFloat
    private let backdrop: NSImage
    private weak var controller: OverlayController?

    private(set) var selection: CGRect?
    private(set) var annotations: [Annotation] = []
    private(set) var tool: AnnotationTool = .select
    private(set) var dock: AnnotationDock?
    private(set) var colorPopover: ColorPickerPopover?
    private(set) var emojiPopover: EmojiPopover?
    private(set) var hint: RoundedBox?
    private var draft: Annotation?
    private var editingText: Int?
    private var mouse: CGPoint?
    private var currentColor = Theme.annotationColors[0]
    private var widthIndex = 1
    /// Emoji placed by the stamp tool.
    private(set) var stamp = Theme.stampEmojis[0]
    /// The system colour panel is open for this view (custom colour).
    private var colorPanelOpen = false

    private enum Drag {
        case none
        case selecting(anchor: CGPoint)
        case movingSelection(start: CGPoint, original: CGRect, originalAnnotations: [Annotation])
        case movingAnnotation(index: Int, last: CGPoint)
        case drawing
    }
    private var drag = Drag.none

    private static let loupeCells = 15
    private static let loupeCell: CGFloat = 8

    init(frame: NSRect, image: CGImage, displayID: CGDirectDisplayID, screenFrame: CGRect, mode: OverlayMode,
         controller: OverlayController) {
        self.image = image
        self.displayID = displayID
        self.screenFrame = screenFrame
        self.mode = mode
        self.controller = controller
        self.scale = frame.width > 0 ? CGFloat(image.width) / frame.width : 1
        backdrop = NSImage(cgImage: image, size: frame.size)
        super.init(frame: frame)
        refreshLanguage()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }

    /// Capture and Pin select + annotate (Windows `Annotating()`).
    var annotates: Bool { mode == .capture || mode == .pin }

    private var currentWidth: CGFloat { Theme.strokeWidths[widthIndex] }

    // MARK: Layout

    func refreshLanguage() {
        dock?.rebuild(activeTool: tool, color: currentColor)
        colorPopover?.rebuild(color: currentColor, widthIndex: widthIndex)
        emojiPopover?.rebuild(selected: stamp)
        rebuildHint()
        layoutChrome()
    }

    private func rebuildHint() {
        hint?.removeFromSuperview()
        hint = nil
        let text: S
        switch mode {
        case .capture, .pin: text = .ovHint
        case .ocr: text = .ocrHint
        case .video: text = .ovVideoHint
        case .colorPicker: text = .ovColorHint
        }
        let label = UIFactory.label(L(text), font: Theme.font(12, .medium), color: Theme.text)
        let box = RoundedBox(frame: NSRect(x: 0, y: 0, width: label.frame.width + 28, height: 32),
                             fill: Theme.surface.withAlphaComponent(0.92), radius: 16)
        label.setFrameOrigin(NSPoint(x: 14, y: (32 - label.frame.height) / 2))
        box.addSubview(label)
        box.setFrameOrigin(NSPoint(x: max(8, (bounds.width - box.frame.width) / 2), y: 24))
        addSubview(box)
        hint = box
        hint?.isHidden = selection != nil
    }

    private func layoutChrome() {
        hint?.isHidden = selection != nil
        guard let sel = selection, let dock else { return }
        let size = dock.frame.size
        var x = min(sel.maxX - size.width, bounds.width - size.width - 8)
        x = max(8, x)
        var y = sel.maxY + 10
        if y + size.height > bounds.height - 8 {
            y = sel.minY - size.height - 10
            if y < 8 { y = max(8, sel.maxY - size.height - 10) }
        }
        dock.setFrameOrigin(NSPoint(x: x, y: y))
        let anchors: [(NSView?, NSView?)] = [(colorPopover, dock.colorButton), (emojiPopover, dock.toolButtons[.stamp])]
        for case let (popover?, button) in anchors {
            let anchor = button.map { dock.convert($0.frame, to: self) } ?? dock.frame
            var px = min(max(8, anchor.midX - popover.frame.width / 2), bounds.width - popover.frame.width - 8)
            px = max(8, px)
            var py = dock.frame.maxY + 8
            if py + popover.frame.height > bounds.height - 8 { py = dock.frame.minY - popover.frame.height - 8 }
            popover.setFrameOrigin(NSPoint(x: px, y: max(8, py)))
        }
    }

    private func showDock() {
        guard mode != .ocr, mode != .colorPicker else { return }
        if dock == nil {
            let newDock = AnnotationDock(kind: mode == .video ? .record : .annotate, delegate: self)
            newDock.rebuild(activeTool: tool, color: currentColor)
            addSubview(newDock)
            dock = newDock
        }
        layoutChrome()
    }

    private func hideDock() {
        closePopovers()
        dock?.removeFromSuperview()
        dock = nil
    }

    func clearSelection() {
        commitText()
        selection = nil
        annotations.removeAll()
        draft = nil
        drag = .none
        hideDock()
        layoutChrome()
        needsDisplay = true
    }

    /// Releases the dock and popover before the window closes.
    func teardown() {
        hideDock()
        if colorPanelOpen {
            colorPanelOpen = false
            NSColorPanel.shared.setTarget(nil)
            NSColorPanel.shared.setAction(nil)
            NSColorPanel.shared.orderOut(nil)
        }
        restoreLevel()
        hint?.removeFromSuperview()
        hint = nil
    }

    // MARK: Mouse

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    override func resetCursorRects() {
        addCursorRect(bounds, cursor: .crosshair)
    }

    override func mouseMoved(with event: NSEvent) {
        mouse = convert(event.locationInWindow, from: nil)
        needsDisplay = true
    }

    override func mouseExited(with event: NSEvent) {
        mouse = nil
        needsDisplay = true
    }

    override func mouseDown(with event: NSEvent) {
        let p = clampToBounds(convert(event.locationInWindow, from: nil))
        mouse = p
        commitText()
        closePopovers()
        restoreLevel()
        if mode == .colorPicker {
            copyColorUnderMouse()
            return
        }
        guard let sel = selection else {
            beginSelecting(at: p)
            return
        }
        if annotates, event.clickCount == 2, sel.contains(p) {
            primaryAction()
            return
        }
        guard annotates else {
            if sel.contains(p) {
                drag = .movingSelection(start: p, original: sel, originalAnnotations: annotations)
            } else {
                beginSelecting(at: p)
            }
            return
        }
        switch tool {
        case .select:
            if let index = annotations.lastIndex(where: { $0.hitTest(p) }) {
                drag = .movingAnnotation(index: index, last: p)
            } else if sel.contains(p) {
                drag = .movingSelection(start: p, original: sel, originalAnnotations: annotations)
            } else {
                beginSelecting(at: p)
            }
        case .text:
            guard sel.contains(p) else { return }
            annotations.append(Annotation(tool: .text, color: currentColor, width: currentWidth, points: [p]))
            editingText = annotations.count - 1
        case .stamp:
            guard sel.contains(p) else { return }
            annotations.append(Annotation(tool: .stamp, color: currentColor, width: currentWidth, points: [p], text: stamp))
        case .arrow, .rect, .pen, .highlighter:
            guard sel.contains(p) else { return }
            let points = (tool == .arrow || tool == .rect) ? [p, p] : [p]
            draft = Annotation(tool: tool, color: currentColor, width: currentWidth, points: points)
            drag = .drawing
        }
        needsDisplay = true
    }

    override func mouseDragged(with event: NSEvent) {
        let p = clampToBounds(convert(event.locationInWindow, from: nil))
        mouse = p
        switch drag {
        case .none:
            break
        case .selecting(let anchor):
            selection = CGRect(x: min(anchor.x, p.x), y: min(anchor.y, p.y), width: abs(p.x - anchor.x), height: abs(p.y - anchor.y))
        case .movingSelection(let start, let original, let originalAnnotations):
            var dx = p.x - start.x, dy = p.y - start.y
            dx = min(max(dx, -original.minX), bounds.width - original.maxX)
            dy = min(max(dy, -original.minY), bounds.height - original.maxY)
            selection = original.offsetBy(dx: dx, dy: dy)
            annotations = originalAnnotations.map { annotation in
                var moved = annotation
                moved.offset(by: dx, dy)
                return moved
            }
            layoutChrome()
        case .movingAnnotation(let index, let last):
            guard annotations.indices.contains(index) else { break }
            annotations[index].offset(by: p.x - last.x, p.y - last.y)
            drag = .movingAnnotation(index: index, last: p)
        case .drawing:
            guard var current = draft, let sel = selection else { break }
            let q = CGPoint(x: min(max(p.x, sel.minX), sel.maxX), y: min(max(p.y, sel.minY), sel.maxY))
            if current.tool == .arrow || current.tool == .rect {
                current.points[1] = q
            } else if let last = current.points.last, hypot(q.x - last.x, q.y - last.y) >= 1 {
                current.points.append(q)
            }
            draft = current
        }
        needsDisplay = true
    }

    override func mouseUp(with event: NSEvent) {
        switch drag {
        case .selecting:
            if let sel = selection, sel.width >= 4, sel.height >= 4 {
                selection = sel.integral.intersection(bounds)
            } else {
                selection = bounds   // a click takes the whole display
            }
            drag = .none
            if mode == .ocr {
                finishOCR()
                return
            }
            showDock()
        case .drawing:
            if let finished = draft, finished.isMeaningful { annotations.append(finished) }
            draft = nil
            drag = .none
        default:
            drag = .none
        }
        layoutChrome()
        needsDisplay = true
    }

    override func rightMouseDown(with event: NSEvent) {
        controller?.finish(.cancelled)
    }

    private func beginSelecting(at p: CGPoint) {
        clearSelection()
        drag = .selecting(anchor: p)
        selection = CGRect(origin: p, size: .zero)
        controller?.selectionStarted(in: self)
        layoutChrome()
    }

    private func clampToBounds(_ p: CGPoint) -> CGPoint {
        CGPoint(x: min(max(p.x, 0), bounds.width), y: min(max(p.y, 0), bounds.height))
    }

    // MARK: Keyboard

    override func keyDown(with event: NSEvent) {
        if let index = editingText {
            editText(index, with: event)
            return
        }
        let command = event.modifierFlags.contains(.command)
        let key = event.charactersIgnoringModifiers?.lowercased() ?? ""
        switch Int(event.keyCode) {
        case kVK_Escape:
            if colorPopover != nil || emojiPopover != nil { closePopovers() } else { controller?.finish(.cancelled) }
        case kVK_Return, kVK_ANSI_KeypadEnter:
            primaryAction()
        default:
            if command && key == "c" { copyAndClose() }
            else if command && key == "s" { saveAndClose() }
            else if command && key == "z" { undo() }
            else if !command && tool == .stamp, takeStamp(event.characters ?? "") { return }
            else if !command && key == "c" { copyColorUnderMouse() }
            else { super.keyDown(with: event) }
        }
    }

    /// A typed non-ASCII character (emoji) becomes the stamp; ASCII keys stay shortcuts.
    fileprivate func takeStamp(_ text: String) -> Bool {
        guard let last = text.last, !last.isASCII, !last.unicodeScalars.contains(where: {
            CharacterSet.controlCharacters.contains($0) || CharacterSet.whitespacesAndNewlines.contains($0)
        }) else { return false }
        stamp = String(last)
        emojiPopover?.rebuild(selected: stamp)
        closePopovers()
        restoreLevel()
        return true
    }

    private func editText(_ index: Int, with event: NSEvent) {
        guard annotations.indices.contains(index) else {
            editingText = nil
            return
        }
        switch Int(event.keyCode) {
        case kVK_Escape:
            commitText()
        case kVK_Return, kVK_ANSI_KeypadEnter:
            if event.modifierFlags.contains(.shift) { annotations[index].text.append("\n") } else { commitText() }
        case kVK_Delete:
            if !annotations[index].text.isEmpty { annotations[index].text.removeLast() }
        default:
            if event.modifierFlags.contains(.command) { return }
            let typed = (event.characters ?? "").filter { ch in
                !ch.unicodeScalars.contains { CharacterSet.controlCharacters.contains($0) }
            }
            annotations[index].text.append(contentsOf: typed)
        }
        needsDisplay = true
    }

    var editingTextIndex: Int? { editingText }

    fileprivate func appendToEditedText(_ index: Int, _ text: String) {
        guard annotations.indices.contains(index) else { return }
        annotations[index].text.append(contentsOf: text.filter { ch in
            !ch.unicodeScalars.contains { CharacterSet.controlCharacters.contains($0) }
        })
        needsDisplay = true
    }

    private func commitText() {
        guard let index = editingText else { return }
        editingText = nil
        if annotations.indices.contains(index), annotations[index].text.isEmpty { annotations.remove(at: index) }
        needsDisplay = true
    }

    private func primaryAction() {
        switch mode {
        case .capture: if selection != nil { copyAndClose() }
        case .pin: if selection != nil { pinAndClose() }
        case .video: if selection != nil { startRecording() }
        case .ocr, .colorPicker: break
        }
    }

    // MARK: Actions

    /// The selection with its annotations at native resolution.
    func composedImage() -> CGImage? {
        guard let sel = selection else { return nil }
        commitText()
        return AnnotationRenderer.render(image: image, selection: sel, scale: scale, annotations: annotations)
    }

    private func copyAndClose() {
        guard annotates, let sel = selection, let composed = composedImage() else { return }
        if Output.copy(image: composed, pointSize: sel.size) {
            Toast.shared.show(L(.toastCopiedTitle), L(.toastCopiedText))
        } else {
            Toast.shared.show(L(.toastClipboardFailed), accent: Theme.stop)
        }
        controller?.finish(.done)
    }

    private func saveAndClose() {
        guard annotates, let sel = selection, let composed = composedImage() else { return }
        let settings = controller?.settings ?? OverlaySettings(saveFolder: AppConfig.defaultSaveFolder, copyOnSave: false)
        if let url = Output.savePNG(composed, folder: settings.saveFolder) {
            if settings.copyOnSave { Output.copy(image: composed, pointSize: sel.size) }
            Toast.shared.show(L(.toastSavedTitle), url.lastPathComponent)
        } else {
            Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop)
        }
        controller?.finish(.done)
    }

    private func pinAndClose() {
        guard annotates, let sel = selection, let composed = composedImage() else { return }
        PinWindow.create(image: composed, frame: globalRect(of: sel),
                         saveFolder: controller?.settings.saveFolder ?? AppConfig.defaultSaveFolder)
        controller?.finish(.done)
    }

    private func startRecording() {
        guard mode == .video, let sel = selection else { return }
        let area = RecordingArea(displayID: displayID, sourceRect: sel, globalRect: globalRect(of: sel),
                                 scale: scale, screenFrame: screenFrame)
        controller?.finish(.record(area))
    }

    private func finishOCR() {
        guard let sel = selection,
              let crop = AnnotationRenderer.render(image: image, selection: sel, scale: scale, annotations: []) else {
            controller?.finish(.cancelled)
            return
        }
        controller?.finish(.ocr(crop))
    }

    /// Copies the HEX colour under the pointer and closes.
    private func copyColorUnderMouse() {
        guard let m = mouse, let color = colorAt(m) else { return }
        let hex = color.hexString
        Output.copy(text: hex)
        Toast.shared.show(L(.toastColorCopiedTitle), hex, accent: color)
        controller?.finish(.done)
    }

    func colorAt(_ point: CGPoint) -> NSColor? {
        PixelSampler.color(in: image, x: Int(point.x * scale), y: Int(point.y * scale))
    }

    private func undo() {
        commitText()
        if !annotations.isEmpty { annotations.removeLast() }
        needsDisplay = true
    }

    /// View rect (top-left origin) → AppKit global rect.
    func globalRect(of rect: CGRect) -> CGRect {
        CGRect(x: screenFrame.minX + rect.minX, y: screenFrame.maxY - rect.maxY, width: rect.width, height: rect.height)
    }

    private func toggleColorPopover() {
        if colorPopover != nil {
            closePopovers()
            return
        }
        closePopovers()
        let popover = ColorPickerPopover(color: currentColor, widthIndex: widthIndex)
        popover.onColor = { [weak self] color in
            self?.setColor(color)
        }
        popover.onCustom = { [weak self] in
            self?.openColorPanel()
        }
        popover.onWidth = { [weak self] index in
            self?.widthIndex = index
        }
        addSubview(popover)
        colorPopover = popover
        layoutChrome()
    }

    private func toggleEmojiPopover() {
        if emojiPopover != nil {
            closePopovers()
            return
        }
        closePopovers()
        let popover = EmojiPopover(selected: stamp)
        popover.onEmoji = { [weak self] emoji in
            guard let self else { return }
            self.stamp = emoji
            self.closePopovers()
        }
        popover.onMore = { [weak self] in
            self?.openCharacterViewer()
        }
        addSubview(popover)
        emojiPopover = popover
        layoutChrome()
    }

    private func closePopovers() {
        colorPopover?.removeFromSuperview()
        colorPopover = nil
        emojiPopover?.removeFromSuperview()
        emojiPopover = nil
    }

    private func setColor(_ color: NSColor) {
        currentColor = color
        dock?.setColor(color)
        colorPopover?.select(color)
        recolorEditedText()
    }

    /// System colour panel (wheel, sliders, HEX field) above the screen-saver-level overlay.
    private func openColorPanel() {
        guard !AppEnv.headless else { return }
        let panel = NSColorPanel.shared
        panel.showsAlpha = false
        panel.isContinuous = true
        panel.mode = .wheel
        panel.color = currentColor
        panel.level = NSWindow.Level(rawValue: NSWindow.Level.screenSaver.rawValue + 1)
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
        panel.setTarget(self)
        panel.setAction(#selector(colorPanelChanged(_:)))
        colorPanelOpen = true
        panel.makeKeyAndOrderFront(nil)
    }

    @objc private func colorPanelChanged(_ sender: NSColorPanel) {
        guard let rgb = sender.color.usingColorSpace(.sRGB) else { return }
        setColor(rgb)
        needsDisplay = true
    }

    /// macOS Character Viewer. Its window is not above screen-saver level, so the overlays step down to floating
    /// until an emoji arrives (or the next click / close).
    private func openCharacterViewer() {
        tool = .stamp
        dock?.setActive(.stamp)
        closePopovers()
        guard !AppEnv.headless else { return }
        for case let panel as OverlayPanel in NSApp.windows { panel.level = .floating }
        window?.makeFirstResponder(self)
        NSApp.orderFrontCharacterPalette(nil)
    }

    private func restoreLevel() {
        for case let panel as OverlayPanel in NSApp.windows where panel.level != .screenSaver { panel.level = .screenSaver }
    }

    private func recolorEditedText() {
        guard let index = editingText, annotations.indices.contains(index) else { return }
        annotations[index].color = currentColor
        needsDisplay = true
    }

    // MARK: Dock

    func dock(_ dock: AnnotationDock, selected tool: AnnotationTool) {
        commitText()
        self.tool = tool
        if tool == .stamp { toggleEmojiPopover() } else { closePopovers() }
    }

    func dock(_ dock: AnnotationDock, command: AnnotationDock.Command, sender: NSView) {
        switch command {
        case .colors: toggleColorPopover()
        case .undo: undo()
        case .pin: pinAndClose()
        case .save: saveAndClose()
        case .cancel: controller?.finish(.cancelled)
        case .copy: copyAndClose()
        case .record: startRecording()
        }
    }

    // MARK: Drawing

    override func draw(_ dirtyRect: NSRect) {
        backdrop.draw(in: bounds, from: .zero, operation: .copy, fraction: 1, respectFlipped: true, hints: nil)
        Theme.dim.setFill()
        if let sel = selection, sel.width > 0, sel.height > 0 {
            let shade = NSBezierPath(rect: bounds)
            shade.append(NSBezierPath(rect: sel))
            shade.windingRule = .evenOdd
            shade.fill()

            NSGraphicsContext.saveGraphicsState()
            NSBezierPath(rect: sel).setClip()
            for (index, annotation) in annotations.enumerated() { annotation.draw(caret: index == editingText) }
            draft?.draw(caret: false)
            NSGraphicsContext.restoreGraphicsState()

            let border = NSBezierPath(rect: sel.insetBy(dx: -0.5, dy: -0.5))
            border.lineWidth = 1
            Theme.coral.setStroke()
            border.stroke()
            drawHandles(sel)
            drawSizePill(sel)
        } else {
            NSBezierPath(rect: bounds).fill()
        }
        if let m = mouse, showsLoupe {
            drawCrosshair(at: m)
            drawLoupe(at: m)
        }
    }

    private var showsLoupe: Bool {
        if mode == .colorPicker { return true }
        if case .selecting = drag { return true }
        return selection == nil
    }

    private func drawHandles(_ sel: CGRect) {
        guard !annotates || tool == .select else { return }
        Theme.coral.setFill()
        for p in [CGPoint(x: sel.minX, y: sel.minY), CGPoint(x: sel.maxX, y: sel.minY),
                  CGPoint(x: sel.minX, y: sel.maxY), CGPoint(x: sel.maxX, y: sel.maxY)] {
            NSBezierPath(ovalIn: CGRect(x: p.x - 3.5, y: p.y - 3.5, width: 7, height: 7)).fill()
        }
    }

    private func drawSizePill(_ sel: CGRect) {
        let text = "\(Int((sel.width * scale).rounded())) × \(Int((sel.height * scale).rounded()))" as NSString
        let attrs: [NSAttributedString.Key: Any] = [.font: Theme.mono(11, .semibold), .foregroundColor: Theme.text]
        let size = text.size(withAttributes: attrs)
        let pill = CGSize(width: size.width + 16, height: 22)
        var origin = CGPoint(x: sel.minX, y: sel.minY - pill.height - 6)
        if origin.y < 4 { origin.y = sel.minY + 6; origin.x = sel.minX + 6 }
        origin.x = min(max(4, origin.x), bounds.width - pill.width - 4)
        let rect = CGRect(origin: origin, size: pill)
        Theme.surface.withAlphaComponent(0.92).setFill()
        NSBezierPath(roundedRect: rect, xRadius: 11, yRadius: 11).fill()
        text.draw(at: CGPoint(x: rect.minX + 8, y: rect.minY + (pill.height - size.height) / 2), withAttributes: attrs)
    }

    private func drawCrosshair(at p: CGPoint) {
        let path = NSBezierPath()
        path.move(to: CGPoint(x: 0, y: p.y.rounded() + 0.5))
        path.line(to: CGPoint(x: bounds.width, y: p.y.rounded() + 0.5))
        path.move(to: CGPoint(x: p.x.rounded() + 0.5, y: 0))
        path.line(to: CGPoint(x: p.x.rounded() + 0.5, y: bounds.height))
        path.lineWidth = 1
        Theme.coral.withAlphaComponent(0.75).setStroke()
        path.stroke()
    }

    private func drawLoupe(at p: CGPoint) {
        let cells = OverlayView.loupeCells
        let side = CGFloat(cells) * OverlayView.loupeCell
        let px = Int(p.x * scale), py = Int(p.y * scale)
        let half = cells / 2
        let region = CGRect(x: px - half, y: py - half, width: cells, height: cells)
        let full = CGRect(x: 0, y: 0, width: image.width, height: image.height)
        guard let crop = image.cropping(to: region.intersection(full)) else { return }
        var origin = CGPoint(x: p.x + 20, y: p.y + 20)
        if origin.x + side > bounds.width - 4 { origin.x = p.x - 20 - side }
        if origin.y + side + 26 > bounds.height - 4 { origin.y = p.y - 20 - side - 26 }
        let box = CGRect(origin: origin, size: CGSize(width: side, height: side))

        NSGraphicsContext.saveGraphicsState()
        let clip = NSBezierPath(roundedRect: box, xRadius: 8, yRadius: 8)
        clip.setClip()
        NSColor.black.setFill()
        NSBezierPath(rect: box).fill()
        // Place the (possibly edge-clipped) crop where its pixels belong inside the 15 × 15 grid.
        let visible = region.intersection(full)
        let cell = OverlayView.loupeCell
        let dest = CGRect(x: box.minX + (visible.minX - region.minX) * cell, y: box.minY + (visible.minY - region.minY) * cell,
                          width: visible.width * cell, height: visible.height * cell)
        NSGraphicsContext.current?.imageInterpolation = .none
        NSImage(cgImage: crop, size: dest.size).draw(in: dest, from: .zero, operation: .copy, fraction: 1,
                                                     respectFlipped: true, hints: nil)
        NSGraphicsContext.restoreGraphicsState()

        let center = CGRect(x: box.minX + CGFloat(half) * cell, y: box.minY + CGFloat(half) * cell, width: cell, height: cell)
        let mark = NSBezierPath(rect: center.insetBy(dx: -0.5, dy: -0.5))
        mark.lineWidth = 1
        NSColor.white.setStroke()
        mark.stroke()
        let frame = NSBezierPath(roundedRect: box.insetBy(dx: 0.5, dy: 0.5), xRadius: 8, yRadius: 8)
        frame.lineWidth = 1
        Theme.coral.setStroke()
        frame.stroke()

        guard let color = colorAt(p) else { return }
        let hex = color.hexString as NSString
        let attrs: [NSAttributedString.Key: Any] = [.font: Theme.mono(11, .semibold), .foregroundColor: Theme.text]
        let size = hex.size(withAttributes: attrs)
        let label = CGRect(x: box.minX, y: box.maxY + 4, width: side, height: 22)
        Theme.surface.withAlphaComponent(0.95).setFill()
        NSBezierPath(roundedRect: label, xRadius: 6, yRadius: 6).fill()
        color.setFill()
        NSBezierPath(roundedRect: CGRect(x: label.minX + 6, y: label.minY + 6, width: 10, height: 10), xRadius: 3, yRadius: 3).fill()
        hex.draw(at: CGPoint(x: label.minX + 22, y: label.minY + (22 - size.height) / 2), withAttributes: attrs)
    }

    // MARK: Selftest hooks

    func testSelect(_ rect: CGRect) {
        selection = rect
        showDock()
        needsDisplay = true
    }

    func testAdd(_ annotation: Annotation) {
        annotations.append(annotation)
    }

    func testOpenColors() {
        if colorPopover == nil { toggleColorPopover() }
    }

    func testOpenEmoji() {
        if emojiPopover == nil { toggleEmojiPopover() }
    }

    func testSetMouse(_ point: CGPoint?) {
        mouse = point
    }
}

/// Text input client only so the macOS Character Viewer (emoji picker) can deliver its pick: an emoji becomes the
/// stamp, or is typed into the text being edited. Keys still arrive through `keyDown` (no `interpretKeyEvents`).
extension OverlayView: NSTextInputClient {
    func insertText(_ string: Any, replacementRange: NSRange) {
        let text = (string as? NSAttributedString)?.string ?? (string as? String) ?? ""
        if let index = editingTextIndex {
            appendToEditedText(index, text)
        } else if tool == .stamp {
            _ = takeStamp(text)
        }
    }

    func setMarkedText(_ string: Any, selectedRange: NSRange, replacementRange: NSRange) {}
    func unmarkText() {}
    func selectedRange() -> NSRange { NSRange(location: NSNotFound, length: 0) }
    func markedRange() -> NSRange { NSRange(location: NSNotFound, length: 0) }
    func hasMarkedText() -> Bool { false }
    func attributedSubstring(forProposedRange range: NSRange, actualRange: NSRangePointer?) -> NSAttributedString? { nil }
    func validAttributesForMarkedText() -> [NSAttributedString.Key] { [] }
    func characterIndex(for point: NSPoint) -> Int { NSNotFound }

    func firstRect(forCharacterRange range: NSRange, actualRange: NSRangePointer?) -> NSRect {
        let anchor = mouse ?? CGPoint(x: bounds.midX, y: bounds.midY)
        let rect = convert(NSRect(x: anchor.x, y: anchor.y, width: 1, height: 20), to: nil)
        return window?.convertToScreen(rect) ?? .zero
    }
}
