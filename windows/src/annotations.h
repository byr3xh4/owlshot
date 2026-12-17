#pragma once
#include <windows.h>
#include <d2d1.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "gfx.h"
#include "image_utils.h"

// Tool values 1..10 double as the overlay dock button ids, keep them in dock order. Sticker (a GIF's first frame)
// is chosen in the Emoji & GIF picker, not from its own dock button. Select (pick / move / delete placed layers) is the
// first dock button but has its own id, so the drawing tools keep theirs.
enum class Tool : uint8_t { None = 0, Arrow, Rect, Pen, Highlighter, Pixelate, Text, Stamp, Step, Spotlight, Magnifier, Sticker, Select };

// 12 high-contrast annotation colors (same order as macOS `Theme.annotationColors`): vivid, neon highlighter,
// and tones that read on both dark and light screenshots.
inline constexpr uint32_t kPalette[12] = {
    0xFF4757, 0xFF9F1C, 0xFFE600, 0x2ED573, 0x39FF14, 0x00E5FF,
    0x1E90FF, 0xA55EEA, 0xFF2D95, 0xFFFFFF, 0x8A8F9D, 0x111111,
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
    std::vector<D2D1_POINT_2F> pts;     // Arrow/Rect/Pixelate/Spotlight: 2 corners; Magnifier: center + edge;
                                        // Pen/Highlighter: path; Text: origin; Stamp/Step/Sticker: center
    std::wstring text;                  // Text, Stamp (emoji), Step (number)
    bool pill = false;                  // Text: filled rounded background in `color`
    float zoom = 2.0f;                  // Magnifier: 2x or 3x
    std::shared_ptr<const Image> image; // Sticker: premultiplied BGRA first frame

    // Sticker cache: D2D bitmap for the render target it was created on.
    mutable ComPtr<ID2D1Bitmap> bitmap;
    mutable ID2D1RenderTarget* bitmapRt = nullptr;

    // Mosaic cache (Pixelate only): averaged block colors for the last rect it was computed for.
    mutable std::vector<uint32_t> mosaic;
    mutable RECT mosaicKey{};
    mutable int mosaicBlock = 0;
};

float Annot_FontSize(float width);
float Annot_StampSize(float width);
float Annot_StepDiameter(float width);
float Annot_StickerSide(float width);   // longest side of a stamped GIF frame

// Select tool: visual bounds of a placed layer, whether `p` grabs it, and moving it by (dx, dy).
D2D1_RECT_F Annot_Bounds(const Annot& a);
bool Annot_HitTest(const Annot& a, D2D1_POINT_2F p, float slop);
void Annot_Offset(Annot& a, float dx, float dy);
// Index of the topmost layer under `p`, or -1.
int Annot_Pick(const std::vector<Annot>& list, D2D1_POINT_2F p, float slop);
// Select tool resizing. Handles: Arrow = its start / end points; every other layer = the corners (TL, TR, BR, BL) of
// Annot_Bounds inflated by `pad` (the selection box). Annot_Resize rebuilds `a` from `orig` with handle `h` dragged to
// `p`, the opposite corner anchored: shapes and strokes stretch, Magnifier stays round, Text / Emoji / Step / GIF scale
// uniformly through their size (`width`) within sensible limits.
std::vector<D2D1_POINT_2F> Annot_Handles(const Annot& a, float pad);
void Annot_Resize(Annot& a, const Annot& orig, int h, D2D1_POINT_2F p, float pad);

void Annot_Draw(ID2D1RenderTarget* rt, const Annot& a, const PixelSrc& src, bool caret = false);
// Dims `area` outside every Spotlight rect in `list` (+ `live`, the one being dragged); draw before the other layers.
void Annot_DrawSpotlights(ID2D1RenderTarget* rt, const D2D1_RECT_F& area, const std::vector<Annot>& list, const Annot* live = nullptr);
// Spotlight dimming first, then every layer in order.
void Annot_DrawAll(ID2D1RenderTarget* rt, const std::vector<Annot>& list, const PixelSrc& src, const D2D1_RECT_F& area);

// Crops `sel` out of the capture and bakes every annotation into it at native resolution.
Image Annot_Render(const PixelSrc& src, RECT sel, const std::vector<Annot>& list);
