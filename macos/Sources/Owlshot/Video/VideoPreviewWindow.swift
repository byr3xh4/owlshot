import AppKit
import AVKit
import UniformTypeIdentifiers

/// Post-recording preview: inline AVPlayer controls, plus Delete, Show in Finder, Copy Video and Save As… (mint).
/// The recording is already saved in the output folder; Save As… copies it elsewhere.
@MainActor
final class VideoPreviewWindow: NSObject, NSWindowDelegate {
    let window: NSWindow
    let root: FlippedView
    let url: URL
    private let videoSize: CGSize
    private let player: AVPlayer
    private let playerView: AVPlayerView
    var onClose: ((VideoPreviewWindow) -> Void)?

    init(url: URL, videoSize: CGSize) {
        self.url = url
        self.videoSize = videoSize
        root = FlippedView()
        player = AVPlayer(url: url)
        playerView = AVPlayerView()
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 720, height: 480),
                          styleMask: [.titled, .closable, .miniaturizable, .fullSizeContentView], backing: .buffered, defer: false)
        super.init()
        window.isReleasedWhenClosed = false
        window.titlebarAppearsTransparent = true
        window.titleVisibility = .hidden
        window.backgroundColor = Theme.bg
        window.appearance = NSAppearance(named: .darkAqua)
        window.isMovableByWindowBackground = true
        window.delegate = self
        window.contentView = root
        playerView.player = player
        playerView.controlsStyle = .inline
        playerView.wantsLayer = true
        playerView.layer?.cornerRadius = 10
        playerView.layer?.masksToBounds = true
        refresh()
        window.center()
    }

    func show() {
        guard !AppEnv.headless else { return }
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
    }

    func close() {
        window.close()
    }

    func windowWillClose(_ notification: Notification) {
        player.pause()
        player.replaceCurrentItem(with: nil)
        onClose?(self)
    }

    /// Lays out for the current language; the window grows so every button fits.
    func refresh() {
        window.title = L(.pvTitle)
        root.subviews.filter { $0 !== playerView }.forEach { $0.removeFromSuperview() }
        let pad: CGFloat = 16, gap: CGFloat = 8, header: CGFloat = 44, footer: CGFloat = 62

        let title = UIFactory.label(L(.pvTitle), font: Theme.font(14, .semibold))
        let name = UIFactory.label(url.lastPathComponent, font: Theme.font(11.5), color: Theme.textMuted)
        name.identifier = LayoutAudit.mayTruncate
        name.lineBreakMode = .byTruncatingMiddle

        func secondary(_ id: S, _ action: Selector, color: NSColor = Theme.text) -> PillButton {
            PillButton(title: L(id), fill: Theme.surfaceHi, titleColor: color, target: self, action: action)
        }
        let delete = secondary(.pvDelete, #selector(deleteVideo), color: Theme.stop)
        let finder = secondary(.pvOpenFolder, #selector(showInFinder))
        let copy = secondary(.pvCopy, #selector(copyVideo))
        let save = PillButton(title: L(.pvSaveAs), fill: Theme.mint, titleColor: NSColor(hex: 0x0B1A12),
                              target: self, action: #selector(saveAs))
        let right = [finder, copy, save]
        let buttonsWidth = delete.frame.width + 24 + right.reduce(0) { $0 + $1.frame.width } + gap * CGFloat(right.count - 1)

        let aspect = videoSize.width > 0 && videoSize.height > 0 ? videoSize.width / videoSize.height : 16.0 / 9.0
        var videoWidth = min(880, max(480, videoSize.width / 2))
        var videoHeight = videoWidth / aspect
        if videoHeight > 520 {
            videoHeight = 520
            videoWidth = videoHeight * aspect
        }
        let width = ceil(max(videoWidth + pad * 2, pad + buttonsWidth + pad, 80 + title.frame.width + 160 + pad))
        let height = ceil(header + videoHeight + footer)
        resizeKeepingTopLeft(to: NSSize(width: width, height: height))

        title.setFrameOrigin(NSPoint(x: 80, y: (header - title.frame.height) / 2))
        let nameX = title.frame.maxX + 12
        name.frame = NSRect(x: nameX, y: (header - name.frame.height) / 2,
                            width: max(40, min(name.frame.width, width - pad - nameX)), height: name.frame.height)
        root.addSubview(title)
        root.addSubview(name)

        playerView.frame = NSRect(x: (width - videoWidth) / 2, y: header, width: videoWidth, height: videoHeight)
        if playerView.superview == nil { root.addSubview(playerView) }

        let rowY = height - (footer + PillButton.height) / 2
        delete.setFrameOrigin(NSPoint(x: pad, y: rowY))
        root.addSubview(delete)
        var x = width - pad
        for button in right.reversed() {
            x -= button.frame.width
            button.setFrameOrigin(NSPoint(x: x, y: rowY))
            root.addSubview(button)
            x -= gap
        }
    }

    private func resizeKeepingTopLeft(to size: NSSize) {
        let old = window.frame
        var frame = window.frameRect(forContentRect: NSRect(origin: .zero, size: size))
        frame.origin = NSPoint(x: old.minX, y: old.maxY - frame.height)
        window.setFrame(frame, display: true)
        root.frame = NSRect(origin: .zero, size: size)
    }

    // MARK: Actions

    @objc private func saveAs() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.mpeg4Movie]
        panel.nameFieldStringValue = url.lastPathComponent
        let source = url
        panel.beginSheetModal(for: window) { response in
            guard response == .OK, let target = panel.url else { return }
            do {
                if FileManager.default.fileExists(atPath: target.path) { try FileManager.default.removeItem(at: target) }
                try FileManager.default.copyItem(at: source, to: target)
                Toast.shared.show(L(.toastRecSavedTitle), L(.pvSavedText) + target.lastPathComponent)
            } catch {
                Toast.shared.show(L(.toastSaveFailed), accent: Theme.stop)
            }
        }
    }

    @objc private func copyVideo() {
        if Output.copy(file: url) {
            Toast.shared.show(L(.toastCopiedTitle), L(.pvCopiedText))
        } else {
            Toast.shared.show(L(.toastClipboardFailed), accent: Theme.stop)
        }
    }

    @objc private func showInFinder() {
        NSWorkspace.shared.activateFileViewerSelecting([url])
    }

    @objc private func deleteVideo() {
        player.pause()
        player.replaceCurrentItem(with: nil)
        do {
            try FileManager.default.trashItem(at: url, resultingItemURL: nil)
            close()
        } catch {
            Toast.shared.show(L(.pvDeleteFailed), accent: Theme.stop)
        }
    }
}
