#include "gfx.h"
#include <cwchar>
#include <string>

namespace gfx {
namespace {
ComPtr<ID2D1Factory> g_d2d;
ComPtr<IDWriteFactory> g_dw;
ComPtr<ID2D1StrokeStyle> g_round;
ComPtr<ID2D1StrokeStyle> g_icon;
std::wstring g_family;

const std::wstring& Family() {
    if (!g_family.empty()) return g_family;
    g_family = L"Segoe UI";
    ComPtr<IDWriteFontCollection> fonts;
    if (SUCCEEDED(DW()->GetSystemFontCollection(&fonts, FALSE))) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(L"Segoe UI Variable Text", &index, &exists)) && exists)
            g_family = L"Segoe UI Variable Text";
    }
    return g_family;
}
} // namespace

ID2D1Factory* D2D() {
    if (!g_d2d) {
        D2D1_FACTORY_OPTIONS opts{};
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                          reinterpret_cast<void**>(g_d2d.GetAddressOf()));
    }
    return g_d2d.Get();
}

IDWriteFactory* DW() {
    if (!g_dw) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(g_dw.GetAddressOf()));
    }
    return g_dw.Get();
}

ID2D1StrokeStyle* RoundStroke() {
    if (!g_round && D2D()) {
        D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        D2D()->CreateStrokeStyle(p, nullptr, 0, &g_round);
    }
    return g_round.Get();
}

ID2D1StrokeStyle* IconStroke() {
    if (!g_icon && D2D()) {
        D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_BEVEL);
        D2D()->CreateStrokeStyle(p, nullptr, 0, &g_icon);
    }
    return g_icon.Get();
}

bool Alive() { return g_d2d || g_dw; }

void Shutdown() {
    g_icon.Reset();
    g_round.Reset();
    g_dw.Reset();
    g_d2d.Reset();
    g_family.clear();
}

ComPtr<IDWriteTextFormat> Font(float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align, bool ellipsis) {
    ComPtr<IDWriteTextFormat> fmt;
    if (!DW()) return fmt;
    if (FAILED(DW()->CreateTextFormat(Family().c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, size, L"", &fmt)))
        return fmt;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (ellipsis) {
        ComPtr<IDWriteInlineObject> sign;
        if (SUCCEEDED(DW()->CreateEllipsisTrimmingSign(fmt.Get(), &sign))) {
            DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            fmt->SetTrimming(&trim, sign.Get());
        }
    }
    return fmt;
}

float TextWidth(IDWriteTextFormat* fmt, std::wstring_view text) {
    if (!fmt || text.empty()) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(DW()->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, 10000.0f, 1000.0f, &layout)))
        return 0.0f;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

namespace {
int* g_auditCount = nullptr;
std::wstring* g_auditLog = nullptr;
}

void SetTextAudit(int* overflowCount, std::wstring* log) {
    g_auditCount = overflowCount;
    g_auditLog = log;
}

void Text(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, std::wstring_view text, const D2D1_RECT_F& r, ID2D1Brush* brush) {
    if (!fmt || text.empty()) return;
    if (g_auditCount && fmt->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP) {
        DWRITE_TRIMMING trim{};
        ComPtr<IDWriteInlineObject> sign;
        fmt->GetTrimming(&trim, &sign);
        const float need = TextWidth(fmt, text), have = r.right - r.left;
        if (trim.granularity == DWRITE_TRIMMING_GRANULARITY_NONE && need > have + 0.5f) {
            ++*g_auditCount;
            if (g_auditLog) {
                wchar_t buf[64];
                swprintf_s(buf, L" (%.1f > %.1f)\n", need, have);
                *g_auditLog += L"      overflow: \"" + std::wstring(text) + L"\"" + buf;
            }
        }
    }
    rt->DrawText(text.data(), static_cast<UINT32>(text.size()), fmt, r, brush,
                 D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

void FillRound(ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, ID2D1Brush* brush) {
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush);
}

void StrokeRound(ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, ID2D1Brush* brush, float width) {
    rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush, width);
}

} // namespace gfx
