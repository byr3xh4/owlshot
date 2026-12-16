#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <string_view>

using Microsoft::WRL::ComPtr;

namespace gfx {

// Every Owlshot render target uses the CPU rasterizer: once a GPU (D3D) render target has existed, the
// display driver keeps ~80-120 MB committed for the rest of the process, which breaks the idle-RAM budget.
// Our UIs are small or redrawn rarely, and even the full virtual-screen overlay paints in ~4-5 ms.
inline constexpr D2D1_RENDER_TARGET_TYPE kTargetType = D2D1_RENDER_TARGET_TYPE_SOFTWARE;

ID2D1Factory* D2D();
IDWriteFactory* DW();
ID2D1StrokeStyle* RoundStroke();
ID2D1StrokeStyle* IconStroke();  // round caps + bevelled (chamfered) joins: the logo's angular line language
bool Alive();     // the D2D or DWrite factory currently exists
void Shutdown();  // releases the D2D / DWrite factories (recreated lazily); only when no D2D UI is alive

inline D2D1_COLOR_F C(uint32_t rgb, float a = 1.0f) { return D2D1::ColorF(rgb, a); }
inline D2D1_RECT_F R(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
inline D2D1_POINT_2F P(float x, float y) { return D2D1::Point2F(x, y); }
inline bool Contains(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}
inline D2D1_RECT_F Inflate(const D2D1_RECT_F& r, float d) { return R(r.left - d, r.top - d, r.right + d, r.bottom + d); }

ComPtr<IDWriteTextFormat> Font(float size,
                               DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                               bool ellipsis = false);

float TextWidth(IDWriteTextFormat* fmt, std::wstring_view text);
void Text(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, std::wstring_view text, const D2D1_RECT_F& r, ID2D1Brush* brush);

// --selftest: while a counter is set, every gfx::Text whose single-line text is wider than its rect (and has no
// ellipsis trimming) increments it and appends "text (need/have)" to the log. Null disables the audit.
void SetTextAudit(int* overflowCount, std::wstring* log);

void FillRound(ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, ID2D1Brush* brush);
void StrokeRound(ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, ID2D1Brush* brush, float width = 1.0f);

} // namespace gfx
