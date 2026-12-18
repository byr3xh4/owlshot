import AppKit

/// Smart detect (Windows: "smart detect" in overlay_window.cpp): while hovering before a drag, the overlay highlights
/// the window under the pointer, or a receipt / card / dialog box inside it; a single click selects that rect.
enum WindowList {
    /// Normal (layer 0) on-screen windows of other apps, front to back, in CG global coordinates (top-left origin).
    /// Window bounds need no Screen Recording permission.
    static func visibleWindows() -> [CGRect] {
        guard let info = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID)
                as? [[String: Any]] else { return [] }
        let me = ProcessInfo.processInfo.processIdentifier
        var rects: [CGRect] = []
        for entry in info {
            guard (entry[kCGWindowLayer as String] as? NSNumber)?.intValue == 0,
                  (entry[kCGWindowOwnerPID as String] as? NSNumber)?.int32Value != me,
                  ((entry[kCGWindowAlpha as String] as? NSNumber)?.doubleValue ?? 1) > 0.01,
                  let dict = entry[kCGWindowBounds as String] as? NSDictionary,
                  let bounds = CGRect(dictionaryRepresentation: dict as CFDictionary),
                  bounds.width >= 24, bounds.height >= 24 else { continue }
            rects.append(bounds)
            if rects.count >= 512 { break }
        }
        return rects
    }

    /// CG global rects → flipped view coordinates of the display whose AppKit frame is `screenFrame`.
    static func local(_ rects: [CGRect], screenFrame: CGRect, primaryHeight: CGFloat) -> [CGRect] {
        let origin = CGPoint(x: screenFrame.minX, y: primaryHeight - screenFrame.maxY)
        let bounds = CGRect(origin: .zero, size: screenFrame.size)
        return rects.compactMap { rect in
            let clipped = rect.offsetBy(dx: -origin.x, dy: -origin.y).intersection(bounds)
            return clipped.isNull || clipped.width < 24 || clipped.height < 24 ? nil : clipped.integral
        }
    }
}

/// Lightweight edge / contrast box finder over the frozen capture, at 1 px per point (small RAM, no CV library).
struct BoxDetector {
    static let edgeDiff = 30   // summed |dR|+|dG|+|dB| that counts as an edge
    static let minLine = 40    // a box side must be a straight edge at least this long (rejects text glyphs)

    let width: Int
    let height: Int
    private let px: [UInt32]   // 0x00RRGGBB, top row first

    private struct Box {
        var l: Int, t: Int, r: Int, b: Int
    }

    /// Renders `image` at `size` points.
    init?(image: CGImage, size: CGSize) {
        let w = Int(size.width), h = Int(size.height)
        guard w > 0, h > 0, let space = CGColorSpace(name: CGColorSpace.sRGB),
              let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: space,
                                  bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        else { return nil }
        ctx.interpolationQuality = .medium
        ctx.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
        guard let data = ctx.data else { return nil }
        let buffer = UnsafeBufferPointer(start: data.bindMemory(to: UInt32.self, capacity: w * h), count: w * h)
        px = buffer.map { $0 & 0x00FF_FFFF }   // memory row 0 is the top row of the image
        width = w
        height = h
    }

    private func at(_ x: Int, _ y: Int) -> UInt32 { px[y * width + x] }

    private func differs(_ a: UInt32, _ b: UInt32) -> Bool {
        let dr = abs(Int((a >> 16) & 0xFF) - Int((b >> 16) & 0xFF))
        let dg = abs(Int((a >> 8) & 0xFF) - Int((b >> 8) & 0xFF))
        let db = abs(Int(a & 0xFF) - Int(b & 0xFF))
        return dr + dg + db >= BoxDetector.edgeDiff
    }

    /// Edge between column x-1 and x on row y / between row y-1 and y on column x.
    private func vEdge(_ x: Int, _ y: Int) -> Bool { x >= 1 && x < width && y >= 0 && y < height && differs(at(x - 1, y), at(x, y)) }
    private func hEdge(_ x: Int, _ y: Int) -> Bool { y >= 1 && y < height && x >= 0 && x < width && differs(at(x, y - 1), at(x, y)) }

    private func edge(vertical: Bool, _ x: Int, _ y: Int) -> Bool { vertical ? vEdge(x, y) : hEdge(x, y) }

    /// A straight edge of at least `minLine` through (x, y); gaps of up to 2 px are bridged.
    private func lineThrough(vertical: Bool, _ x: Int, _ y: Int, lo: Int, hi: Int) -> Bool {
        let c = vertical ? y : x
        var n = 1, gap = 0, i = c - 1
        while i >= lo && n < BoxDetector.minLine {
            if edge(vertical: vertical, vertical ? x : i, vertical ? i : y) { n += 1; gap = 0 } else { gap += 1; if gap > 2 { break } }
            i -= 1
        }
        gap = 0
        i = c + 1
        while i < hi && n < BoxDetector.minLine {
            if edge(vertical: vertical, vertical ? x : i, vertical ? i : y) { n += 1; gap = 0 } else { gap += 1; if gap > 2 { break } }
            i += 1
        }
        return n >= BoxDetector.minLine
    }

    /// Next long edge from `from` stepping by `dir` inside `w`.
    private func nextLine(vertical: Bool, from: Int, dir: Int, x: Int, y: Int, w: Box) -> Int? {
        let lo = vertical ? w.l + 1 : w.t + 1, hi = vertical ? w.r - 1 : w.b - 1
        var i = from
        while i >= lo && i <= hi {
            if vertical {
                if vEdge(i, y) && lineThrough(vertical: true, i, y, lo: w.t, hi: w.b) { return i }
            } else if hEdge(x, i) && lineThrough(vertical: false, x, i, lo: w.l, hi: w.r) {
                return i
            }
            i += dir
        }
        return nil
    }

    /// At least 80% of a side (±1 px for anti-aliasing) is an edge.
    private func covered(vertical: Bool, at line: Int, from: Int, to: Int) -> Bool {
        guard to - from >= 1 else { return false }
        var hit = 0
        for i in from..<to {
            let found = vertical ? (vEdge(line - 1, i) || vEdge(line, i) || vEdge(line + 1, i))
                                 : (hEdge(i, line - 1) || hEdge(i, line) || hEdge(i, line + 1))
            if found { hit += 1 }
        }
        return hit * 10 >= (to - from) * 8
    }

    /// The smallest box of long straight edges around `point` inside `window`, or nil.
    func detect(at point: CGPoint, in window: CGRect) -> CGRect? {
        let w = Box(l: max(0, Int(window.minX)), t: max(0, Int(window.minY)),
                    r: min(width, Int(window.maxX)), b: min(height, Int(window.maxY)))
        let x = Int(point.x), y = Int(point.y)
        guard x >= w.l, x < w.r, y >= w.t, y < w.b else { return nil }
        var l = nextLine(vertical: true, from: x, dir: -1, x: x, y: y, w: w)
        var r = nextLine(vertical: true, from: x + 1, dir: 1, x: x, y: y, w: w)
        var t = nextLine(vertical: false, from: y, dir: -1, x: x, y: y, w: w)
        var b = nextLine(vertical: false, from: y + 1, dir: 1, x: x, y: y, w: w)
        for _ in 0..<6 {
            guard let bl = l, let br = r, let bt = t, let bb = b else { return nil }
            if br - bl < 40 || bb - bt < 24 { return nil }
            if !covered(vertical: true, at: bl, from: bt, to: bb) {
                l = nextLine(vertical: true, from: bl - 1, dir: -1, x: x, y: y, w: w)
                continue
            }
            if !covered(vertical: true, at: br, from: bt, to: bb) {
                r = nextLine(vertical: true, from: br + 1, dir: 1, x: x, y: y, w: w)
                continue
            }
            if !covered(vertical: false, at: bt, from: bl, to: br) {
                t = nextLine(vertical: false, from: bt - 1, dir: -1, x: x, y: y, w: w)
                continue
            }
            if !covered(vertical: false, at: bb, from: bl, to: br) {
                b = nextLine(vertical: false, from: bb + 1, dir: 1, x: x, y: y, w: w)
                continue
            }
            let area = (br - bl) * (bb - bt), windowArea = (w.r - w.l) * (w.b - w.t)
            if area * 10 >= windowArea * 9 { return nil }   // that is just the window itself
            return CGRect(x: bl, y: bt, width: br - bl, height: bb - bt)
        }
        return nil
    }
}
