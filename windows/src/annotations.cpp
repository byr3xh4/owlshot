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
    if (!a.text.empty()) {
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

} // namespace

float Annot_FontSize(float width) { return 8.0f + width * 3.0f; }
float Annot_StampSize(float width) { return Annot_FontSize(width) * 1.8f; }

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
    default:
        break;
    }
}

void Annot_DrawAll(ID2D1RenderTarget* rt, const std::vector<Annot>& list, const PixelSrc& src) {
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
            Annot_DrawAll(rt.Get(), list, src);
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
