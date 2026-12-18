import AppKit

/// Annotation tools. `dockTools` are the dock buttons, in dock order; `sticker` (a GIF's first frame) is chosen in
/// the Emoji & GIF picker.
enum AnnotationTool: Int, CaseIterable {
    case select, arrow, rect, pen, highlighter, pixelate, text, stamp, step, spotlight, magnifier, sticker

    /// Same order as the Windows capture dock (`DSelect, DArrow, DRect, DPen, DHighlighter, DPixelate, DText, …`).
    static let dockTools: [AnnotationTool] = [.select, .arrow, .rect, .pen, .highlighter, .pixelate, .text, .stamp, .step, .spotlight, .magnifier]

    var symbol: String {
        switch self {
        case .select: return "cursorarrow"
        case .arrow: return "arrow.up.right"
        case .pen: return "pencil"
        case .rect: return "rectangle"
        case .text: return "textformat"
        case .highlighter: return "highlighter"
        case .pixelate: return "checkerboard.rectangle"
        case .stamp, .sticker: return UIFactory.smileyName
        case .step: return "1.circle"
        case .spotlight: return "rectangle.dashed"
        case .magnifier: return "plus.magnifyingglass"
        }
    }

    var fallback: String {
        switch self {
        case .select: return "S"
        case .arrow: return "↗"
        case .pen: return "P"
        case .rect: return "▭"
        case .text: return "T"
        case .highlighter: return "H"
        case .pixelate: return "▦"
        case .stamp, .sticker: return "☺"
        case .step: return "①"
        case .spotlight: return "◎"
        case .magnifier: return "⊕"
        }
    }

    var label: S {
        switch self {
        case .select: return .toolSelect
        case .arrow: return .toolArrow
        case .pen: return .toolPen
        case .rect: return .toolRect
        case .text: return .toolText
        case .highlighter: return .toolHighlighter
        case .pixelate: return .toolPixelate
        case .stamp, .sticker: return .toolEmoji
        case .step: return .toolStep
        case .spotlight: return .toolSpotlight
        case .magnifier: return .toolMagnifier
        }
    }
}

/// The frozen capture, for tools that read it (pixelate, magnifier).
struct CaptureSource {
    let image: CGImage
    /// Capture pixels per view point.
    let scale: CGFloat
}

/// One non-destructive layer. Points are in overlay view coordinates (points, top-left origin), so the same
/// list draws on the live overlay and, scaled, on the native-resolution export.
struct Annotation {
    var tool: AnnotationTool
    var color: NSColor
    var width: CGFloat
    var points: [CGPoint]
    var text = ""
    /// Text: filled rounded background in `color` (Windows `Annot::pill`).
    var pill = false
    /// Magnifier: 2× or 3×.
    var zoom: CGFloat = 2
    /// Sticker: first frame of a GIF.
    var image: CGImage?

    var font: NSFont { .systemFont(ofSize: 12 + width * 2.5, weight: .bold) }
    /// Emoji stamps: 1.8 × the text size (Windows `Annot_StampSize`), Apple Color Emoji glyphs.
    var stampFont: NSFont { .systemFont(ofSize: (12 + width * 2.5) * 1.8) }
    /// Step badge diameter (Windows `Annot_StepDiameter`).
    var stepDiameter: CGFloat { 14 + width * 4 }
    /// Longest side of a stamped GIF frame (Windows `Annot_StickerSide`).
    var stickerSide: CGFloat { min(max(width * 30, 48), 720) }

    private var textAttributes: [NSAttributedString.Key: Any] {
        [.font: tool == .stamp ? stampFont : font, .foregroundColor: pill ? Annotation.contrast(color) : color]
    }

    /// Black or white, whichever reads better on `color`.
    static func contrast(_ color: NSColor) -> NSColor {
        guard let c = color.usingColorSpace(.sRGB) else { return .white }
        let lum = c.redComponent * 0.299 + c.greenComponent * 0.587 + c.blueComponent * 0.114
        return lum > 150.0 / 255.0 ? NSColor(hex: 0x111111) : .white
    }

    private var radius: CGFloat {
        guard points.count == 2 else { return 0 }
        return hypot(points[1].x - points[0].x, points[1].y - points[0].y)
    }

    private var twoPointRect: CGRect {
        guard points.count == 2 else { return .zero }
        return CGRect(x: min(points[0].x, points[1].x), y: min(points[0].y, points[1].y),
                      width: abs(points[1].x - points[0].x), height: abs(points[1].y - points[0].y))
    }

    /// Stamp rect, centred on its point.
    private var stampRect: CGRect {
        guard let center = points.first else { return .zero }
        let size = (text as NSString).size(withAttributes: textAttributes)
        return CGRect(x: center.x - size.width / 2, y: center.y - size.height / 2, width: size.width, height: size.height)
    }

    private var stickerRect: CGRect {
        guard let center = points.first, let image, image.width > 0, image.height > 0 else { return .zero }
        let k = stickerSide / CGFloat(max(image.width, image.height))
        let w = CGFloat(image.width) * k, h = CGFloat(image.height) * k
        return CGRect(x: center.x - w / 2, y: center.y - h / 2, width: w, height: h)
    }

    private var textPadding: CGSize { CGSize(width: font.pointSize * 0.45, height: font.pointSize * 0.18) }

    /// Worth keeping once the drag ends.
    var isMeaningful: Bool {
        switch tool {
        case .arrow:
            guard points.count == 2 else { return false }
            return hypot(points[1].x - points[0].x, points[1].y - points[0].y) > 3
        case .rect, .pixelate, .spotlight:
            return twoPointRect.width >= 3 && twoPointRect.height >= 3
        case .magnifier: return radius >= 8
        case .pen, .highlighter: return points.count > 1
        case .text, .stamp, .step: return !text.isEmpty
        case .sticker: return image != nil
        case .select: return false
        }
    }

    var bounds: CGRect {
        guard let first = points.first else { return .zero }
        switch tool {
        case .stamp: return stampRect
        case .sticker: return stickerRect
        case .step:
            let d = stepDiameter
            return CGRect(x: first.x - d / 2, y: first.y - d / 2, width: d, height: d)
        case .magnifier:
            let r = radius
            return CGRect(x: first.x - r, y: first.y - r, width: 2 * r, height: 2 * r)
        case .pixelate, .spotlight: return twoPointRect
        case .text:
            let size = ((text.isEmpty ? " " : text) as NSString).size(withAttributes: textAttributes)
            let rect = CGRect(origin: first, size: size)
            return pill ? rect.insetBy(dx: -textPadding.width, dy: -textPadding.height) : rect
        default:
            var rect = CGRect(origin: first, size: .zero)
            for p in points.dropFirst() { rect = rect.union(CGRect(origin: p, size: .zero)) }
            let pad = (tool == .highlighter ? width * 2 : width) + 4
            return rect.insetBy(dx: -pad, dy: -pad)
        }
    }

    /// Select tool: whether `p` grabs this layer (Windows `Annot_HitTest`): strokes near the line, rectangles on
    /// their outline, everything else inside its bounds.
    func hitTest(_ p: CGPoint, slop: CGFloat = 4) -> Bool {
        guard let first = points.first else { return false }
        switch tool {
        case .arrow, .pen, .highlighter:
            let tol = (tool == .highlighter ? width * 1.5 : width * 0.5) + slop
            if points.count == 1 { return Annotation.segmentDistance(p, first, first) <= tol }
            for i in 1..<points.count where Annotation.segmentDistance(p, points[i - 1], points[i]) <= tol { return true }
            if tool == .arrow, let tip = points.last {   // the head is wider than the shaft
                let head = max(10, width * 3.6)
                return hypot(p.x - tip.x, p.y - tip.y) <= head + slop
            }
            return false
        case .rect:
            let r = twoPointRect
            let corners = [CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.maxX, y: r.minY),
                           CGPoint(x: r.maxX, y: r.maxY), CGPoint(x: r.minX, y: r.maxY)]
            let tol = width * 0.5 + slop
            return (0..<4).contains { Annotation.segmentDistance(p, corners[$0], corners[($0 + 1) % 4]) <= tol }
        default:
            return bounds.insetBy(dx: -slop, dy: -slop).contains(p)
        }
    }

    private static func segmentDistance(_ p: CGPoint, _ a: CGPoint, _ b: CGPoint) -> CGFloat {
        let vx = b.x - a.x, vy = b.y - a.y
        let l2 = vx * vx + vy * vy
        let t = l2 > 0 ? min(max(((p.x - a.x) * vx + (p.y - a.y) * vy) / l2, 0), 1) : 0
        return hypot(p.x - a.x - t * vx, p.y - a.y - t * vy)
    }

    mutating func offset(by dx: CGFloat, _ dy: CGFloat) {
        points = points.map { CGPoint(x: $0.x + dx, y: $0.y + dy) }
    }

    // MARK: Resize (Select tool; Windows `Annot_Handles` / `Annot_Resize`)

    /// Resize handles: arrow = its start / end points; every other layer = the corners (TL, TR, BR, BL) of `bounds`
    /// inflated by `pad` (the selection box).
    func handles(pad: CGFloat) -> [CGPoint] {
        guard let first = points.first, let last = points.last else { return [] }
        if tool == .arrow { return [first, last] }
        return Annotation.corners(bounds.insetBy(dx: -pad, dy: -pad))
    }

    private static func corners(_ r: CGRect) -> [CGPoint] {
        [CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.maxX, y: r.minY), CGPoint(x: r.maxX, y: r.maxY), CGPoint(x: r.minX, y: r.maxY)]
    }

    /// `original` with handle `handle` dragged to `p`, the opposite corner anchored: shapes and strokes stretch, the
    /// magnifier stays round, text / emoji / step / GIF scale uniformly through `width` within sensible limits.
    static func resized(_ original: Annotation, handle: Int, to p: CGPoint, pad: CGFloat) -> Annotation {
        var a = original
        guard !original.points.isEmpty else { return a }
        if original.tool == .arrow {   // endpoints: length and angle
            a.points[handle == 0 ? 0 : a.points.count - 1] = p
            return a
        }
        let ob = original.bounds
        let cs = corners(ob)
        let anchor = cs[(handle + 2) % 4], from = cs[handle % 4]
        let sx: CGFloat = from.x >= anchor.x ? 1 : -1, sy: CGFloat = from.y >= anchor.y ? 1 : -1
        // The handle sits `pad` outside the bounds corner; never flip past the anchor.
        let w = max(8, (p.x - anchor.x) * sx - pad), h = max(8, (p.y - anchor.y) * sy - pad)
        let ow = max(1, ob.width), oh = max(1, ob.height)
        func box(_ bw: CGFloat, _ bh: CGFloat) -> CGRect {
            CGRect(x: min(anchor.x, anchor.x + sx * bw), y: min(anchor.y, anchor.y + sy * bh), width: bw, height: bh)
        }
        switch original.tool {
        case .rect, .pixelate, .spotlight:
            guard original.points.count == 2 else { return a }
            let inset: CGFloat = original.tool == .rect ? original.width + 4 : 0   // `bounds` padding
            let nb = box(max(w, inset * 2 + 4), max(h, inset * 2 + 4)).insetBy(dx: inset, dy: inset)
            a.points = [CGPoint(x: nb.minX, y: nb.minY), CGPoint(x: nb.maxX, y: nb.maxY)]
        case .pen, .highlighter:
            let nb = box(w, h)
            let kx = nb.width / ow, ky = nb.height / oh
            a.points = original.points.map { CGPoint(x: nb.minX + ($0.x - ob.minX) * kx, y: nb.minY + ($0.y - ob.minY) * ky) }
        case .magnifier:   // stays a circle
            guard original.points.count == 2 else { return a }
            let side = max(24, max(w, h))
            let nb = box(side, side)
            a.points = [CGPoint(x: nb.midX, y: nb.midY), CGPoint(x: nb.midX + side / 2, y: nb.midY)]
        default:   // text / stamp / step / sticker: uniform scale, then re-anchor the opposite corner
            let t = original.tool
            let k = max(w / ow, h / oh)
            let lo: CGFloat = min(t == .sticker ? 1.6 : 1, original.width)
            let hi: CGFloat = max(t == .sticker ? 24 : (t == .step ? 30 : 40), original.width)
            a.width = min(max(widthFor(t, sizeFor(t, original.width) * k), lo), hi)
            let na = corners(a.bounds)[(handle + 2) % 4]
            a.offset(by: anchor.x - na.x, anchor.y - na.y)
        }
        return a
    }

    /// Uniformly scaled layers: visual size for a `width`, and its inverse.
    private static func sizeFor(_ t: AnnotationTool, _ w: CGFloat) -> CGFloat {
        switch t {
        case .stamp: return (12 + w * 2.5) * 1.8
        case .step: return 14 + w * 4
        case .sticker: return w * 30
        default: return 12 + w * 2.5
        }
    }

    private static func widthFor(_ t: AnnotationTool, _ size: CGFloat) -> CGFloat {
        switch t {
        case .stamp: return (size / 1.8 - 12) / 2.5
        case .step: return (size - 14) / 4
        case .sticker: return size / 30
        default: return (size - 12) / 2.5
        }
    }

    /// Dims `area` outside every spotlight rect in `annotations` (draw before the other layers).
    @MainActor
    static func drawSpotlights(area: CGRect, annotations: [Annotation]) {
        let rects = annotations.filter { $0.tool == .spotlight && $0.points.count == 2 }.map { $0.twoPointRect }
        guard !rects.isEmpty, let ctx = NSGraphicsContext.current?.cgContext else { return }
        var holes = CGPath(rect: rects[0], transform: nil)
        for rect in rects.dropFirst() { holes = holes.union(CGPath(rect: rect, transform: nil)) }
        let dim = CGPath(rect: area, transform: nil).subtracting(holes)
        ctx.saveGState()
        ctx.addPath(dim)
        ctx.setFillColor(NSColor.black.withAlphaComponent(0.58).cgColor)
        ctx.fillPath()
        ctx.restoreGState()
    }

    /// Draws into the current graphics context (flipped, view points).
    @MainActor
    func draw(caret: Bool, source: CaptureSource? = nil) {
        guard let first = points.first else { return }
        switch tool {
        case .select:
            break
        case .pixelate:
            drawMosaic(source)
        case .stamp:
            (text as NSString).draw(at: stampRect.origin, withAttributes: textAttributes)
        case .sticker:
            guard let image else { return }
            NSImage(cgImage: image, size: NSSize(width: image.width, height: image.height))
                .draw(in: stickerRect, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
        case .step:
            drawStep(at: first)
        case .spotlight:   // dimming comes from `drawSpotlights`; a thin outline marks the clear area
            NSColor.white.withAlphaComponent(0.55).setStroke()
            let outline = NSBezierPath(rect: twoPointRect)
            outline.lineWidth = 1
            outline.stroke()
        case .magnifier:
            drawMagnifier(source)
        case .arrow:
            guard points.count == 2 else { return }
            drawArrow(from: first, to: points[1])
        case .rect:
            guard points.count == 2 else { return }
            let path = NSBezierPath(roundedRect: twoPointRect, xRadius: 2, yRadius: 2)
            path.lineWidth = width
            color.setStroke()
            path.stroke()
        case .pen, .highlighter:
            let path = NSBezierPath()
            path.move(to: first)
            for p in points.dropFirst() { path.line(to: p) }
            path.lineJoinStyle = .round
            if tool == .pen {
                path.lineCapStyle = .round
                path.lineWidth = width
                color.setStroke()
            } else {
                path.lineCapStyle = .square
                path.lineWidth = max(10, width * 4)
                color.withAlphaComponent(0.38).setStroke()
            }
            path.stroke()
        case .text:
            if pill {
                let bg = bounds
                color.setFill()
                NSBezierPath(roundedRect: bg, xRadius: min(bg.height / 2, font.pointSize * 0.8),
                             yRadius: min(bg.height / 2, font.pointSize * 0.8)).fill()
            }
            (text as NSString).draw(at: first, withAttributes: textAttributes)
            if caret {
                let lines = text.components(separatedBy: "\n")
                let last = (lines.last ?? "") as NSString
                let lineHeight = font.ascender - font.descender + font.leading
                let x = first.x + last.size(withAttributes: textAttributes).width + 1
                let y = first.y + lineHeight * CGFloat(lines.count - 1)
                (pill ? Annotation.contrast(color) : color).setFill()
                NSBezierPath(rect: CGRect(x: x, y: y + 2, width: 2, height: lineHeight - 4)).fill()
            }
        }
    }

    @MainActor
    private func drawStep(at c: CGPoint) {
        let d = stepDiameter
        let circle = CGRect(x: c.x - d / 2, y: c.y - d / 2, width: d, height: d)
        NSColor.black.withAlphaComponent(0.35).setFill()
        NSBezierPath(ovalIn: circle.offsetBy(dx: 0, dy: max(1, d / 18))).fill()
        color.setFill()
        let disc = NSBezierPath(ovalIn: circle)
        disc.fill()
        NSColor.white.withAlphaComponent(0.9).setStroke()
        disc.lineWidth = max(1.5, d / 14)
        disc.stroke()
        let attrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: d * (text.count > 2 ? 0.40 : 0.55), weight: .bold),
            .foregroundColor: Annotation.contrast(color),
        ]
        let size = (text as NSString).size(withAttributes: attrs)
        (text as NSString).draw(at: CGPoint(x: c.x - size.width / 2, y: c.y - size.height / 2), withAttributes: attrs)
    }

    /// Pixelate (Windows `DrawMosaic`): the capture under the rect averaged into square blocks of
    /// max(4, width × 2.5) capture pixels, then stretched back nearest-neighbour.
    @MainActor
    private func drawMosaic(_ source: CaptureSource?) {
        guard let source, points.count == 2, source.scale > 0 else { return }
        let rect = twoPointRect
        let full = CGRect(x: 0, y: 0, width: source.image.width, height: source.image.height)
        let pixels = CGRect(x: rect.minX * source.scale, y: rect.minY * source.scale,
                            width: rect.width * source.scale, height: rect.height * source.scale).integral.intersection(full)
        guard pixels.width >= 1, pixels.height >= 1, let crop = source.image.cropping(to: pixels) else { return }
        let block = max(4, Int((width * 2.5).rounded()))
        let mw = (Int(pixels.width) + block - 1) / block, mh = (Int(pixels.height) + block - 1) / block
        guard let space = CGColorSpace(name: CGColorSpace.sRGB),
              let small = CGContext(data: nil, width: mw, height: mh, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                                    bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        else { return }
        small.interpolationQuality = .high   // area-averaged downsample: one colour per block
        small.draw(crop, in: CGRect(x: 0, y: 0, width: mw, height: mh))
        guard let blocks = small.makeImage() else { return }
        let dst = CGRect(x: pixels.minX / source.scale, y: pixels.minY / source.scale,
                         width: pixels.width / source.scale, height: pixels.height / source.scale)
        NSImage(cgImage: blocks, size: NSSize(width: mw, height: mh))
            .draw(in: dst, from: .zero, operation: .copy, fraction: 1, respectFlipped: true,
                  hints: [.interpolation: NSNumber(value: NSImageInterpolation.none.rawValue)])
    }

    /// Circular loupe: the capture under the circle, zoomed 2×/3×, with a ring in the annotation color.
    @MainActor
    private func drawMagnifier(_ source: CaptureSource?) {
        guard let source, let c = points.first else { return }
        let r = radius
        guard r >= 4 else { return }
        let z = min(max(zoom, 1.5), 4)
        let srcPoints = CGRect(x: c.x - r / z, y: c.y - r / z, width: 2 * r / z, height: 2 * r / z)
        let full = CGRect(x: 0, y: 0, width: source.image.width, height: source.image.height)
        let pixels = CGRect(x: srcPoints.minX * source.scale, y: srcPoints.minY * source.scale,
                            width: srcPoints.width * source.scale, height: srcPoints.height * source.scale).integral.intersection(full)
        guard pixels.width >= 1, pixels.height >= 1, let crop = source.image.cropping(to: pixels) else { return }
        // Back to view points, then zoomed around the centre.
        let cropPoints = CGRect(x: pixels.minX / source.scale, y: pixels.minY / source.scale,
                                width: pixels.width / source.scale, height: pixels.height / source.scale)
        let dst = CGRect(x: c.x + (cropPoints.minX - c.x) * z, y: c.y + (cropPoints.minY - c.y) * z,
                         width: cropPoints.width * z, height: cropPoints.height * z)
        let circle = CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)
        NSColor.black.withAlphaComponent(0.35).setStroke()
        let shadow = NSBezierPath(ovalIn: circle.offsetBy(dx: 0, dy: 2).insetBy(dx: -1, dy: -1))
        shadow.lineWidth = 4
        shadow.stroke()
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(ovalIn: circle).addClip()
        NSImage(cgImage: crop, size: NSSize(width: crop.width, height: crop.height))
            .draw(in: dst, from: .zero, operation: .copy, fraction: 1, respectFlipped: true, hints: nil)
        NSGraphicsContext.restoreGraphicsState()
        let ring = NSBezierPath(ovalIn: circle)
        ring.lineWidth = max(2.5, width * 0.75)
        color.setStroke()
        ring.stroke()
    }

    @MainActor
    private func drawArrow(from a: CGPoint, to b: CGPoint) {
        let angle = atan2(b.y - a.y, b.x - a.x)
        let head = max(12, width * 3.5)
        let shaftEnd = CGPoint(x: b.x - cos(angle) * head * 0.7, y: b.y - sin(angle) * head * 0.7)
        let shaft = NSBezierPath()
        shaft.move(to: a)
        shaft.line(to: shaftEnd)
        shaft.lineWidth = width
        shaft.lineCapStyle = .round
        color.setStroke()
        shaft.stroke()
        let spread: CGFloat = 0.45
        let tip = NSBezierPath()
        tip.move(to: b)
        tip.line(to: CGPoint(x: b.x - cos(angle - spread) * head, y: b.y - sin(angle - spread) * head))
        tip.line(to: CGPoint(x: b.x - cos(angle + spread) * head, y: b.y - sin(angle + spread) * head))
        tip.close()
        color.setFill()
        tip.fill()
    }
}

/// Crops a selection out of a capture and bakes the annotations in at native resolution.
@MainActor
enum AnnotationRenderer {
    /// `selection` is in view points (top-left origin); `scale` = capture pixels per point.
    static func render(image: CGImage, selection: CGRect, scale: CGFloat, annotations: [Annotation]) -> CGImage? {
        let full = CGRect(x: 0, y: 0, width: image.width, height: image.height)
        let pixels = CGRect(x: selection.minX * scale, y: selection.minY * scale,
                            width: selection.width * scale, height: selection.height * scale).integral.intersection(full)
        guard pixels.width >= 1, pixels.height >= 1, let crop = image.cropping(to: pixels) else { return nil }
        guard !annotations.isEmpty else { return crop }
        let w = Int(pixels.width), h = Int(pixels.height)
        guard let space = CGColorSpace(name: CGColorSpace.sRGB),
              let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        else { return nil }
        ctx.interpolationQuality = .high
        ctx.draw(crop, in: CGRect(x: 0, y: 0, width: w, height: h))
        // Top-down view points → bitmap pixels.
        ctx.translateBy(x: 0, y: CGFloat(h))
        ctx.scaleBy(x: scale, y: -scale)
        ctx.translateBy(x: -pixels.minX / scale, y: -pixels.minY / scale)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
        let source = CaptureSource(image: image, scale: scale)
        Annotation.drawSpotlights(area: selection, annotations: annotations)
        for annotation in annotations { annotation.draw(caret: false, source: source) }
        NSGraphicsContext.restoreGraphicsState()
        return ctx.makeImage()
    }
}
