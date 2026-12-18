import AppKit
import UniformTypeIdentifiers

/// Dark OCR result editor: editable text, Join Lines / Clean Spaces / UPPERCASE / lowercase,
/// Save .txt and a mint Copy Text (⌘Return) that copies and closes. Esc closes.
@MainActor
final class OcrEditorWindow: NSObject, NSWindowDelegate {
    let window: NSWindow
    let root: FlippedView
    let textView: EditorTextView
    private let scroll: NSScrollView
    private var saveFolder: String
    var onClose: ((OcrEditorWindow) -> Void)?

    private static let height: CGFloat = 440
    private static let minWidth: CGFloat = 620

    init(text: String, saveFolder: String) {
        self.saveFolder = saveFolder
        root = FlippedView()
        textView = EditorTextView()
        scroll = NSScrollView()
        // Non-activating panel: it becomes key (Backspace, Return, arrows, ⌘ shortcuts reach the text view) even when
        // macOS declines to activate this menu bar app.
        let panel = OcrEditorPanel(contentRect: NSRect(x: 0, y: 0, width: OcrEditorWindow.minWidth, height: OcrEditorWindow.height),
                                   styleMask: [.titled, .closable, .miniaturizable, .fullSizeContentView, .nonactivatingPanel],
                                   backing: .buffered, defer: false)
        panel.hidesOnDeactivate = false
        panel.becomesKeyOnlyIfNeeded = false
        window = panel
        super.init()
        window.isReleasedWhenClosed = false
        window.titlebarAppearsTransparent = true
        window.titleVisibility = .hidden
        window.title = L(.ocrEditor)
        window.backgroundColor = Theme.bg
        window.appearance = NSAppearance(named: .darkAqua)
        window.isMovableByWindowBackground = true
        window.delegate = self
        window.contentView = root

        scroll.hasVerticalScroller = true
        scroll.borderType = .noBorder
        scroll.drawsBackground = true
        scroll.backgroundColor = Theme.surface
        scroll.wantsLayer = true
        scroll.layer?.cornerRadius = 10
        textView.isRichText = false
        textView.allowsUndo = true
        textView.font = Theme.font(14)
        textView.textColor = Theme.text
        textView.backgroundColor = Theme.surface
        textView.insertionPointColor = Theme.coral
        textView.textContainerInset = NSSize(width: 10, height: 10)
        textView.isVerticallyResizable = true
        textView.isHorizontallyResizable = false
        textView.autoresizingMask = [.width]
        textView.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        textView.textContainer?.widthTracksTextView = true
        textView.string = OcrText.normalize(text)
        textView.isAutomaticQuoteSubstitutionEnabled = false
        textView.isAutomaticDashSubstitutionEnabled = false
        textView.isAutomaticTextReplacementEnabled = false
        textView.onEscape = { [weak self] in self?.close() }
        scroll.documentView = textView

        refresh()
        window.center()
    }

    func show() {
        guard !AppEnv.headless else { return }
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(textView)
    }

    func close() {
        window.close()
    }

    func windowWillClose(_ notification: Notification) {
        onClose?(self)
    }

    /// Lays everything out for the current language; the window grows so no label is cut.
    func refresh() {
        window.title = L(.ocrEditor)
        root.subviews.filter { $0 !== scroll }.forEach { $0.removeFromSuperview() }
        let pad: CGFloat = 16, gap: CGFloat = 8

        let title = UIFactory.label(L(.ocrEditor), font: Theme.font(14, .semibold))
        let hint = UIFactory.label(L(.ocrEditorHint), font: Theme.font(11.5), color: Theme.textMuted)

        func secondary(_ id: S, _ action: Selector) -> PillButton {
            PillButton(title: L(id), fill: Theme.surfaceHi, titleColor: Theme.text, target: self, action: action)
        }
        let left = [secondary(.ocrJoin, #selector(joinLines)), secondary(.ocrClean, #selector(cleanSpaces)),
                    secondary(.ocrUpper, #selector(upper)), secondary(.ocrLower, #selector(lower))]
        let save = secondary(.ocrSaveTxt, #selector(saveText))
        let copy = PillButton(title: L(.ocrCopy), fill: Theme.mint, titleColor: NSColor(hex: 0x0B1A12),
                              target: self, action: #selector(copyText))
        copy.keyEquivalent = "\r"
        copy.keyEquivalentModifierMask = .command

        let leftWidth = left.reduce(0) { $0 + $1.frame.width } + gap * CGFloat(left.count - 1)
        let rightWidth = save.frame.width + gap + copy.frame.width
        let width = ceil(max(OcrEditorWindow.minWidth, pad + leftWidth + 24 + rightWidth + pad,
                             80 + title.frame.width + 24 + hint.frame.width + pad))
        let height = OcrEditorWindow.height
        resizeKeepingTopLeft(to: NSSize(width: width, height: height))

        title.setFrameOrigin(NSPoint(x: 80, y: (44 - title.frame.height) / 2))
        hint.setFrameOrigin(NSPoint(x: width - pad - hint.frame.width, y: (44 - hint.frame.height) / 2))
        root.addSubview(title)
        root.addSubview(hint)

        scroll.frame = NSRect(x: pad, y: 48, width: width - pad * 2, height: height - 48 - 60)
        textView.frame = NSRect(origin: .zero, size: scroll.contentSize)
        textView.minSize = NSSize(width: 0, height: scroll.contentSize.height)
        if scroll.superview == nil { root.addSubview(scroll) }

        let rowY = height - 16 - PillButton.height
        var x = pad
        for button in left {
            button.setFrameOrigin(NSPoint(x: x, y: rowY))
            root.addSubview(button)
            x += button.frame.width + gap
        }
        copy.setFrameOrigin(NSPoint(x: width - pad - copy.frame.width, y: rowY))
        save.setFrameOrigin(NSPoint(x: copy.frame.minX - gap - save.frame.width, y: rowY))
        root.addSubview(save)
        root.addSubview(copy)
    }

    private func resizeKeepingTopLeft(to size: NSSize) {
        let old = window.frame
        var frame = window.frameRect(forContentRect: NSRect(origin: .zero, size: size))
        frame.origin = NSPoint(x: old.minX, y: old.maxY - frame.height)
        window.setFrame(frame, display: true)
        root.frame = NSRect(origin: .zero, size: size)
    }

    // MARK: Actions

    private func replaceText(_ transform: (String) -> String) {
        let current = textView.string
        let updated = transform(current)
        guard updated != current else { return }
        let range = NSRange(location: 0, length: (current as NSString).length)
        if textView.shouldChangeText(in: range, replacementString: updated) {
            textView.replaceCharacters(in: range, with: updated)
            textView.didChangeText()
        }
    }

    @objc private func joinLines() { replaceText(OcrText.joinLines) }
    @objc private func cleanSpaces() { replaceText(OcrText.cleanSpaces) }
    @objc private func upper() { replaceText { OcrText.upper($0, Strings.lang) } }
    @objc private func lower() { replaceText { OcrText.lower($0, Strings.lang) } }

    @objc private func copyText() {
        let text = textView.string
        if Output.copy(text: text) {
            Toast.shared.show(String(format: L(.ocrCopiedFmt), text.count))
        } else {
            Toast.shared.show(L(.toastClipboardFailed), accent: Theme.stop)
        }
        close()
    }

    @objc private func saveText() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.plainText]
        panel.nameFieldStringValue = Output.newURL(in: saveFolder, ext: "txt").lastPathComponent
        panel.directoryURL = URL(fileURLWithPath: (saveFolder as NSString).expandingTildeInPath, isDirectory: true)
        let text = textView.string
        panel.beginSheetModal(for: window) { response in
            guard response == .OK, let url = panel.url else { return }
            do {
                try text.write(to: url, atomically: true, encoding: .utf8)
                Toast.shared.show(L(.ocrSavedText), url.lastPathComponent)
            } catch {
                Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop)
            }
        }
    }
}

/// Titled panel that always takes key status (the editor must receive typing).
final class OcrEditorPanel: NSPanel {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
}

/// Text view that closes the editor on Esc (instead of opening completions).
final class EditorTextView: NSTextView {
    var onEscape: (() -> Void)?

    /// A menu bar app has no Edit menu, so ⌘A / ⌘C / ⌘V / ⌘X / ⌘Z / ⇧⌘Z are routed here by hand.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        let mods = event.modifierFlags.intersection([.command, .shift, .option, .control])
        guard window?.firstResponder === self, mods == .command || mods == [.command, .shift] else {
            return super.performKeyEquivalent(with: event)
        }
        switch (event.charactersIgnoringModifiers?.lowercased() ?? "", mods.contains(.shift)) {
        case ("a", false): selectAll(nil)
        case ("c", false): copy(nil)
        case ("v", false): paste(nil)
        case ("x", false): cut(nil)
        case ("z", false): undoManager?.undo()
        case ("z", true): undoManager?.redo()
        default: return super.performKeyEquivalent(with: event)
        }
        return true
    }

    override func cancelOperation(_ sender: Any?) {
        onEscape?()
    }

    override func complete(_ sender: Any?) {
        onEscape?()
    }
}
