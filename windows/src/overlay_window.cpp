#include "overlay_window.h"
#include "annotations.h"
#include "app.h"
#include "config.h"
#include "gfx.h"
#include "icons.h"
#include "image_utils.h"
#include "localization.h"
#include "ocr_engine.h"
#include "pin_window.h"
#include "theme.h"
#include "toast_window.h"

#include <windowsx.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.Overlay";
constexpr int kLoupeCells = 31;  // odd so one cell sits exactly under the cursor
constexpr int kLoupeZoom = 4;
constexpr UINT_PTR kTimerCaret = 1;
constexpr uint32_t kDockBg = 0x18191C;
constexpr uint32_t kDockBorder = 0x2A2C32;
constexpr uint32_t kDockHot = 0x26282E;
constexpr int kWidths[4] = { 2, 4, 8, 14 };
constexpr int kMinLevel = 1, kMaxLevel = 24;

enum HandleBits : int { HL = 1, HT = 2, HR = 4, HB = 8 };
enum class Drag { None, Create, Move, Resize, Draw };
enum DockBtn : int {
    DNone = 0,
    DArrow, DRect, DPen, DHighlighter, DPixelate, DText,  // == Tool values
    DColor, DUndo, DOcr, DPin, DSave, DCopy,
    DCancel, DRecord,  // Video mode dock
    DSwatch0 = 100,
    DWidth0 = 200,
};
static_assert(DArrow == static_cast<int>(Tool::Arrow) && DText == static_cast<int>(Tool::Text));

struct State {
    HWND hwnd = nullptr;
    OverlayMode mode = OverlayMode::Capture;
    int vx = 0, vy = 0, vw = 0, vh = 0;

    HBITMAP dib = nullptr;
    uint32_t* bits = nullptr;

    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1Bitmap> shot;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> fPill, fHex, fDock, fHint;
    float fontScale = 0.0f;

    bool hasSel = false;
    RECT sel{};
    Drag drag = Drag::None;
    int handleMask = 0;
    POINT anchor{};
    POINT moveOff{};
    bool moved = false;

    POINT mouse{};
    std::vector<std::pair<D2D1_RECT_F, int>> dock;
    D2D1_RECT_F dockRect{}, popRect{};
    int dockHover = DNone;

    // Annotation state. Color and width survive between captures; everything else resets.
    Tool tool = Tool::None;
    uint32_t color = kPalette[0];
    int level = 4;
    int wheelAcc = 0;
    bool popover = false;
    std::vector<Annot> annots;
    Annot cur;
    bool editing = false;
    Annot edit;
    bool caretOn = true;
};

State g;

// ---------------------------------------------------------------- helpers

ID2D1SolidColorBrush* B(uint32_t rgb, float a = 1.0f) {
    g.brush->SetColor(gfx::C(rgb, a));
    return g.brush.Get();
}

int SelW() { return g.sel.right - g.sel.left; }
int SelH() { return g.sel.bottom - g.sel.top; }
bool SelUsable() { return g.hasSel && SelW() >= 1 && SelH() >= 1; }
bool Annotating() { return (g.mode == OverlayMode::Capture || g.mode == OverlayMode::Pin) && SelUsable(); }
bool VideoSel() { return g.mode == OverlayMode::Video && SelUsable(); }
bool OcrMode() { return g.mode == OverlayMode::OcrQuick || g.mode == OverlayMode::OcrEditor; }
PixelSrc Src() { return PixelSrc{ g.bits, g.vw, g.vh }; }

POINT ToScreen(POINT p) { return POINT{ p.x + g.vx, p.y + g.vy }; }

HMONITOR MonitorAt(POINT client) { return MonitorFromPoint(ToScreen(client), MONITOR_DEFAULTTONEAREST); }

RECT MonitorRect(POINT client) {
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorAt(client), &mi);
    RECT r = mi.rcMonitor;
    OffsetRect(&r, -g.vx, -g.vy);
    return r;
}

float ScaleAt(POINT client) {
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(MonitorAt(client), MDT_EFFECTIVE_DPI, &dx, &dy))) return 1.0f;
    return static_cast<float>(dx) / 96.0f;
}

POINT SelCenter() { return POINT{ (g.sel.left + g.sel.right) / 2, (g.sel.top + g.sel.bottom) / 2 }; }
float SelScale() { return ScaleAt(SelCenter()); }

void EnsureFonts(float s) {
    if (g.fPill && std::fabs(g.fontScale - s) < 0.01f) return;
    g.fontScale = s;
    g.fPill = gfx::Font(13.0f * s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fHex  = gfx::Font(12.5f * s, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fDock = gfx::Font(13.5f * s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g.fHint = gfx::Font(12.5f * s, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
}

std::wstring HexAt(POINT p) {
    if (p.x < 0 || p.y < 0 || p.x >= g.vw || p.y >= g.vh || !g.bits) return L"#000000";
    const uint32_t px = g.bits[static_cast<size_t>(p.y) * g.vw + p.x];
    wchar_t buf[16];
    swprintf_s(buf, L"#%02X%02X%02X", (px >> 16) & 0xFF, (px >> 8) & 0xFF, px & 0xFF);
    return buf;
}

uint32_t RgbAt(POINT p) {
    if (p.x < 0 || p.y < 0 || p.x >= g.vw || p.y >= g.vh || !g.bits) return 0;
    return g.bits[static_cast<size_t>(p.y) * g.vw + p.x] & 0x00FFFFFFu;
}

int HandleAt(POINT p) {
    if (!SelUsable() || g.tool != Tool::None) return 0;
    const int t = static_cast<int>(6.0f * SelScale() + 0.5f);
    const RECT& s = g.sel;
    const bool inY = p.y >= s.top - t && p.y <= s.bottom + t;
    const bool inX = p.x >= s.left - t && p.x <= s.right + t;
    int m = 0;
    if (inY && std::abs(p.x - s.left) <= t) m |= HL;
    else if (inY && std::abs(p.x - s.right) <= t) m |= HR;
    if (inX && std::abs(p.y - s.top) <= t) m |= HT;
    else if (inX && std::abs(p.y - s.bottom) <= t) m |= HB;
    return m;
}

bool InsideSel(POINT p) { return SelUsable() && PtInRect(&g.sel, p); }

int DockAt(POINT p) {
    for (auto& d : g.dock)
        if (gfx::Contains(d.first, static_cast<float>(p.x), static_cast<float>(p.y))) return d.second;
    return DNone;
}

bool InRectF(const D2D1_RECT_F& r, POINT p) {
    return r.right > r.left && gfx::Contains(r, static_cast<float>(p.x), static_cast<float>(p.y));
}
bool InDockUi(POINT p) { return InRectF(g.dockRect, p) || (g.popover && InRectF(g.popRect, p)); }

void Invalidate() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

D2D1_POINT_2F PF(POINT p) { return gfx::P(static_cast<float>(p.x), static_cast<float>(p.y)); }

// ---------------------------------------------------------------- capture & device

bool GrabScreens() {
    g.vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    g.vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    g.vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    g.vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (g.vw <= 0 || g.vh <= 0) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g.vw;
    bi.bmiHeader.biHeight = -g.vh;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    void* bits = nullptr;
    g.dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (g.dib && bits) {
        HDC mem = CreateCompatibleDC(screen);
        if (mem) {
            HGDIOBJ old = SelectObject(mem, g.dib);
            ok = BitBlt(mem, 0, 0, g.vw, g.vh, screen, g.vx, g.vy, SRCCOPY | CAPTUREBLT) != FALSE;
            SelectObject(mem, old);
            DeleteDC(mem);
        }
        GdiFlush();
        g.bits = static_cast<uint32_t*>(bits);
    }
    ReleaseDC(nullptr, screen);
    if (!ok) {
        if (g.dib) DeleteObject(g.dib);
        g.dib = nullptr;
        g.bits = nullptr;
    }
    return ok;
}

bool CreateTarget(D2D1_RENDER_TARGET_TYPE type) {
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        type, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(
        g.hwnd, D2D1::SizeU(static_cast<UINT32>(g.vw), static_cast<UINT32>(g.vh)), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
    g.rt.Reset();
    return SUCCEEDED(gfx::D2D()->CreateHwndRenderTarget(props, hp, &g.rt));
}

bool CreateDevice() {
    if (g.rt) return true;
    // 1 DIP == 1 physical pixel: the frozen image is drawn 1:1 on every monitor, whatever its scaling.
    // Software rasterizer (gfx::kTargetType): no GPU driver heaps stay committed after the overlay closes.
    if (!CreateTarget(gfx::kTargetType)) return false;
    g.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(g.rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(g.vw), static_cast<UINT32>(g.vh)), g.bits,
                                  static_cast<UINT32>(g.vw) * 4, bp, &g.shot)) ||
        FAILED(g.rt->CreateSolidColorBrush(gfx::C(theme::Accent), &g.brush))) {
        g.shot.Reset();
        g.brush.Reset();
        g.rt.Reset();
        return false;
    }
    return true;
}

void DiscardDevice() {
    g.shot.Reset();
    g.brush.Reset();
    g.rt.Reset();
}

// ---------------------------------------------------------------- annotation editing

float StrokePx() { return static_cast<float>(g.level) * SelScale(); }

void SetLevel(int level) {
    g.level = std::clamp(level, kMinLevel, kMaxLevel);
    if (g.editing) g.edit.width = StrokePx();
    Invalidate();
}

void SetColor(uint32_t c) {
    g.color = c;
    if (g.editing) g.edit.color = c;
    Invalidate();
}

void EndText(bool commit) {
    if (!g.editing) return;
    KillTimer(g.hwnd, kTimerCaret);
    g.editing = false;
    if (commit && g.edit.text.find_first_not_of(L" \t\n") != std::wstring::npos) g.annots.push_back(std::move(g.edit));
    g.edit = Annot{};
    Invalidate();
}

void BeginText(POINT p) {
    g.editing = true;
    g.edit = Annot{};
    g.edit.tool = Tool::Text;
    g.edit.color = g.color;
    g.edit.width = StrokePx();
    g.edit.pts = { PF(p) };
    g.caretOn = true;
    const UINT blink = GetCaretBlinkTime();
    if (blink != 0 && blink != INFINITE) SetTimer(g.hwnd, kTimerCaret, blink, nullptr);
    Invalidate();
}

void TypeChar(wchar_t ch) {
    std::wstring& t = g.edit.text;
    if (ch == L'\b') {
        if (!t.empty()) {
            const bool pair = t.size() >= 2 && IS_LOW_SURROGATE(t.back()) && IS_HIGH_SURROGATE(t[t.size() - 2]);
            t.resize(t.size() - (pair ? 2 : 1));
        }
    } else if (ch == L'\r') {
        if (GetKeyState(VK_SHIFT) & 0x8000) t.push_back(L'\n');
        else EndText(true);
    } else if (ch >= 32 || ch == L'\t') {
        t.push_back(ch);
    }
    g.caretOn = true;
    Invalidate();
}

void PasteText() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(g.hwnd)) return;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            for (; *p; ++p)
                if (*p == L'\n' || *p >= 32) g.edit.text.push_back(*p);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    Invalidate();
}

void Undo() {
    if (g.editing) EndText(false);
    else if (!g.annots.empty()) g.annots.pop_back();
    if (g.annots.empty()) g.annots.shrink_to_fit();
    Invalidate();
}

D2D1_POINT_2F Constrain(D2D1_POINT_2F a, D2D1_POINT_2F b, Tool t) {
    if (!(GetKeyState(VK_SHIFT) & 0x8000)) return b;
    const float dx = b.x - a.x, dy = b.y - a.y;
    if (t == Tool::Rect || t == Tool::Pixelate) {
        const float m = std::max(std::fabs(dx), std::fabs(dy));
        return gfx::P(a.x + std::copysign(m, dx), a.y + std::copysign(m, dy));
    }
    if (t == Tool::Arrow) {
        constexpr float step = 3.14159265f / 4.0f;
        const float ang = std::round(std::atan2(dy, dx) / step) * step;
        const float len = std::sqrt(dx * dx + dy * dy);
        return gfx::P(a.x + std::cos(ang) * len, a.y + std::sin(ang) * len);
    }
    return b;
}

void StartStroke(POINT p) {
    g.cur = Annot{};
    g.cur.tool = g.tool;
    g.cur.color = g.color;
    g.cur.width = StrokePx();
    if (g.tool == Tool::Pen || g.tool == Tool::Highlighter) g.cur.pts = { PF(p) };
    else g.cur.pts = { PF(p), PF(p) };
    g.drag = Drag::Draw;
}

void ExtendStroke(POINT p) {
    Annot& a = g.cur;
    const D2D1_POINT_2F f = PF(p);
    if (a.tool == Tool::Pen || a.tool == Tool::Highlighter) {
        const D2D1_POINT_2F& last = a.pts.back();
        const float dx = f.x - last.x, dy = f.y - last.y;
        if (dx * dx + dy * dy >= 2.25f) a.pts.push_back(f);
    } else if (a.pts.size() >= 2) {
        a.pts[1] = Constrain(a.pts[0], f, a.tool);
    }
}

void FinishStroke() {
    Annot& a = g.cur;
    bool keep = false;
    if (a.tool == Tool::Pen || a.tool == Tool::Highlighter) {
        keep = !a.pts.empty();
    } else if (a.pts.size() >= 2) {
        const float dx = std::fabs(a.pts[1].x - a.pts[0].x), dy = std::fabs(a.pts[1].y - a.pts[0].y);
        keep = a.tool == Tool::Arrow ? (dx * dx + dy * dy >= 16.0f) : (dx >= 3.0f && dy >= 3.0f);
    }
    if (keep) {
        a.pts.shrink_to_fit();
        g.annots.push_back(std::move(a));
    }
    g.cur = Annot{};
}

// ---------------------------------------------------------------- drawing

void DrawTint() {
    ID2D1SolidColorBrush* tint = B(theme::Tint, theme::TintAlpha);
    const float W = static_cast<float>(g.vw), H = static_cast<float>(g.vh);
    if (!SelUsable()) {
        g.rt->FillRectangle(gfx::R(0, 0, W, H), tint);
        return;
    }
    const float l = static_cast<float>(g.sel.left), t = static_cast<float>(g.sel.top);
    const float r = static_cast<float>(g.sel.right), b = static_cast<float>(g.sel.bottom);
    g.rt->FillRectangle(gfx::R(0, 0, W, t), tint);
    g.rt->FillRectangle(gfx::R(0, b, W, H), tint);
    g.rt->FillRectangle(gfx::R(0, t, l, b), tint);
    g.rt->FillRectangle(gfx::R(r, t, W, b), tint);
}

void DrawAnnotations() {
    if (g.annots.empty() && g.drag != Drag::Draw && !g.editing) return;
    const PixelSrc src = Src();
    g.rt->PushAxisAlignedClip(gfx::R(static_cast<float>(g.sel.left), static_cast<float>(g.sel.top),
                                     static_cast<float>(g.sel.right), static_cast<float>(g.sel.bottom)),
                              D2D1_ANTIALIAS_MODE_ALIASED);
    Annot_DrawAll(g.rt.Get(), g.annots, src);
    if (g.drag == Drag::Draw) Annot_Draw(g.rt.Get(), g.cur, src, false);
    if (g.editing) Annot_Draw(g.rt.Get(), g.edit, src, g.caretOn);
    g.rt->PopAxisAlignedClip();
}

void DrawSelection(float s) {
    const float sw = 1.5f * s;
    const float l = static_cast<float>(g.sel.left), t = static_cast<float>(g.sel.top);
    const float r = static_cast<float>(g.sel.right), b = static_cast<float>(g.sel.bottom);
    g.rt->DrawRectangle(gfx::R(l - sw * 0.5f, t - sw * 0.5f, r + sw * 0.5f, b + sw * 0.5f), B(theme::Accent), sw);

    if (g.tool == Tool::None) {  // handles only while the selection itself is editable
        const float hs = 4.0f * s;
        const float mx = (l + r) * 0.5f, my = (t + b) * 0.5f;
        const D2D1_POINT_2F pts[8] = { { l, t }, { mx, t }, { r, t }, { r, my }, { r, b }, { mx, b }, { l, b }, { l, my } };
        const bool tiny = (r - l) < hs * 8.0f || (b - t) < hs * 8.0f;
        for (int i = 0; i < 8; ++i) {
            if (tiny && (i % 2 == 1)) continue;  // only corners on tiny selections
            g.rt->FillRectangle(gfx::R(pts[i].x - hs, pts[i].y - hs, pts[i].x + hs, pts[i].y + hs), B(theme::Accent));
        }
    }

    // Dimension pill: "1280 × 720 px"
    std::wstring text = std::to_wstring(SelW()) + L" × " + std::to_wstring(SelH()) + L" px";
    const float pw = gfx::TextWidth(g.fPill.Get(), text) + 26.0f * s;
    const float ph = 30.0f * s;
    RECT mon = MonitorRect(POINT{ g.sel.left, g.sel.top });
    float px = l + 16.0f * s;
    float py = t - ph - 10.0f * s;
    if (py < static_cast<float>(mon.top) + 4.0f * s) {
        px = l + 10.0f * s;
        py = t + 10.0f * s;
    }
    if (px + pw > static_cast<float>(mon.right) - 4.0f * s) px = static_cast<float>(mon.right) - 4.0f * s - pw;
    D2D1_RECT_F pr = gfx::R(px, py, px + pw, py + ph);
    gfx::FillRound(g.rt.Get(), pr, 6.0f * s, B(theme::Surface, 0.94f));
    gfx::StrokeRound(g.rt.Get(), pr, 6.0f * s, B(theme::Border), 1.0f);
    gfx::Text(g.rt.Get(), g.fPill.Get(), text, pr, B(theme::Text));
}

std::wstring TipFor(int id) {
    switch (id) {
    case DArrow:       return T(S::ToolArrow);
    case DRect:        return T(S::ToolRect);
    case DPen:         return T(S::ToolPen);
    case DHighlighter: return T(S::ToolHighlighter);
    case DPixelate:    return T(S::ToolPixelate);
    case DText:        return T(S::ToolText);
    case DColor:       return T(S::ToolColor);
    case DUndo:        return std::wstring(T(S::ToolUndo)) + L"  Ctrl+Z";
    case DOcr:         return T(S::OcrTip);
    case DPin:         return std::wstring(T(S::PinToScreen)) + L"  Ctrl+P";
    case DSave:        return std::wstring(T(S::OvSave)) + L"  Ctrl+S";
    default:           return {};
    }
}

void DrawPopover(float s, const D2D1_RECT_F& anchor, const D2D1_RECT_F& dock, float ml, float mr, float mt, float mb) {
    const float pp = 10.0f * s, sw = 22.0f * s, sg = 8.0f * s, wb = 28.0f * s, sep = 15.0f * s, ph = 44.0f * s;
    const float pw = pp + 6.0f * sw + 5.0f * sg + sep + 4.0f * wb + pp;
    const float px = std::clamp((anchor.left + anchor.right) * 0.5f - pw * 0.5f, ml, std::max(ml, mr - pw));
    float py = dock.bottom + 8.0f * s;
    if (py + ph > mb) py = dock.top - 8.0f * s - ph;
    py = std::max(py, mt);
    const D2D1_RECT_F pr = gfx::R(px, py, px + pw, py + ph);
    g.popRect = pr;
    gfx::FillRound(g.rt.Get(), pr, 10.0f * s, B(kDockBg));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(pr, -0.5f), 9.5f * s, B(kDockBorder), 1.0f);

    const float cy = py + ph * 0.5f;
    float cx = px + pp;
    for (int i = 0; i < 6; ++i) {
        const int id = DSwatch0 + i;
        const D2D1_RECT_F r = gfx::R(cx, cy - sw * 0.5f, cx + sw, cy + sw * 0.5f);
        g.dock.emplace_back(r, id);
        const D2D1_POINT_2F c = gfx::P(cx + sw * 0.5f, cy);
        const float rad = sw * 0.5f - (g.dockHover == id ? 1.0f : 2.0f) * s;
        g.rt->FillEllipse(D2D1::Ellipse(c, rad, rad), B(kPalette[i]));
        if (g.color == kPalette[i]) g.rt->DrawEllipse(D2D1::Ellipse(c, rad + 3.0f * s, rad + 3.0f * s), B(theme::Text), 1.5f * s);
        cx += sw + (i < 5 ? sg : 0.0f);
    }
    const float lx = cx + sep * 0.5f;
    g.rt->DrawLine(gfx::P(lx, py + 10.0f * s), gfx::P(lx, py + ph - 10.0f * s), B(kDockBorder), 1.0f);
    cx += sep;
    for (int i = 0; i < 4; ++i) {
        const int id = DWidth0 + i;
        const D2D1_RECT_F r = gfx::R(cx, cy - wb * 0.5f, cx + wb, cy + wb * 0.5f);
        g.dock.emplace_back(r, id);
        const bool selected = g.level == kWidths[i];
        const bool hot = g.dockHover == id;
        if (selected) gfx::FillRound(g.rt.Get(), r, 7.0f * s, B(theme::Accent, 0.16f));
        else if (hot) gfx::FillRound(g.rt.Get(), r, 7.0f * s, B(kDockHot));
        const float rad = std::clamp(static_cast<float>(kWidths[i]) * s * 0.6f, 1.5f * s, 9.0f * s);
        g.rt->FillEllipse(D2D1::Ellipse(gfx::P(cx + wb * 0.5f, cy), rad, rad),
                          B(selected ? theme::Accent : (hot ? theme::Text : theme::TextDim)));
        cx += wb;
    }
}

void DrawDock(float s) {
    g.dock.clear();
    g.dockRect = D2D1_RECT_F{};
    g.popRect = D2D1_RECT_F{};
    if (!SelUsable() || g.drag == Drag::Create || g.drag == Drag::Move || g.drag == Drag::Resize) return;

    const float pad = 6.0f * s, btn = 36.0f * s, gap = 4.0f * s, sep = 13.0f * s, h = 48.0f * s;
    const std::wstring copyText = T(S::OvCopy);
    const float copyW = gfx::TextWidth(g.fDock.Get(), copyText) + 52.0f * s;
    const float w = pad + btn * 7.0f + sep + btn * 4.0f + gap + copyW + pad;

    RECT mon = MonitorRect(SelCenter());
    const float ml = static_cast<float>(mon.left) + 8.0f * s, mr = static_cast<float>(mon.right) - 8.0f * s;
    const float mt = static_cast<float>(mon.top) + 8.0f * s, mb = static_cast<float>(mon.bottom) - 8.0f * s;
    float x = (static_cast<float>(g.sel.left + g.sel.right) - w) * 0.5f;
    x = std::clamp(x, ml, std::max(ml, mr - w));
    float y = static_cast<float>(g.sel.bottom) + 12.0f * s;            // 12px below the selection…
    if (y + h > mb) y = static_cast<float>(g.sel.bottom) - 12.0f * s - h;  // …or inside it near the screen edge
    y = std::max(y, mt);

    const D2D1_RECT_F dock = gfx::R(x, y, x + w, y + h);
    g.dockRect = dock;
    gfx::FillRound(g.rt.Get(), dock, 12.0f * s, B(kDockBg));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(dock, -0.5f), 11.5f * s, B(kDockBorder), 1.0f);

    float cx = x + pad;
    const float by = y + (h - btn) * 0.5f;
    auto slot = [&](int id) {
        const D2D1_RECT_F r = gfx::R(cx, by, cx + btn, by + btn);
        g.dock.emplace_back(r, id);
        cx += btn;
        return r;
    };
    auto background = [&](const D2D1_RECT_F& r, bool active, bool hot) {
        if (active) gfx::FillRound(g.rt.Get(), r, 8.0f * s, B(theme::Accent, 0.16f));
        else if (hot) gfx::FillRound(g.rt.Get(), r, 8.0f * s, B(kDockHot));
    };
    auto icon = [&](const D2D1_RECT_F& r, Icon ic, uint32_t col) {
        const float is = 10.5f * s;
        const float mx = (r.left + r.right) * 0.5f, my = (r.top + r.bottom) * 0.5f;
        DrawIcon(g.rt.Get(), ic, gfx::R(mx - is, my - is, mx + is, my + is), B(col), 1.6f * s);
    };
    auto separator = [&]() {
        const float lx = cx + sep * 0.5f;
        g.rt->DrawLine(gfx::P(lx, y + 12.0f * s), gfx::P(lx, y + h - 12.0f * s), B(kDockBorder), 1.0f);
        cx += sep;
    };

    static constexpr Icon kToolIcons[6] = { Icon::Arrow, Icon::Square, Icon::Pen, Icon::Highlighter, Icon::Pixelate, Icon::Text };
    for (int i = 0; i < 6; ++i) {
        const int id = DArrow + i;
        const bool active = static_cast<int>(g.tool) == id;
        const bool hot = g.dockHover == id;
        const D2D1_RECT_F r = slot(id);
        background(r, active, hot);
        icon(r, kToolIcons[i], active ? theme::Accent : (hot ? theme::AccentHi : theme::IconFg));
    }

    const D2D1_RECT_F colorBtn = slot(DColor);
    background(colorBtn, g.popover, g.dockHover == DColor);
    {
        const D2D1_POINT_2F c = gfx::P((colorBtn.left + colorBtn.right) * 0.5f, (colorBtn.top + colorBtn.bottom) * 0.5f);
        const float rad = 7.5f * s;
        g.rt->FillEllipse(D2D1::Ellipse(c, rad, rad), B(g.color));
        g.rt->DrawEllipse(D2D1::Ellipse(c, rad + 2.5f * s, rad + 2.5f * s), B(0xFFFFFF, 0.22f), 1.0f);
    }
    separator();

    const bool canUndo = !g.annots.empty() || g.editing;
    {
        const D2D1_RECT_F r = slot(DUndo);
        const bool hot = g.dockHover == DUndo && canUndo;
        background(r, false, hot);
        icon(r, Icon::Undo, canUndo ? (hot ? theme::AccentHi : theme::IconFg) : theme::TextMuted);
    }
    for (auto [id, ic] : { std::pair{ DOcr, Icon::Ocr }, std::pair{ DPin, Icon::Pin }, std::pair{ DSave, Icon::Save } }) {
        const D2D1_RECT_F r = slot(id);
        const bool hot = g.dockHover == id;
        background(r, false, hot);
        icon(r, ic, hot ? theme::AccentHi : theme::IconFg);
    }
    cx += gap;

    const D2D1_RECT_F cr = gfx::R(cx, by, cx + copyW, by + btn);
    const bool copyHot = g.dockHover == DCopy;
    gfx::FillRound(g.rt.Get(), cr, 8.0f * s, B(theme::Mint, copyHot ? 0.88f : 1.0f));
    const float is = 10.0f * s;
    const float iy = (cr.top + cr.bottom) * 0.5f;
    DrawIcon(g.rt.Get(), Icon::Clipboard, gfx::R(cr.left + 14.0f * s, iy - is, cr.left + 14.0f * s + is * 2.0f, iy + is),
             B(0x0B1F17), 1.7f * s);
    gfx::Text(g.rt.Get(), g.fDock.Get(), copyText, gfx::R(cr.left + 40.0f * s, cr.top, cr.right, cr.bottom), B(0x0B1F17));
    g.dock.emplace_back(cr, DCopy);

    if (g.popover) {
        DrawPopover(s, colorBtn, dock, ml, mr, mt, mb);
        return;
    }

    // Tooltip for the hovered icon button.
    const std::wstring tip = TipFor(g.dockHover);
    if (tip.empty()) return;
    for (auto& d : g.dock) {
        if (d.second != g.dockHover) continue;
        const float tw = gfx::TextWidth(g.fHint.Get(), tip) + 20.0f * s, th = 28.0f * s;
        const float tx = std::clamp((d.first.left + d.first.right) * 0.5f - tw * 0.5f, ml, std::max(ml, mr - tw));
        float ty = dock.top - 8.0f * s - th;
        if (ty < mt) ty = dock.bottom + 8.0f * s;
        const D2D1_RECT_F tr = gfx::R(tx, ty, tx + tw, ty + th);
        gfx::FillRound(g.rt.Get(), tr, 6.0f * s, B(kDockBg, 0.97f));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(tr, -0.5f), 5.5f * s, B(kDockBorder), 1.0f);
        gfx::Text(g.rt.Get(), g.fHint.Get(), tip, tr, B(theme::Text));
        break;
    }
}

// Video mode: [ × ] | [ ● Record ]
void DrawVideoDock(float s) {
    g.dock.clear();
    g.dockRect = D2D1_RECT_F{};
    g.popRect = D2D1_RECT_F{};
    if (g.drag == Drag::Create || g.drag == Drag::Move || g.drag == Drag::Resize) return;

    const float pad = 6.0f * s, btn = 36.0f * s, sep = 13.0f * s, h = 48.0f * s;
    const std::wstring recText = T(S::OvRecord);
    const float recW = gfx::TextWidth(g.fDock.Get(), recText) + 48.0f * s;
    const float w = pad + btn + sep + recW + pad;

    RECT mon = MonitorRect(SelCenter());
    const float ml = static_cast<float>(mon.left) + 8.0f * s, mr = static_cast<float>(mon.right) - 8.0f * s;
    const float mt = static_cast<float>(mon.top) + 8.0f * s, mb = static_cast<float>(mon.bottom) - 8.0f * s;
    float x = std::clamp((static_cast<float>(g.sel.left + g.sel.right) - w) * 0.5f, ml, std::max(ml, mr - w));
    float y = static_cast<float>(g.sel.bottom) + 12.0f * s;
    if (y + h > mb) y = static_cast<float>(g.sel.bottom) - 12.0f * s - h;
    y = std::max(y, mt);

    const D2D1_RECT_F dock = gfx::R(x, y, x + w, y + h);
    g.dockRect = dock;
    gfx::FillRound(g.rt.Get(), dock, 12.0f * s, B(kDockBg));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(dock, -0.5f), 11.5f * s, B(kDockBorder), 1.0f);

    const float by = y + (h - btn) * 0.5f;
    float cx = x + pad;
    const D2D1_RECT_F cancel = gfx::R(cx, by, cx + btn, by + btn);
    const bool cancelHot = g.dockHover == DCancel;
    if (cancelHot) gfx::FillRound(g.rt.Get(), cancel, 8.0f * s, B(kDockHot));
    const float is = 10.5f * s;
    const float mx = (cancel.left + cancel.right) * 0.5f, my = (cancel.top + cancel.bottom) * 0.5f;
    DrawIcon(g.rt.Get(), Icon::Close, gfx::R(mx - is, my - is, mx + is, my + is), B(cancelHot ? theme::Text : theme::IconDim), 1.6f * s);
    g.dock.emplace_back(cancel, DCancel);
    cx += btn;
    const float lx = cx + sep * 0.5f;
    g.rt->DrawLine(gfx::P(lx, y + 12.0f * s), gfx::P(lx, y + h - 12.0f * s), B(kDockBorder), 1.0f);
    cx += sep;

    const D2D1_RECT_F rec = gfx::R(cx, by, cx + recW, by + btn);
    const bool recHot = g.dockHover == DRecord;
    gfx::FillRound(g.rt.Get(), rec, 8.0f * s, B(theme::Accent, recHot ? 0.88f : 1.0f));
    const float dr = 5.0f * s;
    g.rt->FillEllipse(D2D1::Ellipse(gfx::P(rec.left + 18.0f * s, (rec.top + rec.bottom) * 0.5f), dr, dr), B(0xFFFFFF));
    gfx::Text(g.rt.Get(), g.fDock.Get(), recText, gfx::R(rec.left + 32.0f * s, rec.top, rec.right, rec.bottom), B(0xFFFFFF));
    g.dock.emplace_back(rec, DRecord);
}

void DrawBrushPreview() {
    if (g.tool != Tool::Arrow && g.tool != Tool::Rect && g.tool != Tool::Pen && g.tool != Tool::Highlighter) return;
    if (!InsideSel(g.mouse)) return;
    const float w = StrokePx() * (g.tool == Tool::Highlighter ? 3.0f : 1.0f);
    const float rad = std::max(1.5f, w * 0.5f);
    const D2D1_ELLIPSE e = D2D1::Ellipse(PF(g.mouse), rad, rad);
    g.rt->DrawEllipse(D2D1::Ellipse(e.point, rad + 1.0f, rad + 1.0f), B(0x000000, 0.45f), 1.0f);
    g.rt->DrawEllipse(e, B(g.color, 0.95f), 1.0f);
}

void DrawLoupe(float s) {
    const int cell = std::max(kLoupeZoom, static_cast<int>(std::lround(kLoupeZoom * s)));
    const float side = static_cast<float>(cell * kLoupeCells);
    const float hexH = 28.0f * s;
    const float off = 22.0f * s;
    const RECT mon = MonitorRect(g.mouse);

    float x = static_cast<float>(g.mouse.x) + off;
    float y = static_cast<float>(g.mouse.y) + off;
    if (x + side > static_cast<float>(mon.right) - 4.0f) x = static_cast<float>(g.mouse.x) - off - side;
    if (y + side + hexH > static_cast<float>(mon.bottom) - 4.0f) y = static_cast<float>(g.mouse.y) - off - side - hexH;
    x = std::floor(x);
    y = std::floor(y);

    D2D1_RECT_F frame = gfx::R(x, y, x + side, y + side + hexH);
    const float radius = 8.0f * s;
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    ComPtr<ID2D1Layer> layer;
    const bool clipped = SUCCEEDED(gfx::D2D()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(frame, radius, radius), &clip)) &&
                         SUCCEEDED(g.rt->CreateLayer(&layer));
    if (clipped) g.rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip.Get()), layer.Get());

    g.rt->FillRectangle(frame, B(0x000000));

    const int half = kLoupeCells / 2;
    int sl = g.mouse.x - half, st = g.mouse.y - half;
    int sr = sl + kLoupeCells, sb = st + kLoupeCells;
    const int cl = std::max(sl, 0), ct = std::max(st, 0), cr = std::min(sr, g.vw), cb = std::min(sb, g.vh);
    if (cr > cl && cb > ct) {
        D2D1_RECT_F dst = gfx::R(x + static_cast<float>((cl - sl) * cell), y + static_cast<float>((ct - st) * cell),
                                 x + static_cast<float>((cr - sl) * cell), y + static_cast<float>((cb - st) * cell));
        D2D1_RECT_F src = gfx::R(static_cast<float>(cl), static_cast<float>(ct), static_cast<float>(cr), static_cast<float>(cb));
        g.rt->DrawBitmap(g.shot.Get(), dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, src);
    }

    ID2D1SolidColorBrush* grid = B(0x000000, 0.22f);
    for (int i = 1; i < kLoupeCells; ++i) {
        const float o = static_cast<float>(i * cell);
        g.rt->DrawLine(gfx::P(x + o, y), gfx::P(x + o, y + side), grid, 1.0f);
        g.rt->DrawLine(gfx::P(x, y + o), gfx::P(x + side, y + o), grid, 1.0f);
    }
    const float c0 = static_cast<float>(half * cell);
    const float cc = c0 + static_cast<float>(cell) * 0.5f;
    ID2D1SolidColorBrush* hair = B(0xFFFFFF, 0.28f);
    g.rt->DrawLine(gfx::P(x + cc, y), gfx::P(x + cc, y + c0), hair, 1.0f);
    g.rt->DrawLine(gfx::P(x + cc, y + c0 + cell), gfx::P(x + cc, y + side), hair, 1.0f);
    g.rt->DrawLine(gfx::P(x, y + cc), gfx::P(x + c0, y + cc), hair, 1.0f);
    g.rt->DrawLine(gfx::P(x + c0 + cell, y + cc), gfx::P(x + side, y + cc), hair, 1.0f);
    g.rt->DrawRectangle(gfx::R(x + c0, y + c0, x + c0 + cell, y + c0 + cell), B(theme::Accent), std::max(1.5f, 1.5f * s));

    D2D1_RECT_F hexR = gfx::R(x, y + side, x + side, y + side + hexH);
    g.rt->FillRectangle(hexR, B(theme::Surface));
    g.rt->DrawLine(gfx::P(x, y + side + 0.5f), gfx::P(x + side, y + side + 0.5f), B(theme::Border), 1.0f);
    const std::wstring hex = HexAt(g.mouse);
    const float tw = gfx::TextWidth(g.fHex.Get(), hex);
    const float sw = 10.0f * s;
    const float total = sw + 8.0f * s + tw;
    const float sx = x + (side - total) * 0.5f;
    const float sy = y + side + (hexH - sw) * 0.5f;
    D2D1_RECT_F swatch = gfx::R(sx, sy, sx + sw, sy + sw);
    gfx::FillRound(g.rt.Get(), swatch, 2.0f * s, B(RgbAt(g.mouse)));
    gfx::StrokeRound(g.rt.Get(), swatch, 2.0f * s, B(0xFFFFFF, 0.35f), 1.0f);
    gfx::Text(g.rt.Get(), g.fHex.Get(), hex, gfx::R(sx + sw + 8.0f * s, hexR.top, sx + total + 2.0f, hexR.bottom), B(theme::Text));

    if (clipped) g.rt->PopLayer();
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(frame, -0.5f), radius, B(0x3A3D44), 1.0f);
}

void DrawHint(float s) {
    const wchar_t* hint = g.mode == OverlayMode::ColorPicker ? T(S::OvColorHint)
                        : g.mode == OverlayMode::Video     ? T(S::OvVideoHint)
                        : OcrMode()                        ? T(S::OcrHint)
                                                           : T(S::OvHint);
    RECT mon = MonitorRect(g.mouse);
    const float w = gfx::TextWidth(g.fHint.Get(), hint) + 32.0f * s;
    const float h = 34.0f * s;
    const float x = static_cast<float>(mon.left + mon.right) * 0.5f - w * 0.5f;
    const float y = static_cast<float>(mon.top) + 28.0f * s;
    D2D1_RECT_F r = gfx::R(x, y, x + w, y + h);
    gfx::FillRound(g.rt.Get(), r, h * 0.5f, B(theme::Surface, 0.94f));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), h * 0.5f, B(theme::Border), 1.0f);
    gfx::Text(g.rt.Get(), g.fHint.Get(), hint, r, B(theme::TextDim));
}

void Paint() {
    if (!CreateDevice()) return;
    const float sMouse = ScaleAt(g.mouse);
    const float sSel = SelUsable() ? SelScale() : sMouse;
    const bool annotating = Annotating();

    g.rt->BeginDraw();
    g.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    const float W = static_cast<float>(g.vw), H = static_cast<float>(g.vh);
    g.rt->DrawBitmap(g.shot.Get(), gfx::R(0, 0, W, H), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    if (annotating) DrawAnnotations();
    DrawTint();

    if (annotating) {
        EnsureFonts(sSel);
        DrawSelection(sSel);
        DrawDock(sSel);
    } else if (VideoSel()) {
        EnsureFonts(sSel);
        DrawSelection(sSel);
        DrawVideoDock(sSel);
    } else if (OcrMode() && SelUsable()) {
        EnsureFonts(sSel);
        DrawSelection(sSel);
        g.dock.clear();
        g.dockRect = D2D1_RECT_F{};
        g.popRect = D2D1_RECT_F{};
    } else {
        g.dock.clear();
        g.dockRect = D2D1_RECT_F{};
        g.popRect = D2D1_RECT_F{};
    }

    const bool overUi = InDockUi(g.mouse);
    const bool toolActive = annotating && g.tool != Tool::None;
    if (!overUi && g.drag != Drag::Move && !toolActive && !g.editing) {
        EnsureFonts(sMouse);
        DrawLoupe(sMouse);
    }
    if (toolActive && !overUi && g.drag != Drag::Draw) DrawBrushPreview();
    if (!g.hasSel || g.mode == OverlayMode::ColorPicker) {
        EnsureFonts(sMouse);
        DrawHint(sMouse);
    }

    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) DiscardDevice();
}

// ---------------------------------------------------------------- actions

void ActionRecord() {
    if (!VideoSel()) return;
    const POINT tl = ToScreen(POINT{ g.sel.left, g.sel.top });
    const RECT screen{ tl.x, tl.y, tl.x + SelW(), tl.y + SelH() };
    App_BeginRecording(screen);  // before closing, so the host does not bring the main window back into the video
    Overlay_Close();
}

Image ComposeSelection() {
    EndText(true);
    return Annot_Render(Src(), g.sel, g.annots);
}

void ActionCopy() {
    if (!Annotating()) return;
    Image img = ComposeSelection();
    Overlay_Close();
    if (Clipboard_SetImage(App_Host(), img)) App_Toast(T(S::ToastCopiedTitle), T(S::ToastCopiedText));
    else App_Toast(T(S::OvCopy), T(S::ToastClipboardFailed));
}

void ActionSave() {
    if (!Annotating()) return;
    Image img = ComposeSelection();
    Overlay_Close();
    const std::wstring path = Image_NewCapturePath(Cfg().savePath);
    if (!Image_SavePng(img, path)) {
        App_Toast(T(S::OvSave), T(S::ToastSaveFailed));
        return;
    }
    if (Cfg().autoCopy) Clipboard_SetImage(App_Host(), img);
    App_Toast(T(S::ToastSavedTitle), path);
}

void ActionPin() {
    if (!Annotating()) return;
    Image img = ComposeSelection();
    const POINT at = ToScreen(POINT{ g.sel.left, g.sel.top });
    Overlay_Close();
    Pin_Create(std::move(img), at.x, at.y);
}

// Raw pixels (no annotations on top of the text) go to the OCR worker; the overlay closes immediately.
void ActionOcr(OcrTarget target) {
    if (!SelUsable() || g.mode == OverlayMode::ColorPicker || g.mode == OverlayMode::Video) return;
    EndText(false);
    Image img = Image_Crop(g.bits, g.vw, g.vh, g.sel);
    Overlay_Close();
    if (!Ocr_Start(std::move(img), target)) App_Toast(T(S::OcrQuick), T(S::OcrBusy));
}

void ActionDefault() {
    if (OcrMode()) ActionOcr(g.mode == OverlayMode::OcrQuick ? OcrTarget::Quick : OcrTarget::Editor);
    else if (g.mode == OverlayMode::Video) ActionRecord();
    else if (g.mode == OverlayMode::Pin) ActionPin();
    else ActionCopy();
}

void CopyColor(const std::wstring& hex, uint32_t rgb) {
    if (Clipboard_SetText(App_Host(), hex)) Toast_ShowColor(hex, rgb);
    else App_Toast(T(S::ColorPicker), T(S::ToastClipboardFailed));
}

void ActionPickColor(POINT p) {
    const std::wstring hex = HexAt(p);
    const uint32_t rgb = RgbAt(p);
    Overlay_Close();
    CopyColor(hex, rgb);
}

void RunDock(int id) {
    if (id >= DWidth0) {
        SetLevel(kWidths[id - DWidth0]);
        g.popover = false;
    } else if (id >= DSwatch0) {
        SetColor(kPalette[id - DSwatch0]);
        g.popover = false;
    } else if (id >= DArrow && id <= DText) {
        EndText(true);
        const Tool t = static_cast<Tool>(id);
        g.tool = g.tool == t ? Tool::None : t;
        g.popover = false;
    } else {
        switch (id) {
        case DColor: g.popover = !g.popover; break;
        case DUndo:  Undo(); break;
        case DOcr:   ActionOcr(OcrTarget::Editor); return;
        case DPin:   ActionPin(); return;
        case DSave:  ActionSave(); return;
        case DCopy:  ActionCopy(); return;
        case DCancel: Overlay_Close(); return;
        case DRecord: ActionRecord(); return;
        default: break;
        }
    }
    Invalidate();
}

// ---------------------------------------------------------------- input

POINT ClampPt(POINT p) {
    p.x = std::clamp<LONG>(p.x, 0, g.vw);
    p.y = std::clamp<LONG>(p.y, 0, g.vh);
    return p;
}

void SelectMonitorAt(POINT p) {
    RECT mon = MonitorRect(p);
    RECT full{ 0, 0, g.vw, g.vh };
    IntersectRect(&g.sel, &mon, &full);
    g.hasSel = true;
}

void OnDown(POINT p) {
    if (g.mode == OverlayMode::ColorPicker) {
        ActionPickColor(p);
        return;
    }
    if (int d = DockAt(p)) {
        RunDock(d);
        return;
    }
    if (InDockUi(p)) return;  // gaps and padding inside the dock / popover
    if (g.popover) g.popover = false;

    if (Annotating() && g.tool != Tool::None) {
        EndText(true);
        if (g.tool == Tool::Text) {
            if (InsideSel(p)) BeginText(p);
        } else {
            SetCapture(g.hwnd);
            StartStroke(p);
        }
        Invalidate();
        return;
    }
    EndText(true);

    SetCapture(g.hwnd);
    if (int m = HandleAt(p)) {
        g.drag = Drag::Resize;
        g.handleMask = m;
    } else if (InsideSel(p)) {
        g.drag = Drag::Move;
        g.moveOff = POINT{ p.x - g.sel.left, p.y - g.sel.top };
    } else {
        const POINT c = ClampPt(p);
        g.drag = Drag::Create;
        g.anchor = c;
        g.sel = RECT{ c.x, c.y, c.x, c.y };
        g.hasSel = true;
        g.moved = false;
    }
    Invalidate();
}

void OnMove(POINT p) {
    g.mouse = p;
    const POINT c = ClampPt(p);
    switch (g.drag) {
    case Drag::Create:
        if (std::abs(c.x - g.anchor.x) > 2 || std::abs(c.y - g.anchor.y) > 2) g.moved = true;
        g.sel = RECT{ std::min(g.anchor.x, c.x), std::min(g.anchor.y, c.y), std::max(g.anchor.x, c.x), std::max(g.anchor.y, c.y) };
        break;
    case Drag::Move: {
        const int w = SelW(), h = SelH();
        const LONG l = std::clamp<LONG>(p.x - g.moveOff.x, 0, g.vw - w);
        const LONG t = std::clamp<LONG>(p.y - g.moveOff.y, 0, g.vh - h);
        g.sel = RECT{ l, t, l + w, t + h };
        break;
    }
    case Drag::Resize: {
        RECT s = g.sel;
        if (g.handleMask & HL) s.left = c.x;
        if (g.handleMask & HR) s.right = c.x;
        if (g.handleMask & HT) s.top = c.y;
        if (g.handleMask & HB) s.bottom = c.y;
        if (s.left > s.right) {
            std::swap(s.left, s.right);
            if (g.handleMask & (HL | HR)) g.handleMask ^= (HL | HR);
        }
        if (s.top > s.bottom) {
            std::swap(s.top, s.bottom);
            if (g.handleMask & (HT | HB)) g.handleMask ^= (HT | HB);
        }
        g.sel = s;
        break;
    }
    case Drag::Draw:
        ExtendStroke(p);
        break;
    case Drag::None:
        g.dockHover = DockAt(p);
        break;
    }
    Invalidate();
}

void OnUp(POINT p) {
    if (GetCapture() == g.hwnd) ReleaseCapture();
    if (g.drag == Drag::Draw) {
        ExtendStroke(p);
        FinishStroke();
    }
    if (g.drag == Drag::Create && !g.moved) SelectMonitorAt(p);
    g.drag = Drag::None;
    if (g.hasSel && (SelW() < 2 || SelH() < 2)) g.hasSel = false;
    if (!g.hasSel) g.tool = Tool::None;
    g.dockHover = DockAt(p);
    if (OcrMode() && SelUsable()) {  // zero post-capture UI: release = recognise
        ActionDefault();
        return;
    }
    Invalidate();
}

void Nudge(int dx, int dy, bool resize) {
    if (!SelUsable()) return;
    RECT s = g.sel;
    if (resize) {
        s.right = std::clamp<LONG>(s.right + dx, s.left + 1, g.vw);
        s.bottom = std::clamp<LONG>(s.bottom + dy, s.top + 1, g.vh);
    } else {
        const int w = SelW(), h = SelH();
        s.left = std::clamp<LONG>(s.left + dx, 0, g.vw - w);
        s.top = std::clamp<LONG>(s.top + dy, 0, g.vh - h);
        s.right = s.left + w;
        s.bottom = s.top + h;
    }
    g.sel = s;
    Invalidate();
}

LPCWSTR CursorFor(POINT p) {
    if (g.mode == OverlayMode::ColorPicker) return IDC_CROSS;
    if (g.drag == Drag::Move) return IDC_SIZEALL;
    if (g.drag == Drag::Create || g.drag == Drag::Draw) return IDC_CROSS;
    if (DockAt(p)) return IDC_HAND;
    if (InDockUi(p)) return IDC_ARROW;
    if (Annotating() && g.tool == Tool::Text) return InsideSel(p) ? IDC_IBEAM : IDC_ARROW;
    if (Annotating() && g.tool != Tool::None) return IDC_CROSS;
    const int m = g.drag == Drag::Resize ? g.handleMask : HandleAt(p);
    if ((m & (HL | HT)) == (HL | HT) || (m & (HR | HB)) == (HR | HB)) return IDC_SIZENWSE;
    if ((m & (HR | HT)) == (HR | HT) || (m & (HL | HB)) == (HL | HB)) return IDC_SIZENESW;
    if (m & (HL | HR)) return IDC_SIZEWE;
    if (m & (HT | HB)) return IDC_SIZENS;
    if (InsideSel(p)) return IDC_SIZEALL;
    return IDC_CROSS;
}

void OnKey(WPARAM vk) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

    if (g.editing) {
        if (vk == VK_ESCAPE) {
            EndText(false);
            return;
        }
        if (!ctrl) return;  // typing arrives through WM_CHAR
        if (vk == 'Z') { EndText(false); return; }
        if (vk == 'V') { PasteText(); return; }
        if (vk == 'C' || vk == 'S' || vk == 'P' || vk == 'T' || vk == VK_RETURN) EndText(true);
        else return;
    }

    const int step = shift && !ctrl ? 10 : 1;
    switch (vk) {
    case VK_ESCAPE:
        if (g.popover) {
            g.popover = false;
            Invalidate();
        } else {
            Overlay_Close();
        }
        break;
    case VK_RETURN: if (g.mode != OverlayMode::ColorPicker) ActionDefault(); break;
    case 'C':
        if (ctrl) ActionCopy();
        else if (g.mode == OverlayMode::ColorPicker) ActionPickColor(g.mouse);
        else CopyColor(HexAt(g.mouse), RgbAt(g.mouse));
        break;
    case 'S': if (ctrl) ActionSave(); break;
    case 'P': if (ctrl) ActionPin(); break;
    case 'T': if (ctrl && Annotating()) ActionOcr(OcrTarget::Editor); break;
    case 'Z': if (ctrl) Undo(); break;
    case 'A':
        if (ctrl && g.mode != OverlayMode::ColorPicker) {
            g.sel = RECT{ 0, 0, g.vw, g.vh };
            g.hasSel = true;
            Invalidate();
        }
        break;
    case VK_LEFT:  Nudge(-step, 0, ctrl); break;
    case VK_RIGHT: Nudge(step, 0, ctrl); break;
    case VK_UP:    Nudge(0, -step, ctrl); break;
    case VK_DOWN:  Nudge(0, step, ctrl); break;
    default: break;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_LBUTTONDOWN:
        OnDown(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        return 0;
    case WM_MOUSEMOVE:
        OnMove(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        return 0;
    case WM_LBUTTONUP:
        OnUp(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        return 0;
    case WM_LBUTTONDBLCLK: {
        POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (g.mode == OverlayMode::ColorPicker) ActionPickColor(p);
        else if ((Annotating() && g.tool != Tool::None) || DockAt(p) || InDockUi(p)) OnDown(p);  // a fast second click is still a click
        else if (InsideSel(p)) ActionDefault();
        return 0;
    }
    case WM_RBUTTONUP:
        if (g.editing) EndText(false);
        else if (g.popover) g.popover = false;
        else if (g.tool != Tool::None) g.tool = Tool::None;
        else {
            Overlay_Close();
            return 0;
        }
        Invalidate();
        return 0;
    case WM_MOUSEWHEEL: {
        if (!Annotating()) return 0;
        g.wheelAcc += GET_WHEEL_DELTA_WPARAM(wParam);
        const int notches = g.wheelAcc / WHEEL_DELTA;
        if (notches != 0) {
            g.wheelAcc -= notches * WHEEL_DELTA;
            SetLevel(g.level + notches);
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (g.drag != Drag::None && reinterpret_cast<HWND>(lParam) != hwnd) {
            if (g.drag == Drag::Draw) FinishStroke();
            g.drag = Drag::None;
            Invalidate();
        }
        return 0;

    case WM_KEYDOWN:
        OnKey(wParam);
        return 0;

    case WM_CHAR:
        if (g.editing) TypeChar(static_cast<wchar_t>(wParam));
        return 0;

    case WM_TIMER:
        if (wParam == kTimerCaret && g.editing) {
            g.caretOn = !g.caretOn;
            Invalidate();
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, CursorFor(g.mouse)));
            return TRUE;
        }
        break;

    case WM_DPICHANGED:
        return 0;  // the overlay spans the whole virtual screen in physical pixels; never resize it

    case WM_DISPLAYCHANGE:
        Overlay_Close();
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CLOSE:
        Overlay_Close();
        return 0;

    case WM_DESTROY: {
        KillTimer(hwnd, kTimerCaret);
        DiscardDevice();
        g.fPill.Reset(); g.fHex.Reset(); g.fDock.Reset(); g.fHint.Reset();
        g.fontScale = 0.0f;
        if (g.dib) DeleteObject(g.dib);
        g.dib = nullptr;
        g.bits = nullptr;
        g.dock.clear();
        g.dock.shrink_to_fit();
        g.annots.clear();
        g.annots.shrink_to_fit();
        g.cur = Annot{};
        g.edit = Annot{};
        g.editing = false;
        g.popover = false;
        g.tool = Tool::None;
        g.hwnd = nullptr;
        PostMessageW(App_Host(), WM_APP_OVERLAY_DONE, 0, 0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool RegisterOnce() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = App_Instance();
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

} // namespace

bool Overlay_Open(OverlayMode mode) {
    if (g.hwnd) return false;
    if (!RegisterOnce()) return false;
    if (!GrabScreens()) return false;

    g.mode = mode;
    g.hasSel = false;
    g.sel = RECT{};
    g.drag = Drag::None;
    g.dockHover = DNone;
    g.tool = Tool::None;
    g.popover = false;
    g.editing = false;
    g.wheelAcc = 0;
    g.annots.clear();
    POINT cur;
    GetCursorPos(&cur);
    g.mouse = POINT{ cur.x - g.vx, cur.y - g.vy };

    g.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"Owlshot Capture", WS_POPUP,
                             g.vx, g.vy, g.vw, g.vh, nullptr, nullptr, App_Instance(), nullptr);
    if (!g.hwnd) {
        DeleteObject(g.dib);
        g.dib = nullptr;
        g.bits = nullptr;
        return false;
    }
    // Windows may have moved/resized the popup for DPI reasons during creation; pin it back to the virtual screen.
    SetWindowPos(g.hwnd, HWND_TOPMOST, g.vx, g.vy, g.vw, g.vh, SWP_NOACTIVATE);
    if (!App_Headless()) ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    App_ForceForeground(g.hwnd);
    return true;
}

bool Overlay_IsOpen() { return g.hwnd != nullptr; }

void Overlay_Close() {
    if (!g.hwnd) return;
    if (GetCapture() == g.hwnd) ReleaseCapture();
    DestroyWindow(g.hwnd);
}

void Overlay_Refresh() { Invalidate(); }

bool Overlay_SelfTest(std::wstring& log, Image& composed) {
    bool ok = true;
    auto fail = [&](const std::wstring& ctx, const wchar_t* what) {
        log += L"  FAIL overlay " + ctx + L": " + what + L"\n";
        ok = false;
    };
    int overflow = 0;
    std::wstring textLog;
    gfx::SetTextAudit(&overflow, &textLog);
    const Lang savedLang = g_lang.load();
    struct ModeDef { OverlayMode mode; const wchar_t* name; std::vector<int> dock; };
    const ModeDef modes[] = {
        { OverlayMode::Capture, L"capture", { DArrow, DRect, DPen, DHighlighter, DPixelate, DText, DColor, DUndo, DOcr, DPin, DSave, DCopy } },
        { OverlayMode::ColorPicker, L"color-picker", {} },
        { OverlayMode::Video, L"video", { DCancel, DRecord } },
        { OverlayMode::OcrQuick, L"ocr", {} },
    };
    int runs = 0;
    for (Lang lang : { Lang::EN, Lang::TR }) {
        g_lang.store(lang);
        for (const ModeDef& m : modes) {
            const std::wstring ctx = std::wstring(lang == Lang::TR ? L"TR/" : L"EN/") + m.name;
            if (!Overlay_Open(m.mode)) {
                fail(ctx, L"could not open (screen grab / window)");
                continue;
            }
            ++runs;
            // 480x320 selection centred on the primary monitor, cursor in its middle.
            const POINT c{ GetSystemMetrics(SM_CXSCREEN) / 2 - g.vx, GetSystemMetrics(SM_CYSCREEN) / 2 - g.vy };
            g.mouse = c;
            if (m.mode != OverlayMode::ColorPicker) {
                g.hasSel = true;
                g.sel = RECT{ c.x - 240, c.y - 160, c.x + 240, c.y + 160 };
            }
            if (m.mode == OverlayMode::Capture) {
                g.tool = Tool::Arrow;
                Annot a;
                a.tool = Tool::Arrow;
                a.pts = { D2D1::Point2F(static_cast<float>(g.sel.left + 20), static_cast<float>(g.sel.top + 20)),
                          D2D1::Point2F(static_cast<float>(g.sel.right - 20), static_cast<float>(g.sel.bottom - 20)) };
                g.annots.push_back(a);
                a.tool = Tool::Rect;
                g.annots.push_back(a);
            }
            Paint();
            if (!g.rt || !g.shot) fail(ctx, L"render target / frozen bitmap not created");
            for (int id : m.dock) {
                bool found = false;
                for (auto& d : g.dock) found |= d.second == id;
                if (!found) fail(ctx, L"dock button missing");
            }
            const D2D1_RECT_F vs = gfx::R(0.0f, 0.0f, static_cast<float>(g.vw), static_cast<float>(g.vh));
            for (size_t i = 0; i < g.dock.size(); ++i) {
                const D2D1_RECT_F& a = g.dock[i].first;
                if (a.left < vs.left || a.top < vs.top || a.right > vs.right || a.bottom > vs.bottom) fail(ctx, L"dock outside the screen");
                for (size_t j = i + 1; j < g.dock.size(); ++j) {
                    const D2D1_RECT_F& b = g.dock[j].first;
                    if (std::min(a.right, b.right) - std::max(a.left, b.left) > 0.5f &&
                        std::min(a.bottom, b.bottom) - std::max(a.top, b.top) > 0.5f)
                        fail(ctx, L"dock buttons overlap");
                }
            }
            if (m.mode == OverlayMode::ColorPicker) {
                const std::wstring hex = HexAt(c);
                if (hex.size() != 7 || hex[0] != L'#') fail(ctx, L"color picker hex");
            }
            if (m.mode == OverlayMode::Capture && lang == Lang::EN) {
                composed = ComposeSelection();
                if (composed.w != 480 || composed.h != 320) fail(ctx, L"annotated export has the wrong size");
            }
            if (overflow) {
                fail(ctx, L"text does not fit");
                log += textLog;
                textLog.clear();
                overflow = 0;
            }
            Overlay_Close();
            if (g.hwnd || g.dib || g.bits || g.rt || g.shot || g.brush || g.fDock || !g.annots.empty())
                fail(ctx, L"resources not released on close");
        }
    }
    gfx::SetTextAudit(nullptr, nullptr);
    g_lang.store(savedLang);
    wchar_t line[128];
    swprintf_s(line, L"  %s overlay: %d opens (capture dock, color picker, video dock, OCR; EN+TR), all released\n",
               ok ? L"ok  " : L"FAIL", runs);
    log += line;
    return ok;
}
