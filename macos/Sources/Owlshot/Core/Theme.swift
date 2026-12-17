import AppKit

/// Palette and fonts shared by every window (dark charcoal + coral + mint).
enum Theme {
    static let bg = NSColor(hex: 0x181A1F)          // window background (charcoal)
    static let surface = NSColor(hex: 0x20232A)     // cards, dock, pills
    static let surfaceHi = NSColor(hex: 0x292D35)   // hovered / active surface
    static let border = NSColor(hex: 0x2C3038)      // 1 px hairlines
    static let text = NSColor(hex: 0xECEDEF)
    static let textDim = NSColor(hex: 0xA3A6AE)
    static let textMuted = NSColor(hex: 0x6E727B)
    static let coral = NSColor(hex: 0xFF6B5B)       // brand accent
    static let mint = NSColor(hex: 0x3CD094)        // primary confirmation (Copy)
    static let stop = NSColor(hex: 0xFF4757)        // recording / destructive
    static let icon = NSColor(hex: 0xE2E4E9)
    static let dim = NSColor(hex: 0x0B0D12, alpha: 0.45)   // capture overlay backdrop

    /// 12 high-contrast annotation colours (dock colour picker), same order as Windows `kPalette`:
    /// vivid, neon highlighter, and tones that read on both dark and light screenshots.
    static let annotationColors: [NSColor] = ([
        0xFF4757, 0xFF9F1C, 0xFFE600, 0x2ED573, 0x39FF14, 0x00E5FF,
        0x1E90FF, 0xA55EEA, 0xFF2D95, 0xFFFFFF, 0x8A8F9D, 0x111111,
    ] as [UInt32]).map { NSColor(hex: $0) }
    /// Emoji / stamp picker, same order as Windows `kStamps`.
    static let stampEmojis = ["🔥", "✅", "❌", "👀", "❤️", "👍", "🎉", "⚠️", "💡", "😂"]
    /// Annotation stroke widths in points.
    static let strokeWidths: [CGFloat] = [2, 4, 8, 14]

    static func font(_ size: CGFloat, _ weight: NSFont.Weight = .regular) -> NSFont {
        .systemFont(ofSize: size, weight: weight)
    }

    static func mono(_ size: CGFloat, _ weight: NSFont.Weight = .medium) -> NSFont {
        .monospacedDigitSystemFont(ofSize: size, weight: weight)
    }
}

extension NSColor {
    convenience init(hex: UInt32, alpha: CGFloat = 1) {
        self.init(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255,
                  green: CGFloat((hex >> 8) & 0xFF) / 255,
                  blue: CGFloat(hex & 0xFF) / 255,
                  alpha: alpha)
    }

    /// "#RRGGBB" in sRGB.
    var hexString: String {
        guard let c = usingColorSpace(.sRGB) else { return "#000000" }
        let r = Int((c.redComponent * 255).rounded()), g = Int((c.greenComponent * 255).rounded())
        let b = Int((c.blueComponent * 255).rounded())
        return String(format: "#%02X%02X%02X", r, g, b)
    }
}
