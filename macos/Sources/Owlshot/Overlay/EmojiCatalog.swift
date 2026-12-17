import AppKit
import ImageIO
import UniformTypeIdentifiers

/// The shared emoji catalog (`shared/emoji_catalog.json` in the monorepo; Windows embeds the same file).
/// `scripts/build_app.sh` copies it into `Owlshot.app/Contents/Resources`. Loaded when the picker first opens and
/// released with the overlay; only the Recent list survives.
@MainActor
enum EmojiCatalog {
    struct Item {
        let glyph: String
        let en: String   // lowercase search keywords
        let tr: String
    }

    struct Category {
        let id: String
        let icon: String
        let en: String
        let tr: String
        let items: [Item]

        var title: String { Strings.lang == .tr ? tr : en }
    }

    private struct RawCategory: Decodable {
        let id: String
        let icon: String
        let en: String
        let tr: String
        let emojis: [[String]]
    }

    private struct Raw: Decodable {
        let recent_default: [String]
        let categories: [RawCategory]
    }

    private(set) static var categories: [Category] = []
    private(set) static var recent: [String] = []

    static var isLoaded: Bool { !categories.isEmpty }
    static var count: Int { categories.reduce(0) { $0 + $1.items.count } }

    static var url: URL? { Bundle.main.url(forResource: "emoji_catalog", withExtension: "json") }

    /// Idempotent; false if the bundled file is missing or malformed.
    @discardableResult
    static func load() -> Bool {
        if isLoaded { return true }
        guard let url, let data = try? Data(contentsOf: url), let raw = try? JSONDecoder().decode(Raw.self, from: data) else {
            return false
        }
        let en = Locale(identifier: "en_US"), tr = Locale(identifier: "tr_TR")
        categories = raw.categories.map { cat in
            Category(id: cat.id, icon: cat.icon, en: cat.en, tr: cat.tr,
                     items: cat.emojis.compactMap { e in
                         e.count >= 3 ? Item(glyph: e[0], en: e[1].lowercased(with: en), tr: e[2].lowercased(with: tr)) : nil
                     })
        }
        if recent.isEmpty { recent = raw.recent_default }
        return isLoaded
    }

    static func unload() {
        categories = []
    }

    static func pushRecent(_ glyph: String) {
        guard !glyph.isEmpty else { return }
        recent.removeAll { $0 == glyph }
        recent.insert(glyph, at: 0)
        if recent.count > 30 { recent.removeLast(recent.count - 30) }
    }

    /// Case-insensitive (Turkish-aware) substring search over EN + TR keywords; at most 200 results.
    static func search(_ query: String) -> [String] {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased(with: Strings.lang.locale)
        guard !q.isEmpty else { return [] }
        var out: [String] = []
        for cat in categories {
            for item in cat.items where item.glyph == q || item.en.contains(q) || item.tr.contains(q) {
                out.append(item.glyph)
                if out.count >= 200 { return out }
            }
        }
        return out
    }
}

/// Custom local GIF stickers. Paths live for the session; first frames (≤ 512 px) are decoded on demand and
/// released with the overlay. The screenshot is static, so a sticker stamps its first frame.
@MainActor
enum GifLibrary {
    private struct Entry {
        let url: URL
        var frame: CGImage?
    }

    private static var entries: [Entry] = []
    private static let maxEntries = 24

    static var count: Int { entries.count }

    /// Online GIF search hook: no provider / API key is configured in this build, so the picker shows its offline state.
    static var searchAvailable: Bool { false }

    static func isGif(_ url: URL) -> Bool {
        guard let handle = try? FileHandle(forReadingFrom: url) else { return false }
        defer { try? handle.close() }
        let head = (try? handle.read(upToCount: 4)) ?? Data()
        return head == Data("GIF8".utf8)
    }

    static func decodeFirstFrame(_ url: URL) -> CGImage? {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil) else { return nil }
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: 512,
            kCGImageSourceCreateThumbnailWithTransform: true,
        ]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
    }

    /// False if `url` is not a readable GIF.
    @discardableResult
    static func add(_ url: URL) -> Bool {
        guard isGif(url) else { return false }
        if entries.contains(where: { $0.url == url }) { return true }
        guard let frame = decodeFirstFrame(url) else { return false }
        entries.insert(Entry(url: url, frame: frame), at: 0)
        if entries.count > maxEntries { entries.removeLast(entries.count - maxEntries) }
        return true
    }

    static func add(_ urls: [URL]) -> Int {
        urls.reversed().reduce(0) { $0 + (add($1) ? 1 : 0) }
    }

    /// .gif files on the pasteboard, or raw GIF data (written to a temp file). Returns how many were added.
    static func addFromPasteboard(_ pasteboard: NSPasteboard = .general) -> Int {
        let urls = (pasteboard.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL]) ?? []
        if !urls.isEmpty { return add(urls) }
        guard let data = pasteboard.data(forType: NSPasteboard.PasteboardType(UTType.gif.identifier)) else { return 0 }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("Owlshot-gif-\(UUID().uuidString).gif")
        guard (try? data.write(to: url)) != nil else { return 0 }
        if add(url) { return 1 }
        try? FileManager.default.removeItem(at: url)
        return 0
    }

    static func frame(at index: Int) -> CGImage? {
        guard entries.indices.contains(index) else { return nil }
        if entries[index].frame == nil { entries[index].frame = decodeFirstFrame(entries[index].url) }
        return entries[index].frame
    }

    static func releaseFrames() {
        for i in entries.indices { entries[i].frame = nil }
    }

    /// Selftest cleanup.
    static func remove(_ url: URL) {
        entries.removeAll { $0.url == url }
    }
}
