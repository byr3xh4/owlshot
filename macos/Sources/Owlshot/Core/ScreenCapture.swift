import AppKit
import ImageIO
import ScreenCaptureKit
import UniformTypeIdentifiers

/// One display to snapshot, at its native pixel size.
struct DisplayTarget: Sendable {
    let id: CGDirectDisplayID
    let pixelWidth: Int
    let pixelHeight: Int
}

extension NSScreen {
    var displayID: CGDirectDisplayID? {
        (deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value
    }

    var captureTarget: DisplayTarget? {
        guard let id = displayID else { return nil }
        return DisplayTarget(id: id,
                             pixelWidth: Int((frame.width * backingScaleFactor).rounded()),
                             pixelHeight: Int((frame.height * backingScaleFactor).rounded()))
    }

    /// The screen under the mouse pointer.
    static var underMouse: NSScreen? {
        let point = NSEvent.mouseLocation
        return screens.first { NSMouseInRect(point, $0.frame, false) } ?? main
    }
}

/// Still captures through ScreenCaptureKit (`SCScreenshotManager`). Owlshot's own windows are always excluded.
enum ScreenCapture {
    static var hasPermission: Bool { CGPreflightScreenCaptureAccess() }

    /// Shows the macOS Screen Recording prompt (once); afterwards the user enables it in System Settings.
    static func requestPermission() {
        _ = CGRequestScreenCaptureAccess()
    }

    /// Captures every target; `completion` runs on the main thread with the images that succeeded.
    static func snapshot(_ targets: [DisplayTarget], completion: @escaping @MainActor ([CGDirectDisplayID: CGImage]) -> Void) {
        let box = SnapshotBox()
        SCShareableContent.getExcludingDesktopWindows(false, onScreenWindowsOnly: true) { content, _ in
            guard let content else {
                box.deliver(to: completion)
                return
            }
            let me = content.applications.filter { $0.processID == getpid() }
            let group = DispatchGroup()
            for target in targets {
                guard let display = content.displays.first(where: { $0.displayID == target.id }) else { continue }
                let filter = SCContentFilter(display: display, excludingApplications: me, exceptingWindows: [])
                let config = SCStreamConfiguration()
                config.width = target.pixelWidth
                config.height = target.pixelHeight
                config.showsCursor = false
                config.capturesAudio = false
                config.pixelFormat = kCVPixelFormatType_32BGRA
                group.enter()
                SCScreenshotManager.captureImage(contentFilter: filter, configuration: config) { image, _ in
                    if let image { box.set(image, for: target.id) }
                    group.leave()
                }
            }
            group.notify(queue: .main) {
                box.deliver(to: completion)
            }
        }
    }
}

/// Thread-safe result collector for `ScreenCapture.snapshot`.
private final class SnapshotBox: @unchecked Sendable {
    private let lock = NSLock()
    private var images: [CGDirectDisplayID: CGImage] = [:]

    func set(_ image: CGImage, for id: CGDirectDisplayID) {
        lock.lock()
        images[id] = image
        lock.unlock()
    }

    func deliver(to completion: @escaping @MainActor ([CGDirectDisplayID: CGImage]) -> Void) {
        lock.lock()
        let result = images
        lock.unlock()
        DispatchQueue.main.async {
            MainActor.assumeIsolated {
                completion(result)
            }
        }
    }
}

/// File names, PNG export and clipboard.
@MainActor
enum Output {
    /// `<folder>/Owlshot_yyyy-MM-dd_HH-mm-ss.<ext>`, with `_2`, `_3`... when taken.
    static func newURL(in folder: String, ext: String) -> URL {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "yyyy-MM-dd_HH-mm-ss"
        let base = "Owlshot_" + formatter.string(from: Date())
        let dir = URL(fileURLWithPath: (folder as NSString).expandingTildeInPath, isDirectory: true)
        var url = dir.appendingPathComponent("\(base).\(ext)")
        var n = 2
        while FileManager.default.fileExists(atPath: url.path) {
            url = dir.appendingPathComponent("\(base)_\(n).\(ext)")
            n += 1
        }
        return url
    }

    static func ensureFolder(_ folder: String) -> Bool {
        let path = (folder as NSString).expandingTildeInPath
        do {
            try FileManager.default.createDirectory(atPath: path, withIntermediateDirectories: true)
            return true
        } catch {
            return false
        }
    }

    static func pngData(_ image: CGImage) -> Data? {
        let data = NSMutableData()
        guard let dest = CGImageDestinationCreateWithData(data as CFMutableData, UTType.png.identifier as CFString, 1, nil) else {
            return nil
        }
        CGImageDestinationAddImage(dest, image, nil)
        return CGImageDestinationFinalize(dest) ? data as Data : nil
    }

    /// Writes a PNG into `folder`; nil on failure.
    static func savePNG(_ image: CGImage, folder: String) -> URL? {
        guard ensureFolder(folder), let data = pngData(image) else { return nil }
        let url = newURL(in: folder, ext: "png")
        do {
            try data.write(to: url, options: .atomic)
            return url
        } catch {
            return nil
        }
    }

    @discardableResult
    static func copy(image: CGImage, pointSize: NSSize) -> Bool {
        guard !AppEnv.headless else { return true }
        let board = NSPasteboard.general
        board.clearContents()
        let item = NSPasteboardItem()
        if let png = pngData(image) { item.setData(png, forType: .png) }
        if let tiff = NSImage(cgImage: image, size: pointSize).tiffRepresentation { item.setData(tiff, forType: .tiff) }
        return board.writeObjects([item])
    }

    @discardableResult
    static func copy(text: String) -> Bool {
        guard !AppEnv.headless else { return true }
        let board = NSPasteboard.general
        board.clearContents()
        return board.setString(text, forType: .string)
    }

    @discardableResult
    static func copy(file url: URL) -> Bool {
        guard !AppEnv.headless else { return true }
        let board = NSPasteboard.general
        board.clearContents()
        return board.writeObjects([url as NSURL])
    }
}

/// Reads single pixels of a capture (colour picker, loupe).
enum PixelSampler {
    /// sRGB colour of pixel (x, y), top-left origin.
    static func color(in image: CGImage, x: Int, y: Int) -> NSColor? {
        guard x >= 0, y >= 0, x < image.width, y < image.height,
              let pixel = image.cropping(to: CGRect(x: x, y: y, width: 1, height: 1)),
              let space = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        var bytes = [UInt8](repeating: 0, count: 4)
        let drawn: Bool = bytes.withUnsafeMutableBytes { buffer in
            guard let ctx = CGContext(data: buffer.baseAddress, width: 1, height: 1, bitsPerComponent: 8, bytesPerRow: 4,
                                      space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
            ctx.draw(pixel, in: CGRect(x: 0, y: 0, width: 1, height: 1))
            return true
        }
        guard drawn else { return nil }
        return NSColor(srgbRed: CGFloat(bytes[0]) / 255, green: CGFloat(bytes[1]) / 255, blue: CGFloat(bytes[2]) / 255, alpha: 1)
    }
}
