#pragma once
#include <windows.h>
#include <d2d1.h>
#include <cstdint>
#include <string>
#include <vector>
#include "image_utils.h"

// Tool values 1..7 double as the overlay dock button ids, keep them in dock order.
enum class Tool : uint8_t { None = 0, Arrow, Rect, Pen, Highlighter, Pixelate, Text, Stamp };

// 12 high-contrast annotation colors (same order as macOS `Theme.annotationColors`): vivid, neon highlighter,
// and tones that read on both dark and light screenshots.
inline constexpr uint32_t kPalette[12] = {
    0xFF4757, 0xFF9F1C, 0xFFE600, 0x2ED573, 0x39FF14, 0x00E5FF,
    0x1E90FF, 0xA55EEA, 0xFF2D95, 0xFFFFFF, 0x8A8F9D, 0x111111,
};

// Emoji / stamp picker (same order as macOS `Theme.stampEmojis`).
inline constexpr const wchar_t* kStamps[10] = {
    L"\U0001F525", L"\u2705", L"\u274C", L"\U0001F440", L"\u2764\uFE0F",
    L"\U0001F44D", L"\U0001F389", L"\u26A0\uFE0F", L"\U0001F4A1", L"\U0001F602",
};

// Read-only view of the frozen capture (top-down BGRA), used by the mosaic tool.
struct PixelSrc {
    const uint32_t* bits = nullptr;
    int w = 0;
    int h = 0;
};

// One non-destructive layer. Points are in capture (virtual-screen) pixel coordinates, so the
// same list renders identically on the live overlay and on the native-resolution export.
struct Annot {
    Tool tool = Tool::None;
    uint32_t color = kPalette[0];
    float width = 4.0f;                 // stroke width in physical pixels (text: drives the font size)
    std::vector<D2D1_POINT_2F> pts;     // Arrow/Rect/Pixelate: 2 points; Pen/Highlighter: path; Text/Stamp: origin/center
    std::wstring text;

    // Mosaic cache (Pixelate only): averaged block colors for the last rect it was computed for.
    mutable std::vector<uint32_t> mosaic;
    mutable RECT mosaicKey{};
    mutable int mosaicBlock = 0;
};

float Annot_FontSize(float width);
float Annot_StampSize(float width);

void Annot_Draw(ID2D1RenderTarget* rt, const Annot& a, const PixelSrc& src, bool caret = false);
void Annot_DrawAll(ID2D1RenderTarget* rt, const std::vector<Annot>& list, const PixelSrc& src);

// Crops `sel` out of the capture and bakes every annotation into it at native resolution.
Image Annot_Render(const PixelSrc& src, RECT sel, const std::vector<Annot>& list);
