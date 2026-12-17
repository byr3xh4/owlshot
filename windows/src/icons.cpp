#include "icons.h"
#include "gfx.h"
#include <cmath>
#include <initializer_list>

namespace {

struct Pen {
    ID2D1RenderTarget* rt;
    ID2D1Brush* br;
    float ox, oy, k, sw;

    D2D1_POINT_2F p(float x, float y) const { return D2D1::Point2F(ox + x * k, oy + y * k); }

    void line(float x1, float y1, float x2, float y2) const {
        rt->DrawLine(p(x1, y1), p(x2, y2), br, sw, gfx::IconStroke());
    }
    void rect(float l, float t, float r, float b, float rad) const {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(ox + l * k, oy + t * k, ox + r * k, oy + b * k), rad * k, rad * k);
        rt->DrawRoundedRectangle(rr, br, sw, gfx::IconStroke());
    }
    void fillRect(float l, float t, float r, float b) const {
        rt->FillRectangle(D2D1::RectF(ox + l * k, oy + t * k, ox + r * k, oy + b * k), br);
    }
    void circle(float cx, float cy, float r) const {
        rt->DrawEllipse(D2D1::Ellipse(p(cx, cy), r * k, r * k), br, sw, gfx::IconStroke());
    }
    void poly(std::initializer_list<D2D1_POINT_2F> pts, bool closed) const {
        ComPtr<ID2D1PathGeometry> g;
        if (FAILED(gfx::D2D()->CreatePathGeometry(&g))) return;
        ComPtr<ID2D1GeometrySink> s;
        if (FAILED(g->Open(&s))) return;
        auto it = pts.begin();
        s->BeginFigure(p(it->x, it->y), D2D1_FIGURE_BEGIN_HOLLOW);
        for (++it; it != pts.end(); ++it) s->AddLine(p(it->x, it->y));
        s->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        s->Close();
        rt->DrawGeometry(g.Get(), br, sw, gfx::IconStroke());
    }
    // Solid shape: filled interior plus a thin outline so the tip/corners stay crisp at every DPI.
    void fillPoly(std::initializer_list<D2D1_POINT_2F> pts) const {
        ComPtr<ID2D1PathGeometry> g;
        if (FAILED(gfx::D2D()->CreatePathGeometry(&g))) return;
        ComPtr<ID2D1GeometrySink> s;
        if (FAILED(g->Open(&s))) return;
        auto it = pts.begin();
        s->BeginFigure(p(it->x, it->y), D2D1_FIGURE_BEGIN_FILLED);
        for (++it; it != pts.end(); ++it) s->AddLine(p(it->x, it->y));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        s->Close();
        rt->FillGeometry(g.Get(), br);
        rt->DrawGeometry(g.Get(), br, sw * 0.5f, gfx::IconStroke());
    }
    void arc(float x1, float y1, float x2, float y2, float r, D2D1_SWEEP_DIRECTION dir) const {
        ComPtr<ID2D1PathGeometry> g;
        if (FAILED(gfx::D2D()->CreatePathGeometry(&g))) return;
        ComPtr<ID2D1GeometrySink> s;
        if (FAILED(g->Open(&s))) return;
        s->BeginFigure(p(x1, y1), D2D1_FIGURE_BEGIN_HOLLOW);
        s->AddArc(D2D1::ArcSegment(p(x2, y2), D2D1::SizeF(r * k, r * k), 0.0f, dir, D2D1_ARC_SIZE_SMALL));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
        s->Close();
        rt->DrawGeometry(g.Get(), br, sw, gfx::IconStroke());
    }
};

inline D2D1_POINT_2F V(float x, float y) { return D2D1::Point2F(x, y); }

} // namespace

void DrawIcon(ID2D1RenderTarget* rt, Icon icon, const D2D1_RECT_F& box, ID2D1Brush* brush, float strokeWidth) {
    float size = (box.right - box.left) < (box.bottom - box.top) ? (box.right - box.left) : (box.bottom - box.top);
    Pen d{ rt, brush, box.left + ((box.right - box.left) - size) * 0.5f, box.top + ((box.bottom - box.top) - size) * 0.5f,
           size / 24.0f, strokeWidth * 1.25f };  // callers' 1.6 @100% -> 2 px, the logo's bold stroke
    constexpr auto CW = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    constexpr auto CCW = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;

    switch (icon) {
    case Icon::Camera:
        d.rect(2.5f, 7.0f, 21.5f, 20.0f, 3.0f);
        d.poly({ V(8.0f, 7.0f), V(9.6f, 4.2f), V(14.4f, 4.2f), V(16.0f, 7.0f) }, false);
        d.circle(12.0f, 13.4f, 3.8f);
        break;
    case Icon::Video:
        d.rect(2.5f, 6.0f, 16.0f, 18.0f, 2.8f);
        d.poly({ V(16.0f, 10.5f), V(21.5f, 7.2f), V(21.5f, 16.8f), V(16.0f, 13.5f) }, false);
        break;
    case Icon::Pin:
        d.poly({ V(14.2f, 3.0f), V(21.0f, 9.8f), V(18.4f, 11.0f), V(15.0f, 14.4f), V(15.4f, 18.0f),
                 V(6.0f, 8.6f), V(9.6f, 9.0f), V(13.0f, 5.6f) }, true);
        d.line(10.6f, 13.4f, 3.5f, 20.5f);
        break;
    case Icon::Eyedropper:
        d.poly({ V(4.0f, 20.0f), V(4.6f, 17.2f), V(13.0f, 8.8f), V(15.2f, 11.0f), V(6.8f, 19.4f) }, true);
        d.line(11.2f, 7.0f, 17.0f, 12.8f);
        d.circle(17.6f, 6.4f, 3.2f);
        break;
    case Icon::Keyboard:
        d.rect(2.5f, 5.5f, 21.5f, 18.5f, 2.5f);
        for (float x : { 6.0f, 9.5f, 13.0f, 16.5f }) {
            d.fillRect(x, 8.8f, x + 1.6f, 10.4f);
            d.fillRect(x + 1.2f, 11.6f, x + 2.8f, 13.2f);
        }
        d.line(8.0f, 15.6f, 16.0f, 15.6f);
        break;
    case Icon::Crop:
        d.poly({ V(6.5f, 2.5f), V(6.5f, 17.5f), V(21.5f, 17.5f) }, false);
        d.poly({ V(2.5f, 6.5f), V(17.5f, 6.5f), V(17.5f, 21.5f) }, false);
        break;
    case Icon::Gear: {
        d.circle(12.0f, 12.0f, 3.0f);
        d.circle(12.0f, 12.0f, 6.6f);
        for (int i = 0; i < 8; ++i) {
            float a = static_cast<float>(i) * 3.14159265f / 4.0f;
            float c = std::cos(a), s = std::sin(a);
            d.line(12.0f + c * 6.8f, 12.0f + s * 6.8f, 12.0f + c * 9.4f, 12.0f + s * 9.4f);
        }
        break;
    }
    case Icon::Mic:
        d.rect(9.0f, 2.5f, 15.0f, 14.0f, 3.0f);
        d.arc(5.5f, 11.0f, 18.5f, 11.0f, 6.5f, CCW);
        d.line(12.0f, 17.5f, 12.0f, 21.0f);
        d.line(8.5f, 21.0f, 15.5f, 21.0f);
        break;
    case Icon::Speaker:
        d.poly({ V(3.0f, 9.2f), V(7.0f, 9.2f), V(12.0f, 5.0f), V(12.0f, 19.0f), V(7.0f, 14.8f), V(3.0f, 14.8f) }, true);
        d.arc(15.5f, 9.0f, 15.5f, 15.0f, 4.2f, CW);
        d.arc(18.2f, 6.0f, 18.2f, 18.0f, 8.0f, CW);
        break;
    case Icon::Clipboard:
        d.rect(8.0f, 8.0f, 20.5f, 20.5f, 2.5f);
        d.poly({ V(16.0f, 8.0f), V(16.0f, 5.5f), V(15.0f, 3.5f), V(5.5f, 3.5f), V(3.5f, 5.5f), V(3.5f, 15.0f),
                 V(5.5f, 16.0f), V(8.0f, 16.0f) }, false);
        break;
    case Icon::Folder:
        d.poly({ V(2.5f, 6.0f), V(2.5f, 19.0f), V(21.5f, 19.0f), V(21.5f, 8.5f), V(11.6f, 8.5f), V(9.6f, 5.5f),
                 V(3.0f, 5.5f) }, true);
        break;
    case Icon::Minimize:
        d.line(6.5f, 12.0f, 17.5f, 12.0f);
        break;
    case Icon::Maximize:
        d.rect(6.5f, 6.5f, 17.5f, 17.5f, 1.2f);
        break;
    case Icon::Restore:
        d.rect(6.0f, 9.0f, 15.0f, 18.0f, 1.2f);
        d.poly({ V(9.0f, 9.0f), V(9.0f, 6.0f), V(18.0f, 6.0f), V(18.0f, 15.0f), V(15.0f, 15.0f) }, false);
        break;
    case Icon::Close:
        d.line(6.5f, 6.5f, 17.5f, 17.5f);
        d.line(17.5f, 6.5f, 6.5f, 17.5f);
        break;
    case Icon::Tray:
        d.line(12.0f, 4.0f, 12.0f, 14.0f);
        d.poly({ V(8.0f, 10.0f), V(12.0f, 14.0f), V(16.0f, 10.0f) }, false);
        d.poly({ V(4.0f, 14.5f), V(4.0f, 19.5f), V(20.0f, 19.5f), V(20.0f, 14.5f) }, false);
        break;
    case Icon::Save:
        d.poly({ V(4.0f, 4.0f), V(17.0f, 4.0f), V(20.0f, 7.0f), V(20.0f, 20.0f), V(4.0f, 20.0f) }, true);
        d.poly({ V(8.0f, 4.0f), V(8.0f, 9.0f), V(15.0f, 9.0f), V(15.0f, 4.0f) }, false);
        d.rect(7.5f, 13.0f, 16.5f, 20.0f, 1.0f);
        break;
    case Icon::Globe:
        d.circle(12.0f, 12.0f, 9.0f);
        d.line(3.0f, 12.0f, 21.0f, 12.0f);
        d.arc(12.0f, 3.0f, 12.0f, 21.0f, 13.0f, CW);
        d.arc(12.0f, 3.0f, 12.0f, 21.0f, 13.0f, CCW);
        break;
    case Icon::Info:
        d.circle(12.0f, 12.0f, 9.0f);
        d.line(12.0f, 11.0f, 12.0f, 16.5f);
        d.fillRect(11.2f, 7.2f, 12.8f, 8.8f);
        break;
    case Icon::Arrow:
        d.line(5.0f, 19.0f, 18.0f, 6.0f);
        d.poly({ V(10.0f, 6.0f), V(18.0f, 6.0f), V(18.0f, 14.0f) }, false);
        break;
    case Icon::Square:
        d.rect(4.5f, 4.5f, 19.5f, 19.5f, 2.0f);
        break;
    case Icon::Pen:
        d.poly({ V(4.0f, 20.0f), V(4.8f, 16.2f), V(15.8f, 5.2f), V(18.8f, 8.2f), V(7.8f, 19.2f) }, true);
        d.line(13.6f, 7.4f, 16.6f, 10.4f);
        break;
    case Icon::Highlighter:
        d.poly({ V(14.5f, 3.5f), V(20.5f, 9.5f), V(11.5f, 16.5f), V(7.5f, 12.5f) }, true);
        d.poly({ V(7.5f, 12.5f), V(11.5f, 16.5f), V(9.0f, 19.0f), V(5.0f, 19.0f), V(5.0f, 15.0f) }, true);
        d.line(13.0f, 20.5f, 21.0f, 20.5f);
        break;
    case Icon::Pixelate:
        d.rect(3.5f, 3.5f, 20.5f, 20.5f, 2.0f);
        d.fillRect(3.5f, 3.5f, 9.2f, 9.2f);
        d.fillRect(14.8f, 3.5f, 20.5f, 9.2f);
        d.fillRect(9.2f, 9.2f, 14.8f, 14.8f);
        d.fillRect(3.5f, 14.8f, 9.2f, 20.5f);
        d.fillRect(14.8f, 14.8f, 20.5f, 20.5f);
        break;
    case Icon::Text:
        d.line(5.0f, 5.5f, 19.0f, 5.5f);
        d.line(5.0f, 5.5f, 5.0f, 8.0f);
        d.line(19.0f, 5.5f, 19.0f, 8.0f);
        d.line(12.0f, 5.5f, 12.0f, 19.0f);
        d.line(9.5f, 19.0f, 14.5f, 19.0f);
        break;
    case Icon::Smiley:
        d.circle(12.0f, 12.0f, 9.0f);
        d.fillRect(8.4f, 8.6f, 10.2f, 10.4f);
        d.fillRect(13.8f, 8.6f, 15.6f, 10.4f);
        d.arc(8.0f, 13.8f, 16.0f, 13.8f, 4.6f, CCW);
        break;
    case Icon::Step:
        d.circle(12.0f, 12.0f, 9.0f);
        d.line(10.2f, 9.2f, 12.6f, 7.6f);
        d.line(12.6f, 7.6f, 12.6f, 16.6f);
        d.line(10.2f, 16.6f, 15.0f, 16.6f);
        break;
    case Icon::Spotlight:
        d.rect(3.0f, 4.5f, 21.0f, 19.5f, 2.0f);
        d.circle(12.0f, 12.0f, 4.2f);
        d.fillRect(4.6f, 6.1f, 6.6f, 8.1f);
        d.fillRect(17.4f, 15.9f, 19.4f, 17.9f);
        break;
    case Icon::Magnifier:
        d.circle(10.5f, 10.5f, 6.5f);
        d.line(15.3f, 15.3f, 20.0f, 20.0f);
        d.line(7.8f, 10.5f, 13.2f, 10.5f);
        d.line(10.5f, 7.8f, 10.5f, 13.2f);
        break;
    case Icon::Undo:
        d.poly({ V(8.5f, 4.5f), V(4.5f, 8.5f), V(8.5f, 12.5f) }, false);
        d.line(4.5f, 8.5f, 14.0f, 8.5f);
        d.arc(14.0f, 8.5f, 14.0f, 19.5f, 5.5f, CW);
        d.line(14.0f, 19.5f, 8.5f, 19.5f);
        break;
    case Icon::Cursor:   // classic filled mouse pointer (Select / Move tool), like SF Symbol `cursorarrow`
        // tip top-left (~22%), vertical left edge, angled right edge, notch, short thick tail
        d.fillPoly({ V(5.5f, 2.5f), V(5.5f, 19.0f), V(9.6f, 15.2f), V(12.2f, 21.2f), V(15.2f, 19.9f),
                     V(12.6f, 14.0f), V(18.2f, 14.0f) });
        break;
    case Icon::Redo:     // mirror of Undo
        d.poly({ V(15.5f, 4.5f), V(19.5f, 8.5f), V(15.5f, 12.5f) }, false);
        d.line(19.5f, 8.5f, 10.0f, 8.5f);
        d.arc(10.0f, 8.5f, 10.0f, 19.5f, 5.5f, CCW);
        d.line(10.0f, 19.5f, 15.5f, 19.5f);
        break;
    case Icon::Ocr:      // scan brackets around three text lines
    case Icon::OcrEdit:  // scan brackets around a "T" glyph
        d.poly({ V(3.0f, 8.0f), V(3.0f, 3.0f), V(8.0f, 3.0f) }, false);
        d.poly({ V(16.0f, 3.0f), V(21.0f, 3.0f), V(21.0f, 8.0f) }, false);
        d.poly({ V(21.0f, 16.0f), V(21.0f, 21.0f), V(16.0f, 21.0f) }, false);
        d.poly({ V(8.0f, 21.0f), V(3.0f, 21.0f), V(3.0f, 16.0f) }, false);
        if (icon == Icon::Ocr) {
            d.line(7.5f, 8.5f, 16.5f, 8.5f);
            d.line(7.5f, 12.0f, 16.5f, 12.0f);
            d.line(7.5f, 15.5f, 13.0f, 15.5f);
        } else {
            d.line(8.0f, 8.0f, 16.0f, 8.0f);
            d.line(12.0f, 8.0f, 12.0f, 16.5f);
            d.line(10.0f, 16.5f, 14.0f, 16.5f);
        }
        break;
    }
}
