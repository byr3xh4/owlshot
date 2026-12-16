import AppKit
import CoreGraphics
import ImageIO
import UniformTypeIdentifiers

/// The Owlshot brand owl as vector paths.
///
/// Traced from the same `owlshot_logo.jpeg` that the Windows build turns into `src/owlshot.ico`
/// (`tools/make_icon.ps1`), with the same keying, so it is the same figure: 99.5% IoU (coral) and
/// 99.2% IoU (eye whites) against the source at 1254 px. Coordinates use that source's
/// 1254 x 1254 pixel grid with y pointing down; `draw(in:rect:style:)` maps them into any rect.
enum OwlLogo {
    enum Style: Sendable {
        /// Coral gradient, white eyes and dark pupils on transparency: the Windows `.ico` look.
        case color
        /// One-colour silhouette with see-through pupils, for template images (menu bar).
        case template
        /// `color` on the dark rounded badge, placed on Apple's 1024 pt icon grid (app icon).
        case badge
    }

    enum RenderError: Error {
        case context
        case write(String)
    }

    // MARK: Palette (measured on the source; theme.h Accent #FF7A59 is the brand coral)

    static let coralLight: UInt32 = 0xFC7C4A   // gradient end, top right
    static let coralDeep: UInt32 = 0xFC693C    // gradient start, bottom left
    static let eyeWhite: UInt32 = 0xFFFFFF
    static let pupil: UInt32 = 0x0C0B10        // = badge fill
    static let badgeBorder: UInt32 = 0x1C1A25

    // MARK: Layout (source grid)

    static let grid: CGFloat = 1254
    static let figureBounds = CGRect(x: 221.9, y: 213.6, width: 810, height: 786.3)
    /// The figure fills 90% of the canvas, as `make_icon.ps1 -Fill 0.90`.
    static let figureFill: CGFloat = 0.90
    static let gradientStart = CGPoint(x: 222, y: 1000)
    static let gradientEnd = CGPoint(x: 1032, y: 214)
    static let badgeBounds = CGRect(x: 72.5, y: 72.5, width: 1109, height: 1109)
    static let badgeBorderWidth: CGFloat = 8
    /// Corner radius / badge side, and badge inset / canvas side (Apple icon grid: 824 pt badge, r 185.4, on 1024 pt).
    static let badgeCornerRatio: CGFloat = 185.4 / 824
    static let badgeInsetRatio: CGFloat = 100 / 1024

    // MARK: Traced geometry: flat [x0, y0, x1, y1, ...] closed polygons, source grid

    /// Coral regions: brow + ears, cheek crescents, beak and the five shutter blades.
    static let coral: [[Double]] = [
        // x 221…1031, y 213…511
        [
            221.9, 216.6, 223.1, 239.9, 226.4, 261.4, 233.1, 287.4, 236.1, 295.4, 244.6, 313.6, 256.4, 331.9,
            268.6, 345.4, 280.1, 354.9, 295.1, 363.6, 304.4, 367.9, 315.6, 371.6, 331.4, 375.6, 369.4, 381.9,
            391.4, 386.9, 415.4, 394.9, 441.4, 405.9, 463.1, 415.9, 511.6, 441.4, 574.9, 479.9, 614.6, 506.4,
            625.9, 511.9, 629.1, 511.9, 642.1, 505.1, 704.4, 464.1, 738.6, 443.6, 768.6, 427.1, 803.9, 409.9,
            837.9, 395.4, 864.6, 386.4, 884.1, 381.9, 922.9, 375.6, 943.4, 370.1, 959.6, 363.4, 975.1, 354.1,
            987.1, 343.9, 994.9, 335.4, 1006.9, 318.1, 1014.6, 302.9, 1020.6, 287.6, 1023.9, 277.4, 1023.9, 274.4,
            1025.6, 271.1, 1029.9, 247.6, 1031.9, 227.9, 1031.9, 215.4, 1030.6, 215.1, 1023.1, 226.6, 1007.6, 244.1,
            996.9, 253.1, 974.9, 267.1, 964.1, 272.1, 947.9, 278.1, 927.4, 283.4, 912.9, 285.4, 911.9, 286.1,
            880.6, 289.4, 879.6, 290.1, 853.4, 292.4, 824.9, 296.4, 792.1, 304.1, 762.9, 315.1, 736.6, 329.1,
            720.9, 339.4, 702.9, 352.6, 673.9, 376.6, 648.4, 400.1, 629.9, 418.9, 627.1, 420.6, 598.6, 390.9,
            571.4, 364.9, 542.4, 342.6, 527.9, 333.1, 511.9, 324.1, 479.6, 309.9, 447.6, 300.1, 415.9, 294.4,
            356.9, 288.1, 336.4, 285.1, 312.6, 279.9, 296.4, 274.6, 291.1, 272.1, 289.4, 272.1, 287.4, 270.4,
            272.1, 263.1, 252.6, 249.4, 234.9, 231.4, 222.6, 213.6
        ],
        // x 242…359, y 397…754
        [
            288.9, 397.4, 286.4, 400.6, 275.6, 421.6, 264.4, 448.6, 256.6, 472.9, 252.6, 488.9, 247.9, 512.4,
            244.4, 536.6, 242.4, 560.6, 242.1, 591.4, 246.4, 634.1, 250.1, 655.4, 256.1, 679.4, 264.1, 703.4,
            272.4, 723.1, 286.9, 751.6, 288.1, 752.4, 288.4, 754.1, 289.4, 754.4, 283.9, 721.9, 283.6, 696.6,
            285.9, 674.1, 292.1, 648.6, 304.1, 618.9, 319.4, 592.6, 340.4, 565.6, 359.6, 546.4, 359.9, 544.9,
            349.9, 530.9, 339.9, 511.4, 334.4, 495.1, 330.6, 478.9, 329.6, 463.9, 330.1, 448.4, 332.6, 433.9,
            338.6, 413.6, 335.4, 411.9, 320.6, 407.9
        ],
        // x 896…1012, y 397…753
        [
            964.6, 397.4, 958.6, 400.1, 955.6, 400.4, 933.4, 407.9, 916.9, 412.4, 915.6, 413.6, 920.4, 427.6,
            923.4, 440.4, 925.1, 459.9, 924.1, 478.9, 919.9, 497.6, 915.1, 511.1, 905.4, 530.4, 896.4, 543.4,
            896.1, 546.4, 912.1, 560.9, 928.1, 579.1, 936.1, 589.9, 950.6, 613.6, 962.1, 640.1, 968.1, 661.6,
            972.1, 688.9, 971.6, 719.6, 969.4, 735.4, 965.4, 753.9, 967.9, 751.4, 975.6, 737.4, 987.4, 711.4,
            994.4, 692.4, 1001.6, 667.6, 1007.9, 638.4, 1009.9, 623.6, 1011.9, 600.6, 1012.1, 573.4, 1011.6, 552.6,
            1007.9, 519.9, 1003.6, 496.4, 998.6, 475.4, 991.6, 452.6, 983.9, 432.6, 968.1, 400.4, 965.9, 397.6
        ],
        // x 581…673, y 522…643
        [
            603.9, 522.4, 592.1, 542.6, 582.4, 556.6, 581.1, 559.9, 624.4, 639.4, 627.6, 643.6, 661.4, 583.4,
            673.9, 558.9, 650.6, 522.4, 629.4, 528.4, 622.6, 527.9
        ],
        // x 331…583, y 578…746
        [
            331.9, 745.9, 332.6, 746.9, 333.9, 746.9, 352.4, 734.6, 368.4, 725.6, 444.1, 687.9, 496.4, 663.9,
            511.4, 657.9, 514.4, 655.9, 583.6, 626.6, 583.9, 625.6, 555.9, 581.1, 554.4, 580.9, 535.4, 590.9,
            515.9, 597.1, 498.6, 600.1, 479.6, 600.9, 460.1, 599.1, 440.4, 595.1, 416.6, 587.4, 398.4, 578.6,
            395.4, 578.1, 384.6, 588.9, 368.6, 609.6, 355.1, 632.1, 344.1, 656.9, 336.4, 683.4, 332.6, 704.6,
            331.4, 723.4
        ],
        // x 688…882, y 578…741
        [
            688.1, 594.1, 688.1, 597.6, 701.4, 622.4, 722.1, 668.1, 738.1, 708.1, 749.1, 740.1, 750.4, 741.6,
            751.4, 741.6, 788.1, 708.6, 826.4, 671.1, 847.6, 648.9, 867.1, 626.9, 882.4, 606.1, 879.4, 600.9,
            863.9, 582.9, 861.4, 581.1, 847.4, 588.1, 831.4, 594.6, 815.6, 598.9, 800.1, 601.1, 780.1, 601.9,
            752.9, 599.1, 728.6, 592.1, 712.4, 585.1, 699.6, 578.1, 697.9, 578.1, 696.1, 579.9
        ],
        // x 681…922, y 635…884
        [
            900.9, 636.1, 899.6, 635.1, 898.1, 635.9, 879.6, 659.1, 847.6, 693.1, 802.9, 735.1, 750.9, 778.1,
            713.4, 806.4, 684.9, 826.1, 681.1, 829.4, 681.1, 830.4, 726.6, 848.6, 784.6, 867.9, 832.6, 880.1,
            848.4, 883.1, 867.1, 884.4, 879.9, 867.1, 895.9, 839.6, 903.4, 823.4, 914.4, 791.4, 918.1, 774.9,
            921.1, 756.1, 922.6, 727.6, 921.4, 706.4, 916.4, 677.9, 911.6, 661.9
        ],
        // x 336…545, y 686…989
        [
            515.9, 686.1, 447.9, 717.4, 384.6, 748.6, 353.9, 765.1, 350.6, 768.1, 348.4, 768.4, 338.6, 774.6,
            336.4, 777.1, 339.4, 791.1, 345.1, 809.6, 352.6, 828.4, 358.9, 841.4, 371.4, 863.1, 388.9, 887.4,
            402.6, 903.4, 416.9, 917.6, 435.9, 933.9, 448.6, 943.6, 469.6, 957.1, 488.6, 967.6, 505.9, 975.6,
            528.9, 984.4, 545.6, 989.1, 545.9, 987.1, 540.1, 975.4, 532.4, 955.1, 523.9, 927.1, 513.9, 883.9,
            507.6, 842.9, 505.1, 807.4, 504.9, 784.9, 505.9, 753.1, 506.6, 751.9, 509.9, 721.1, 510.9, 719.6,
            511.9, 710.9, 516.9, 688.9, 516.9, 686.4
        ],
        // x 533…841, y 786…999
        [
            533.1, 787.4, 533.6, 809.4, 536.1, 835.9, 540.9, 868.4, 543.1, 879.6, 544.1, 881.1, 546.4, 895.4,
            554.4, 927.1, 564.4, 959.6, 576.9, 991.4, 579.4, 996.1, 580.9, 997.1, 606.6, 999.9, 645.6, 999.9,
            663.4, 998.1, 690.4, 993.6, 719.4, 985.6, 737.6, 979.1, 755.1, 971.6, 783.4, 956.6, 814.9, 935.4,
            831.6, 921.6, 841.6, 911.9, 840.1, 910.6, 832.9, 910.1, 811.1, 906.1, 780.6, 898.4, 752.9, 890.1,
            704.9, 873.1, 672.9, 860.1, 625.4, 838.1, 576.6, 812.1, 534.6, 786.6
        ],
    ]

    /// Eye whites (the pupils are the gaps, filled by the dark eye discs).
    static let whites: [[Double]] = [
        // x 378…558, y 414…560
        [
            390.1, 415.9, 383.1, 431.1, 379.1, 446.9, 378.1, 464.4, 380.1, 481.9, 387.1, 503.4, 396.4, 519.4,
            403.4, 528.4, 410.6, 535.6, 424.9, 546.6, 440.6, 554.6, 458.6, 559.9, 466.4, 560.9, 483.1, 560.9,
            495.6, 558.9, 511.1, 553.9, 529.6, 543.6, 545.1, 530.1, 551.9, 522.1, 558.4, 511.6, 536.6, 496.6,
            521.9, 506.1, 511.9, 510.1, 503.6, 512.1, 485.4, 512.1, 474.4, 509.1, 465.6, 504.9, 457.6, 499.1,
            450.9, 492.1, 444.9, 482.6, 441.9, 475.9, 439.9, 468.1, 439.4, 457.9, 439.9, 449.9, 443.4, 437.4,
            423.4, 427.1, 407.4, 420.1, 391.6, 414.4
        ],
        // x 696…875, y 414…560
        [
            863.6, 414.6, 861.9, 414.4, 858.4, 416.1, 856.6, 416.1, 855.6, 417.1, 839.4, 423.1, 810.9, 437.4,
            813.1, 447.4, 814.1, 448.6, 815.1, 456.4, 815.1, 463.4, 813.1, 473.6, 810.9, 479.9, 804.9, 489.9,
            801.6, 494.1, 791.9, 502.9, 783.4, 507.6, 773.4, 511.1, 760.4, 512.6, 750.4, 512.1, 734.1, 507.1,
            726.6, 503.1, 717.4, 496.6, 696.1, 511.1, 696.1, 512.9, 709.1, 530.1, 724.4, 543.6, 738.6, 551.9,
            748.4, 555.9, 758.1, 558.6, 771.6, 560.9, 787.9, 560.9, 795.1, 559.9, 815.4, 553.9, 827.1, 547.9,
            843.6, 535.6, 856.9, 520.6, 866.9, 503.6, 871.9, 490.4, 871.9, 488.4, 872.9, 487.4, 875.9, 467.4,
            875.9, 455.6, 874.9, 446.9, 870.9, 431.1
        ],
    ]

    /// Opaque eye discs (cx, cy, r): same fit as make_icon.ps1 (bbox width = diameter, r - 1.5).
    static let eyes: [(x: Double, y: Double, r: Double)] = [(468, 471, 88.5), (786, 471, 88.5)]

    // MARK: Drawing

    /// Draws the owl into `rect` of `ctx` (y up, as in AppKit and bitmap contexts), centred and aspect-fit.
    static func draw(in ctx: CGContext, rect: CGRect, style: Style) {
        let target = style == .badge
            ? rect.insetBy(dx: rect.width * badgeInsetRatio, dy: rect.height * badgeInsetRatio)
            : rect
        let source = style == .badge ? badgeBounds : figureCanvas
        let scale = min(target.width / source.width, target.height / source.height)
        guard scale > 0 else { return }

        ctx.saveGState()
        defer { ctx.restoreGState() }
        ctx.translateBy(x: target.midX, y: target.midY)
        ctx.scaleBy(x: scale, y: -scale)
        ctx.translateBy(x: -source.midX, y: -source.midY)
        ctx.setShouldAntialias(true)

        let coralPath = path(coral)
        let whitePath = path(whites)
        switch style {
        case .template:
            ctx.setFillColor(color(0x000000))
            ctx.addPath(coralPath)
            ctx.addPath(whitePath)
            ctx.fillPath()
        case .color, .badge:
            if style == .badge { drawBadge(in: ctx) }
            ctx.setFillColor(color(pupil))
            for eye in eyes {
                ctx.fillEllipse(in: CGRect(x: eye.x - eye.r, y: eye.y - eye.r, width: eye.r * 2, height: eye.r * 2))
            }
            ctx.saveGState()
            ctx.addPath(coralPath)
            ctx.clip()
            if let gradient = coralGradient() {
                ctx.drawLinearGradient(gradient, start: gradientStart, end: gradientEnd,
                                       options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
            }
            ctx.restoreGState()
            ctx.setFillColor(color(eyeWhite))
            ctx.addPath(whitePath)
            ctx.fillPath()
        }
    }

    /// Menu bar template image (status item), `points` square.
    static func menuBarImage(points: CGFloat = 18) -> NSImage {
        let image = NSImage(size: NSSize(width: points, height: points), flipped: false) { rect in
            guard let ctx = NSGraphicsContext.current?.cgContext else { return false }
            OwlLogo.draw(in: ctx, rect: rect, style: .template)
            return true
        }
        image.isTemplate = true
        image.accessibilityDescription = "Owlshot"
        return image
    }

    /// Full-colour image at `points` (windows, toasts, About).
    static func image(points: CGFloat, style: Style = .color) -> NSImage {
        NSImage(size: NSSize(width: points, height: points), flipped: false) { rect in
            guard let ctx = NSGraphicsContext.current?.cgContext else { return false }
            OwlLogo.draw(in: ctx, rect: rect, style: style)
            return true
        }
    }

    /// Renders an sRGB, premultiplied RGBA bitmap `pixels` square.
    static func cgImage(pixels: Int, style: Style) -> CGImage? {
        guard let ctx = bitmapContext(pixels: pixels) else { return nil }
        draw(in: ctx, rect: CGRect(x: 0, y: 0, width: pixels, height: pixels), style: style)
        return ctx.makeImage()
    }

    /// Writes a macOS `.iconset` folder (16...1024 px, badge style) for `iconutil -c icns`.
    static func writeIconset(to directory: URL) throws {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        for base in [16, 32, 128, 256, 512] {
            for factor in [1, 2] {
                let name = factor == 1 ? "icon_\(base)x\(base).png" : "icon_\(base)x\(base)@2x.png"
                guard let image = cgImage(pixels: base * factor, style: .badge) else { throw RenderError.context }
                let url = directory.appendingPathComponent(name)
                guard let dest = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)
                else { throw RenderError.write(url.path) }
                CGImageDestinationAddImage(dest, image, nil)
                guard CGImageDestinationFinalize(dest) else { throw RenderError.write(url.path) }
            }
        }
    }

    /// `--selftest core`: every style renders with the expected coverage, and the pupils of the template are see-through.
    static func selfTest() -> [(name: String, ok: Bool, detail: String)] {
        let expected: [(Style, String, ClosedRange<Double>)] = [
            (.color, "color", 0.30...0.45), (.template, "template", 0.28...0.42), (.badge, "badge", 0.55...0.68),
        ]
        var results: [(name: String, ok: Bool, detail: String)] = []
        for (style, name, range) in expected {
            let cov = coverage(style: style, pixels: 128)
            let ok = cov.map { range.contains($0) } ?? false
            results.append(("logo \(name)", ok, cov.map { String(format: "coverage %.3f", $0) } ?? "render failed"))
        }
        let pupilSeeThrough = alpha(style: .template, pixels: 256, gridPoint: CGPoint(x: 494, y: 452)).map { $0 < 0.1 } ?? false
        results.append(("logo template pupil", pupilSeeThrough, pupilSeeThrough ? "transparent" : "opaque"))
        return results
    }

    // MARK: Private

    /// Square canvas around the figure, so the figure fills `figureFill` of it.
    private static var figureCanvas: CGRect {
        let side = max(figureBounds.width, figureBounds.height) / figureFill
        return CGRect(x: figureBounds.midX - side / 2, y: figureBounds.midY - side / 2, width: side, height: side)
    }

    private static func path(_ polygons: [[Double]]) -> CGPath {
        let result = CGMutablePath()
        for poly in polygons where poly.count >= 6 {
            result.move(to: CGPoint(x: poly[0], y: poly[1]))
            var i = 2
            while i + 1 < poly.count {
                result.addLine(to: CGPoint(x: poly[i], y: poly[i + 1]))
                i += 2
            }
            result.closeSubpath()
        }
        return result
    }

    private static func drawBadge(in ctx: CGContext) {
        let inset = badgeBorderWidth / 2
        let rect = badgeBounds.insetBy(dx: inset, dy: inset)
        let radius = badgeBounds.width * badgeCornerRatio - inset
        let shape = CGPath(roundedRect: rect, cornerWidth: radius, cornerHeight: radius, transform: nil)
        ctx.addPath(shape)
        ctx.setFillColor(color(pupil))
        ctx.fillPath()
        ctx.addPath(shape)
        ctx.setStrokeColor(color(badgeBorder))
        ctx.setLineWidth(badgeBorderWidth)
        ctx.strokePath()
    }

    private static func color(_ rgb: UInt32) -> CGColor {
        CGColor(srgbRed: CGFloat((rgb >> 16) & 0xFF) / 255,
                green: CGFloat((rgb >> 8) & 0xFF) / 255,
                blue: CGFloat(rgb & 0xFF) / 255,
                alpha: 1)
    }

    private static func coralGradient() -> CGGradient? {
        guard let space = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        return CGGradient(colorsSpace: space, colors: [color(coralDeep), color(coralLight)] as CFArray, locations: [0, 1])
    }

    private static func bitmapContext(pixels: Int) -> CGContext? {
        guard pixels > 0, let space = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        let ctx = CGContext(data: nil, width: pixels, height: pixels, bitsPerComponent: 8, bytesPerRow: 0,
                            space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        ctx?.interpolationQuality = .high
        return ctx
    }

    /// Mean alpha of a render, 0...1.
    private static func coverage(style: Style, pixels: Int) -> Double? {
        guard let ctx = bitmapContext(pixels: pixels) else { return nil }
        draw(in: ctx, rect: CGRect(x: 0, y: 0, width: pixels, height: pixels), style: style)
        guard let data = ctx.data else { return nil }
        let bytes = data.bindMemory(to: UInt8.self, capacity: ctx.bytesPerRow * pixels)
        var sum = 0
        for y in 0..<pixels {
            for x in 0..<pixels {
                sum += Int(bytes[y * ctx.bytesPerRow + x * 4 + 3])
            }
        }
        return Double(sum) / Double(255 * pixels * pixels)
    }

    /// Alpha (0...1) of the render at a source-grid point (figure styles).
    private static func alpha(style: Style, pixels: Int, gridPoint: CGPoint) -> Double? {
        guard style != .badge, let ctx = bitmapContext(pixels: pixels) else { return nil }
        draw(in: ctx, rect: CGRect(x: 0, y: 0, width: pixels, height: pixels), style: style)
        guard let data = ctx.data else { return nil }
        let canvas = figureCanvas
        let x = Int((gridPoint.x - canvas.minX) / canvas.width * CGFloat(pixels))
        let row = Int((gridPoint.y - canvas.minY) / canvas.height * CGFloat(pixels))  // bitmap memory is top row first
        guard (0..<pixels).contains(x), (0..<pixels).contains(row) else { return nil }
        let bytes = data.bindMemory(to: UInt8.self, capacity: ctx.bytesPerRow * pixels)
        return Double(bytes[row * ctx.bytesPerRow + x * 4 + 3]) / 255
    }
}
