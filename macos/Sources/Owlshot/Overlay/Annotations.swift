import AppKit

/// Dock tools, in dock order.
enum AnnotationTool: Int, CaseIterable {
    case select, arrow, pen, rect, text, highlighter, stamp

    var symbol: String {
        switch self {
        case .select: return "cursorarrow"
        case .arrow: return "arrow.up.right"
        case .pen: return "pencil"
        case .rect: return "rectangle"
        case .text: return "textformat"
        case .highlighter: return "highlighter"
        case .stamp: return "face.smiling"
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
        case .stamp: return "☺"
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
        case .stamp: return .toolEmoji
        }
    }
}

/// One non-destructive layer. Points are in overlay view coordinates (points, top-left origin), so the same
/// list draws on the live overlay and, scaled, on the native-resolution export.
struct Annotation {
    var tool: AnnotationTool
    var color: NSColor
    var width: CGFloat
    var points: [CGPoint]
    var text = ""

    var font: NSFont { .systemFont(ofSize: 12 + width * 2.5, weight: .bold) }
    /// Emoji stamps: 1.8 × the text size (Windows `Annot_StampSize`), Apple Color Emoji glyphs.
    var stampFont: NSFont { .systemFont(ofSize: (12 + width * 2.5) * 1.8) }

    private var textAttributes: [NSAttributedString.Key: Any] {
        [.font: tool == .stamp ? stampFont : font, .foregroundColor: color]
    }

    /// Stamp rect, centred on its point.
    private var stampRect: CGRect {
        guard let center = points.first else { return .zero }
        let size = (text as NSString).size(withAttributes: textAttributes)
        return CGRect(x: center.x - size.width / 2, y: center.y - size.height / 2, width: size.width, height: size.height)
    }

    /// Worth keeping once the drag ends.
    var isMeaningful: Bool {
        switch tool {
        case .arrow, .rect:
            guard points.count == 2 else { return false }
            return hypot(points[1].x - points[0].x, points[1].y - points[0].y) > 3
        case .pen, .highlighter: return points.count > 1
        case .text, .stamp: return !text.isEmpty
        case .select: return false
        }
    }

    var bounds: CGRect {
        guard let first = points.first else { return .zero }
        if tool == .stamp { return stampRect }
        if tool == .text {
            let size = ((text.isEmpty ? " " : text) as NSString).size(withAttributes: textAttributes)
            return CGRect(origin: first, size: size)
        }
        var rect = CGRect(origin: first, size: .zero)
        for p in points.dropFirst() { rect = rect.union(CGRect(origin: p, size: .zero)) }
        let pad = (tool == .highlighter ? width * 2 : width) + 4
        return rect.insetBy(dx: -pad, dy: -pad)
    }

    func hitTest(_ p: CGPoint) -> Bool {
        bounds.insetBy(dx: -4, dy: -4).contains(p)
    }

    mutating func offset(by dx: CGFloat, _ dy: CGFloat) {
        points = points.map { CGPoint(x: $0.x + dx, y: $0.y + dy) }
    }

    /// Draws into the current graphics context (flipped, view points).
    @MainActor
    func draw(caret: Bool) {
        guard let first = points.first else { return }
        switch tool {
        case .select:
            break
        case .stamp:
            (text as NSString).draw(at: stampRect.origin, withAttributes: textAttributes)
        case .arrow:
            guard points.count == 2 else { return }
            drawArrow(from: first, to: points[1])
        case .rect:
            guard points.count == 2 else { return }
            let r = CGRect(x: min(first.x, points[1].x), y: min(first.y, points[1].y),
                           width: abs(points[1].x - first.x), height: abs(points[1].y - first.y))
            let path = NSBezierPath(roundedRect: r, xRadius: 2, yRadius: 2)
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
            (text as NSString).draw(at: first, withAttributes: textAttributes)
            if caret {
                let lines = text.components(separatedBy: "\n")
                let last = (lines.last ?? "") as NSString
                let lineHeight = font.ascender - font.descender + font.leading
                let x = first.x + last.size(withAttributes: textAttributes).width + 1
                let y = first.y + lineHeight * CGFloat(lines.count - 1)
                color.setFill()
                NSBezierPath(rect: CGRect(x: x, y: y + 2, width: 2, height: lineHeight - 4)).fill()
            }
        }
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
        for annotation in annotations { annotation.draw(caret: false) }
        NSGraphicsContext.restoreGraphicsState()
        return ctx.makeImage()
    }
}
