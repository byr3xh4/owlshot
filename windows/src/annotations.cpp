#include "annotations.h"
#include "gfx.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

ComPtr<ID2D1SolidColorBrush> Brush(ID2D1RenderTarget* rt, uint32_t rgb, float a = 1.0f) {
    ComPtr<ID2D1SolidColorBrush> b;
    rt->CreateSolidColorBrush(gfx::C(rgb, a), &b);
    return b;
}

D2D1_RECT_F Norm(D2D1_POINT_2F a, D2D1_POINT_2F b) {
    return gfx::R(std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y));
}

ComPtr<ID2D1PathGeometry> Polyline(const std::vector<D2D1_POINT_2F>& pts) {
    ComPtr<ID2D1PathGeometry> geo;
    if (pts.empty() || FAILED(gfx::D2D()->CreatePathGeometry(&geo))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return nullptr;
    sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_HOLLOW);
    if (pts.size() == 1) sink->AddLine(gfx::P(pts[0].x + 0.01f, pts[0].y));  // a single click still leaves a round dot
    for (size_t i = 1; i < pts.size(); ++i) sink->AddLine(pts[i]);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    return geo;
}

void DrawArrow(ID2D1RenderTarget* rt, const Annot& a, ID2D1Brush* br) {
    const D2D1_POINT_2F p0 = a.pts[0], p1 = a.pts[1];
    const float dx = p1.x - p0.x, dy = p1.y - p0.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.5f) return;
    const float ux = dx / len, uy = dy / len;
    const float head = std::min(std::max(10.0f, a.width * 3.6f), len * 0.65f);
    const float half = head * 0.55f;
    const D2D1_POINT_2F base = gfx::P(p1.x - ux * head, p1.y - uy * head);
    const D2D1_POINT_2F l = gfx::P(base.x - uy * half, base.y + ux * half);
    const D2D1_POINT_2F r = gfx::P(base.x + uy * half, base.y - ux * half);

    // Shaft stops inside the head so the round cap never pokes out of the tip.
    const D2D1_POINT_2F shaftEnd = gfx::P(base.x + ux * head * 0.25f, base.y + uy * head * 0.25f);
    rt->DrawLine(p0, shaftEnd, br, a.width, gfx::RoundStroke());

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(gfx::D2D()->CreatePathGeometry(&geo))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return;
    sink->BeginFigure(p1, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(l);
    sink->AddLine(r);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    rt->FillGeometry(geo.Get(), br);
    rt->DrawGeometry(geo.Get(), br, std::max(1.0f, a.width * 0.35f), gfx::RoundStroke());  // softened corners
}

void DrawMosaic(ID2D1RenderTarget* rt, const Annot& a, const PixelSrc& src) {
    if (!src.bits || a.pts.size() < 2) return;
    const D2D1_RECT_F rf = Norm(a.pts[0], a.pts[1]);
    RECT r{ static_cast<LONG>(std::floor(rf.left)), static_cast<LONG>(std::floor(rf.top)),
            static_cast<LONG>(std::ceil(rf.right)), static_cast<LONG>(std::ceil(rf.bottom)) };
    r.left = std::clamp<LONG>(r.left, 0, src.w);
    r.right = std::clamp<LONG>(r.right, 0, src.w);
    r.top = std::clamp<LONG>(r.top, 0, src.h);
    r.bottom = std::clamp<LONG>(r.bottom, 0, src.h);
    if (r.right - r.left < 1 || r.bottom - r.top < 1) return;

    const int block = std::max(4, static_cast<int>(std::lround(a.width * 2.5f)));
    const int mw = (r.right - r.left + block - 1) / block;
    const int mh = (r.bottom - r.top + block - 1) / block;

    // Downsample: average every block of the untouched capture once, then reuse until the rect changes.
    if (a.mosaicBlock != block || !EqualRect(&a.mosaicKey, &r) || a.mosaic.size() != static_cast<size_t>(mw) * mh) {
        a.mosaic.assign(static_cast<size_t>(mw) * mh, 0);
        for (int by = 0; by < mh; ++by) {
            const int y0 = r.top + by * block, y1 = std::min<int>(y0 + block, r.bottom);
            for (int bx = 0; bx < mw; ++bx) {
                const int x0 = r.left + bx * block, x1 = std::min<int>(x0 + block, r.right);
                uint32_t sr = 0, sg = 0, sb = 0, n = 0;
                for (int y = y0; y < y1; ++y) {
                    const uint32_t* row = src.bits + static_cast<size_t>(y) * src.w;
                    for (int x = x0; x < x1; ++x) {
                        const uint32_t p = row[x];
                        sr += (p >> 16) & 0xFF;
                        sg += (p >> 8) & 0xFF;
                        sb += p & 0xFF;
                        ++n;
                    }
                }
                if (n) a.mosaic[static_cast<size_t>(by) * mw + bx] = 0xFF000000u | ((sr / n) << 16) | ((sg / n) << 8) | (sb / n);
            }
        }
        a.mosaicKey = r;
        a.mosaicBlock = block;
    }

    // Upsample: nearest-neighbour stretch of the tiny block bitmap back over the region.
    ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(mw), static_cast<UINT32>(mh)), a.mosaic.data(),
                                static_cast<UINT32>(mw) * 4, bp, &bmp)))
        return;
    const float l = static_cast<float>(r.left), t = static_cast<float>(r.top);
    rt->PushAxisAlignedClip(gfx::R(l, t, static_cast<float>(r.right), static_cast<float>(r.bottom)), D2D1_ANTIALIAS_MODE_ALIASED);
    rt->DrawBitmap(bmp.Get(), gfx::R(l, t, l + static_cast<float>(mw * block), t + static_cast<float>(mh * block)), 1.0f,
                   D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    rt->PopAxisAlignedClip();
}

// Black or white, whichever reads better on `rgb`.
uint32_t Contrast(uint32_t rgb) {
    const uint32_t lum = (((rgb >> 16) & 0xFF) * 299 + ((rgb >> 8) & 0xFF) * 587 + (rgb & 0xFF) * 114) / 1000;
    return lum > 150 ? 0x111111 : 0xFFFFFF;
}

void DrawTextAnnot(ID2D1RenderTarget* rt, const Annot& a, ID2D1SolidColorBrush* br, bool caret) {
    const float size = Annot_FontSize(a.width);
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(gfx::DW()->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, size, L"", &fmt)))
        return;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(gfx::DW()->CreateTextLayout(a.text.c_str(), static_cast<UINT32>(a.text.size()), fmt.Get(), 8192.0f, 8192.0f, &layout)))
        return;

    // The click point sits on the middle of the first line, where the caret appears.
    const D2D1_POINT_2F o = gfx::P(a.pts[0].x, a.pts[0].y - size * 0.65f);
    ComPtr<ID2D1SolidColorBrush> ink;
    if (a.pill) {  // filled rounded background in the annotation color, text in black/white on top
        DWRITE_TEXT_METRICS m{};
        layout->GetMetrics(&m);
        const float tw = std::max(m.widthIncludingTrailingWhitespace, size * 0.35f), th = std::max(m.height, size * 1.3f);
        const float px = size * 0.45f, py = size * 0.18f;
        const D2D1_RECT_F bg = gfx::R(o.x - px, o.y - py, o.x + tw + px, o.y + th + py);
        gfx::FillRound(rt, bg, std::min((bg.bottom - bg.top) * 0.5f, size * 0.8f), br);
        rt->CreateSolidColorBrush(gfx::C(Contrast(a.color)), &ink);
        if (ink) br = ink.Get();
    }
    if (!a.text.empty() && a.pill) {
        rt->DrawTextLayout(o, layout.Get(), br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    } else if (!a.text.empty()) {
        const float sh = std::max(1.0f, size / 22.0f);
        ComPtr<ID2D1SolidColorBrush> shadow = Brush(rt, 0x000000, a.color == 0xFFFFFF ? 0.55f : 0.30f);
        if (shadow) rt->DrawTextLayout(gfx::P(o.x + sh, o.y + sh), layout.Get(), shadow.Get());
        rt->DrawTextLayout(o, layout.Get(), br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);  // typed emoji keep their colors
    }
    if (caret) {
        const UINT32 n = static_cast<UINT32>(a.text.size());
        FLOAT cx = 0, cy = 0;
        DWRITE_HIT_TEST_METRICS m{};
        layout->HitTestTextPosition(n ? n - 1 : 0, n ? TRUE : FALSE, &cx, &cy, &m);
        if (n && a.text.back() == L'\n') {  // caret belongs at the start of the new empty line
            cx = 0;
            cy += m.height;
        }
        const float x = o.x + cx + 1.0f;
        rt->DrawLine(gfx::P(x, o.y + cy), gfx::P(x, o.y + cy + m.height), br, std::max(1.5f, size / 16.0f));
    }
}

// Color emoji (Segoe UI Emoji color glyphs), centered on the click point.
void DrawStamp(ID2D1RenderTarget* rt, const Annot& a, ID2D1SolidColorBrush* br) {
    if (a.text.empty()) return;
    const float size = Annot_StampSize(a.width);
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(gfx::DW()->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, size, L"", &fmt)))
        return;
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    const float h = size * 1.5f;
    const D2D1_RECT_F r = gfx::R(a.pts[0].x - h, a.pts[0].y - h * 0.5f, a.pts[0].x + h, a.pts[0].y + h * 0.5f);
    rt->DrawText(a.text.c_str(), static_cast<UINT32>(a.text.size()), fmt.Get(), r, br,
                 D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

// Numbered step badge: filled circle in the annotation color, number in black/white.
void DrawStep(ID2D1RenderTarget* rt, const Annot& a, ID2D1SolidColorBrush* br) {
    const float d = Annot_StepDiameter(a.width), r = d * 0.5f;
    const D2D1_POINT_2F c = a.pts[0];
    ComPtr<ID2D1SolidColorBrush> shadow = Brush(rt, 0x000000, 0.35f);
    if (shadow) rt->FillEllipse(D2D1::Ellipse(gfx::P(c.x, c.y + std::max(1.0f, d / 18.0f)), r, r), shadow.Get());
    rt->FillEllipse(D2D1::Ellipse(c, r, r), br);
    ComPtr<ID2D1SolidColorBrush> ring = Brush(rt, 0xFFFFFF, 0.9f);
    if (ring) rt->DrawEllipse(D2D1::Ellipse(c, r, r), ring.Get(), std::max(1.5f, d / 14.0f));
    ComPtr<IDWriteTextFormat> fmt;
    const float fs = d * (a.text.size() > 2 ? 0.40f : 0.55f);
    if (FAILED(gfx::DW()->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, fs, L"", &fmt)))
        return;
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<ID2D1SolidColorBrush> ink = Brush(rt, Contrast(a.color));
    if (ink) rt->DrawText(a.text.c_str(), static_cast<UINT32>(a.text.size()), fmt.Get(), gfx::R(c.x - d, c.y - r, c.x + d, c.y + r), ink.Get());
}

// Circular loupe: the capture under the circle, zoomed 2x/3x, with a ring in the annotation color.
void DrawMagnifier(ID2D1RenderTarget* rt, const Annot& a, const PixelSrc& src, ID2D1SolidColorBrush* br) {
    if (!src.bits || a.pts.size() < 2) return;
    const D2D1_POINT_2F c = a.pts[0];
    const float dx = a.pts[1].x - c.x, dy = a.pts[1].y - c.y;
    const float r = std::sqrt(dx * dx + dy * dy);
    if (r < 4.0f) return;
    const float zoom = std::clamp(a.zoom, 1.5f, 4.0f);
    const float sr = r / zoom;
    const int x0 = std::clamp(static_cast<int>(std::floor(c.x - sr)), 0, src.w - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(c.y - sr)), 0, src.h - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil(c.x + sr)), x0 + 1, src.w);
    const int y1 = std::clamp(static_cast<int>(std::ceil(c.y + sr)), y0 + 1, src.h);
    const int w = x1 - x0, h = y1 - y0;
    std::vector<uint32_t> px(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        memcpy(px.data() + static_cast<size_t>(y) * w, src.bits + static_cast<size_t>(y0 + y) * src.w + x0, static_cast<size_t>(w) * 4);
    ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)), px.data(), static_cast<UINT32>(w) * 4, bp, &bmp)))
        return;
    ComPtr<ID2D1EllipseGeometry> circle;
    if (FAILED(gfx::D2D()->CreateEllipseGeometry(D2D1::Ellipse(c, r, r), &circle))) return;
    ComPtr<ID2D1SolidColorBrush> shadow = Brush(rt, 0x000000, 0.35f);
    if (shadow) rt->DrawEllipse(D2D1::Ellipse(gfx::P(c.x, c.y + 2.0f), r + 1.0f, r + 1.0f), shadow.Get(), 4.0f);
    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), circle.Get()), nullptr);
    const D2D1_RECT_F dst = gfx::R(c.x + (static_cast<float>(x0) - c.x) * zoom, c.y + (static_cast<float>(y0) - c.y) * zoom,
                                   c.x + (static_cast<float>(x1) - c.x) * zoom, c.y + (static_cast<float>(y1) - c.y) * zoom);
    rt->DrawBitmap(bmp.Get(), dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    rt->PopLayer();
    rt->DrawEllipse(D2D1::Ellipse(c, r, r), br, std::max(2.5f, a.width * 0.75f));
}

// GIF sticker: first frame (premultiplied), centered, longest side = Annot_StickerSide.
void DrawSticker(ID2D1RenderTarget* rt, const Annot& a) {
    if (!a.image || a.image->Empty()) return;
    if (!a.bitmap || a.bitmapRt != rt) {
        a.bitmap.Reset();
        const D2D1_BITMAP_PROPERTIES bp =
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(a.image->w), static_cast<UINT32>(a.image->h)), a.image->px.data(),
                                    static_cast<UINT32>(a.image->w) * 4, bp, &a.bitmap)))
            return;
        a.bitmapRt = rt;
    }
    const float side = Annot_StickerSide(a.width);
    const float k = side / static_cast<float>(std::max(a.image->w, a.image->h));
    const float w = static_cast<float>(a.image->w) * k, h = static_cast<float>(a.image->h) * k;
    const D2D1_POINT_2F c = a.pts[0];
    rt->DrawBitmap(a.bitmap.Get(), gfx::R(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f), 1.0f,
                   k >= 1.0f ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

} // namespace

float Annot_FontSize(float width) { return 8.0f + width * 3.0f; }
float Annot_StampSize(float width) { return Annot_FontSize(width) * 1.8f; }
float Annot_StepDiameter(float width) { return 14.0f + width * 4.0f; }
float Annot_StickerSide(float width) { return std::clamp(width * 30.0f, 48.0f, 720.0f); }

namespace {

D2D1_RECT_F TextBounds(const Annot& a) {
    const float size = Annot_FontSize(a.width);
    const D2D1_POINT_2F o = gfx::P(a.pts[0].x, a.pts[0].y - size * 0.65f);
    float tw = size * 0.35f, th = size * 1.3f;
    ComPtr<IDWriteTextFormat> fmt;
    ComPtr<IDWriteTextLayout> layout;
    if (SUCCEEDED(gfx::DW()->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, size, L"", &fmt))) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (SUCCEEDED(gfx::DW()->CreateTextLayout(a.text.c_str(), static_cast<UINT32>(a.text.size()), fmt.Get(), 8192.0f, 8192.0f, &layout))) {
            DWRITE_TEXT_METRICS m{};
            layout->GetMetrics(&m);
            tw = std::max(m.widthIncludingTrailingWhitespace, tw);
            th = std::max(m.height, a.pill ? th : 1.0f);
        }
    }
    const float px = a.pill ? size * 0.45f : 0.0f, py = a.pill ? size * 0.18f : 0.0f;
    return gfx::R(o.x - px, o.y - py, o.x + tw + px, o.y + th + py);
}

float SegDist2(D2D1_POINT_2F p, D2D1_POINT_2F a, D2D1_POINT_2F b) {
    const float vx = b.x - a.x, vy = b.y - a.y, wx = p.x - a.x, wy = p.y - a.y;
    const float l2 = vx * vx + vy * vy;
    const float t = l2 > 0.0f ? std::clamp((wx * vx + wy * vy) / l2, 0.0f, 1.0f) : 0.0f;
    const float dx = wx - t * vx, dy = wy - t * vy;
    return dx * dx + dy * dy;
}

} // namespace

D2D1_RECT_F Annot_Bounds(const Annot& a) {
    if (a.pts.empty()) return D2D1_RECT_F{};
    const D2D1_POINT_2F c = a.pts[0];
    switch (a.tool) {
    case Tool::Text:
        return TextBounds(a);
    case Tool::Stamp: {
        const float h = Annot_StampSize(a.width) * 0.62f;
        return gfx::R(c.x - h, c.y - h, c.x + h, c.y + h);
    }
    case Tool::Step: {
        const float r = Annot_StepDiameter(a.width) * 0.5f;
        return gfx::R(c.x - r, c.y - r, c.x + r, c.y + r);
    }
    case Tool::Sticker: {
        float w = Annot_StickerSide(a.width), h = w;
        if (a.image && !a.image->Empty()) {
            const float k = w / static_cast<float>(std::max(a.image->w, a.image->h));
            w = static_cast<float>(a.image->w) * k;
            h = static_cast<float>(a.image->h) * k;
        }
        return gfx::R(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
    }
    case Tool::Magnifier: {
        if (a.pts.size() < 2) break;
        const float dx = a.pts[1].x - c.x, dy = a.pts[1].y - c.y;
        const float r = std::sqrt(dx * dx + dy * dy);
        return gfx::R(c.x - r, c.y - r, c.x + r, c.y + r);
    }
    default: {
        float l = c.x, t = c.y, r = c.x, b = c.y;
        for (const D2D1_POINT_2F& p : a.pts) {
            l = std::min(l, p.x);
            t = std::min(t, p.y);
            r = std::max(r, p.x);
            b = std::max(b, p.y);
        }
        const float half = a.tool == Tool::Highlighter ? a.width * 1.5f
                         : a.tool == Tool::Arrow       ? std::max(a.width * 0.5f, std::max(10.0f, a.width * 3.6f) * 0.55f)
                         : (a.tool == Tool::Pixelate || a.tool == Tool::Spotlight) ? 0.0f
                                                                                    : a.width * 0.5f;
        return gfx::R(l - half, t - half, r + half, b + half);
    }
    }
    return gfx::R(c.x, c.y, c.x, c.y);
}

bool Annot_HitTest(const Annot& a, D2D1_POINT_2F p, float slop) {
    if (a.pts.empty()) return false;
    if (a.tool == Tool::Arrow || a.tool == Tool::Pen || a.tool == Tool::Highlighter) {  // near the stroke itself
        const float tol = (a.tool == Tool::Highlighter ? a.width * 1.5f : a.width * 0.5f) + slop;
        const float tol2 = tol * tol;
        if (a.pts.size() == 1) return SegDist2(p, a.pts[0], a.pts[0]) <= tol2;
        for (size_t i = 1; i < a.pts.size(); ++i)
            if (SegDist2(p, a.pts[i - 1], a.pts[i]) <= tol2) return true;
        if (a.tool == Tool::Arrow) {  // the head is wider than the shaft
            const D2D1_RECT_F b = Annot_Bounds(a);
            const D2D1_POINT_2F tip = a.pts.back();
            const float head = std::max(10.0f, a.width * 3.6f);
            return p.x >= b.left && p.x <= b.right && p.y >= b.top && p.y <= b.bottom &&
                   (p.x - tip.x) * (p.x - tip.x) + (p.y - tip.y) * (p.y - tip.y) <= (head + slop) * (head + slop);
        }
        return false;
    }
    if (a.tool == Tool::Rect && a.pts.size() >= 2) {  // the outline, not the hollow inside
        const D2D1_RECT_F r = Norm(a.pts[0], a.pts[1]);
        const D2D1_POINT_2F tl = gfx::P(r.left, r.top), tr = gfx::P(r.right, r.top), br = gfx::P(r.right, r.bottom), bl = gfx::P(r.left, r.bottom);
        const float tol = a.width * 0.5f + slop, tol2 = tol * tol;
        return SegDist2(p, tl, tr) <= tol2 || SegDist2(p, tr, br) <= tol2 || SegDist2(p, br, bl) <= tol2 || SegDist2(p, bl, tl) <= tol2;
    }
    const D2D1_RECT_F b = Annot_Bounds(a);
    return p.x >= b.left - slop && p.x <= b.right + slop && p.y >= b.top - slop && p.y <= b.bottom + slop;
}

void Annot_Offset(Annot& a, float dx, float dy) {
    for (D2D1_POINT_2F& p : a.pts) {
        p.x += dx;
        p.y += dy;
    }
}

int Annot_Pick(const std::vector<Annot>& list, D2D1_POINT_2F p, float slop) {
    for (size_t i = list.size(); i-- > 0;)
        if (Annot_HitTest(list[i], p, slop)) return static_cast<int>(i);
    return -1;
}

namespace {

D2D1_POINT_2F Corner(const D2D1_RECT_F& r, int i) {
    switch (i & 3) {
    case 0: return gfx::P(r.left, r.top);
    case 1: return gfx::P(r.right, r.top);
    case 2: return gfx::P(r.right, r.bottom);
    default: return gfx::P(r.left, r.bottom);
    }
}

// Uniformly scaled layers: visual size for a `width`, its inverse, and the allowed width range.
float SizeFor(Tool t, float w) {
    switch (t) {
    case Tool::Stamp: return Annot_StampSize(w);
    case Tool::Step: return Annot_StepDiameter(w);
    case Tool::Sticker: return w * 30.0f;
    default: return Annot_FontSize(w);
    }
}
float WidthFor(Tool t, float size) {
    switch (t) {
    case Tool::Stamp: return (size / 1.8f - 8.0f) / 3.0f;
    case Tool::Step: return (size - 14.0f) / 4.0f;
    case Tool::Sticker: return size / 30.0f;
    default: return (size - 8.0f) / 3.0f;
    }
}
float MaxWidth(Tool t) { return t == Tool::Sticker ? 24.0f : t == Tool::Step ? 30.0f : 40.0f; }
float MinWidth(Tool t) { return t == Tool::Sticker ? 1.6f : 1.0f; }

} // namespace

std::vector<D2D1_POINT_2F> Annot_Handles(const Annot& a, float pad) {
    if (a.pts.empty()) return {};
    if (a.tool == Tool::Arrow) return { a.pts.front(), a.pts.back() };
    const D2D1_RECT_F b = gfx::Inflate(Annot_Bounds(a), pad);
    return { Corner(b, 0), Corner(b, 1), Corner(b, 2), Corner(b, 3) };
}

void Annot_Resize(Annot& a, const Annot& orig, int h, D2D1_POINT_2F p, float pad) {
    if (orig.pts.empty()) return;
    a.pts = orig.pts;
    a.width = orig.width;
    if (orig.tool == Tool::Arrow) {  // endpoints: length and angle
        a.pts[h == 0 ? 0 : a.pts.size() - 1] = p;
        return;
    }
    const D2D1_RECT_F ob = Annot_Bounds(orig);
    const D2D1_POINT_2F anchor = Corner(ob, h + 2), from = Corner(ob, h);
    const float sx = from.x >= anchor.x ? 1.0f : -1.0f, sy = from.y >= anchor.y ? 1.0f : -1.0f;
    // The handle sits `pad` outside the bounds corner; never flip past the anchor.
    const float w = std::max(8.0f, (p.x - anchor.x) * sx - pad);
    const float hh = std::max(8.0f, (p.y - anchor.y) * sy - pad);
    const float ow = std::max(1.0f, ob.right - ob.left), oh = std::max(1.0f, ob.bottom - ob.top);
    auto box = [&](float bw, float bh) { return Norm(anchor, gfx::P(anchor.x + sx * bw, anchor.y + sy * bh)); };

    switch (orig.tool) {
    case Tool::Rect:
    case Tool::Pixelate:
    case Tool::Spotlight: {
        if (orig.pts.size() < 2) return;
        const float half = orig.tool == Tool::Rect ? orig.width * 0.5f : 0.0f;
        const D2D1_RECT_F nb = box(std::max(w, half * 2.0f + 4.0f), std::max(hh, half * 2.0f + 4.0f));
        a.pts = { gfx::P(nb.left + half, nb.top + half), gfx::P(nb.right - half, nb.bottom - half) };
        return;
    }
    case Tool::Pen:
    case Tool::Highlighter: {
        const D2D1_RECT_F nb = box(w, hh);
        const float kx = (nb.right - nb.left) / ow, ky = (nb.bottom - nb.top) / oh;
        for (D2D1_POINT_2F& q : a.pts) q = gfx::P(nb.left + (q.x - ob.left) * kx, nb.top + (q.y - ob.top) * ky);
        return;
    }
    case Tool::Magnifier: {  // stays a circle
        if (orig.pts.size() < 2) return;
        const float side = std::max(24.0f, std::max(w, hh));
        const D2D1_RECT_F nb = box(side, side);
        const D2D1_POINT_2F c = gfx::P((nb.left + nb.right) * 0.5f, (nb.top + nb.bottom) * 0.5f);
        a.pts[0] = c;
        a.pts[1] = gfx::P(c.x + side * 0.5f, c.y);
        return;
    }
    default: {  // Text / Stamp / Step / Sticker: uniform scale, then re-anchor the opposite corner
        const Tool t = orig.tool;
        const float k = std::max(w / ow, hh / oh);
        a.width = std::clamp(WidthFor(t, SizeFor(t, orig.width) * k), std::min(MinWidth(t), orig.width),
                             std::max(MaxWidth(t), orig.width));
        const D2D1_POINT_2F na = Corner(Annot_Bounds(a), h + 2);
        Annot_Offset(a, anchor.x - na.x, anchor.y - na.y);
        return;
    }
    }
}

void Annot_DrawSpotlights(ID2D1RenderTarget* rt, const D2D1_RECT_F& area, const std::vector<Annot>& list, const Annot* live) {
    ComPtr<ID2D1Geometry> holes;
    auto add = [&](const Annot& a) {
        if (a.tool != Tool::Spotlight || a.pts.size() < 2) return;
        ComPtr<ID2D1RectangleGeometry> r;
        if (FAILED(gfx::D2D()->CreateRectangleGeometry(Norm(a.pts[0], a.pts[1]), &r))) return;
        if (!holes) {
            holes = r;
            return;
        }
        ComPtr<ID2D1PathGeometry> merged;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(gfx::D2D()->CreatePathGeometry(&merged)) || FAILED(merged->Open(&sink))) return;
        if (SUCCEEDED(holes->CombineWithGeometry(r.Get(), D2D1_COMBINE_MODE_UNION, nullptr, sink.Get())) && SUCCEEDED(sink->Close()))
            holes = merged;
    };
    for (const Annot& a : list) add(a);
    if (live) add(*live);
    if (!holes) return;
    ComPtr<ID2D1RectangleGeometry> outer;
    ComPtr<ID2D1PathGeometry> dim;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(gfx::D2D()->CreateRectangleGeometry(area, &outer)) || FAILED(gfx::D2D()->CreatePathGeometry(&dim)) || FAILED(dim->Open(&sink)))
        return;
    if (FAILED(outer->CombineWithGeometry(holes.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get())) || FAILED(sink->Close())) return;
    if (ComPtr<ID2D1SolidColorBrush> shade = Brush(rt, 0x000000, 0.58f)) rt->FillGeometry(dim.Get(), shade.Get());
}

void Annot_Draw(ID2D1RenderTarget* rt, const Annot& a, const PixelSrc& src, bool caret) {
    if (a.pts.empty()) return;
    if (a.tool == Tool::Pixelate) {
        DrawMosaic(rt, a, src);
        return;
    }
    ComPtr<ID2D1SolidColorBrush> br = Brush(rt, a.color, a.tool == Tool::Highlighter ? 0.40f : 1.0f);
    if (!br) return;
    switch (a.tool) {
    case Tool::Arrow:
        if (a.pts.size() >= 2) DrawArrow(rt, a, br.Get());
        break;
    case Tool::Rect:
        if (a.pts.size() >= 2) rt->DrawRectangle(Norm(a.pts[0], a.pts[1]), br.Get(), a.width);
        break;
    case Tool::Pen:
    case Tool::Highlighter:
        if (ComPtr<ID2D1PathGeometry> geo = Polyline(a.pts))
            rt->DrawGeometry(geo.Get(), br.Get(), a.tool == Tool::Highlighter ? a.width * 3.0f : a.width, gfx::RoundStroke());
        break;
    case Tool::Text:
        DrawTextAnnot(rt, a, br.Get(), caret);
        break;
    case Tool::Stamp:
        DrawStamp(rt, a, br.Get());
        break;
    case Tool::Step:
        DrawStep(rt, a, br.Get());
        break;
    case Tool::Magnifier:
        DrawMagnifier(rt, a, src, br.Get());
        break;
    case Tool::Sticker:
        DrawSticker(rt, a);
        break;
    case Tool::Spotlight:  // drawn by Annot_DrawSpotlights; a thin outline marks the clear area
        if (a.pts.size() >= 2)
            if (ComPtr<ID2D1SolidColorBrush> edge = Brush(rt, 0xFFFFFF, 0.55f)) rt->DrawRectangle(Norm(a.pts[0], a.pts[1]), edge.Get(), 1.0f);
        break;
    default:
        break;
    }
}

void Annot_DrawAll(ID2D1RenderTarget* rt, const std::vector<Annot>& list, const PixelSrc& src, const D2D1_RECT_F& area) {
    Annot_DrawSpotlights(rt, area, list);
    for (const Annot& a : list) Annot_Draw(rt, a, src, false);
}

Image Annot_Render(const PixelSrc& src, RECT sel, const std::vector<Annot>& list) {
    Image img = Image_Crop(src.bits, src.w, src.h, sel);
    if (img.Empty() || list.empty()) return img;
    const LONG ox = std::max<LONG>(sel.left, 0), oy = std::max<LONG>(sel.top, 0);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = img.w;
    bi.bmiHeader.biHeight = -img.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC mem = CreateCompatibleDC(nullptr);
    if (!mem) return img;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        return img;
    }
    HGDIOBJ old = SelectObject(mem, dib);

    // Software target: no texture-size limit, and 1 DIP == 1 pixel so the export is the capture's native resolution.
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    ComPtr<ID2D1DCRenderTarget> rt;
    bool ok = false;
    if (SUCCEEDED(gfx::D2D()->CreateDCRenderTarget(&props, &rt))) {
        RECT rc{ 0, 0, img.w, img.h };
        ComPtr<ID2D1Bitmap> base;
        const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (SUCCEEDED(rt->BindDC(mem, &rc)) &&
            SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(img.w), static_cast<UINT32>(img.h)), img.px.data(),
                                       static_cast<UINT32>(img.w) * 4, bp, &base))) {
            rt->BeginDraw();
            rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            rt->DrawBitmap(base.Get(), gfx::R(0, 0, static_cast<float>(img.w), static_cast<float>(img.h)), 1.0f,
                           D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            rt->SetTransform(D2D1::Matrix3x2F::Translation(-static_cast<float>(ox), -static_cast<float>(oy)));
            Annot_DrawAll(rt.Get(), list, src,
                          gfx::R(static_cast<float>(sel.left), static_cast<float>(sel.top), static_cast<float>(sel.right),
                                 static_cast<float>(sel.bottom)));
            ok = SUCCEEDED(rt->EndDraw());
        }
    }
    GdiFlush();
    if (ok) {
        const uint32_t* p = static_cast<const uint32_t*>(bits);
        for (size_t i = 0; i < img.px.size(); ++i) img.px[i] = p[i] | 0xFF000000u;
    }
    rt.Reset();
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    return img;
}
