#include "recorder.h"
#include "main_window.h"
#include "app.h"
#include "config.h"
#include "gdiplus_inc.h"
#include "gfx.h"
#include "hotkeys.h"
#include "icons.h"
#include "localization.h"
#include "logo.h"
#include "theme.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellscalingapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.Main";
constexpr float kDefW = 1048.0f;     // default window size in DIPs (clamped to the work area)
constexpr float kDefH = 720.0f;
constexpr float kMinW = 760.0f;      // minimum tracking size in DIPs
constexpr float kMinH = 680.0f;
constexpr float kSidebar = 198.0f;
constexpr float kTitleH = 40.0f;
constexpr float kX0 = kSidebar + 22.0f;
constexpr float kGap = 12.0f;        // guaranteed vertical breathing room between sections
constexpr UINT_PTR kTimerRam = 1;
constexpr UINT_PTR kTimerTip = 2;
constexpr UINT_PTR kTimerScroll = 3;
constexpr UINT_PTR kTimerRelease = 4;
// The CPU rasterizer (WARP) keeps ~6 MB of caches alive while it is used and frees them ~1-2 s after the
// last frame, so the render target is dropped once the window has been still for a moment.
constexpr UINT kReleaseIdleMs = 1200;

enum Hit : int {
    HNone = 0, HClose, HMax, HMin, HTrayInd,
    HNav0, HNav1, HNav2, HNav3, HNav4,
    HCardCapture, HCardRecord, HCardOcrQuick, HCardOcrEditor, HCardPin, HCardColor,
    HKey0, HKeyLast = HKey0 + kHotkeyCount - 1,
    HMic, HSys, HCopy, HStartup, HFolder, HLangEN, HLangTR, HReset,
};

struct State {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    Page page = Page::Capture;

    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1Bitmap> logo;  // brand icon, sized to the header box in physical px
    ComPtr<IDWriteTextFormat> fLogo, fTitle, fHeading, fBody, fSmall, fCaption, fKey, fPath, fCenter, fCardTitle, fBadge;

    float w = kDefW, h = kDefH;      // client size in DIPs
    float scroll = 0.0f, scrollTarget = 0.0f, contentH = 0.0f;
    float yOff = 0.0f;               // scroll offset applied to hit rects while drawing page content
    bool inContent = false;

    std::vector<std::pair<D2D1_RECT_F, int>> hits;
    int hover = HNone;
    int pressed = HNone;
    bool tracking = false;
    bool tipVisible = false;

    int recording = -1;
    UINT recMods = 0;

    double ramMB = 0.0;
    bool toldAboutTray = false;
};

State g;


float X1() { return g.w - 20.0f; }
float MaxScroll() { return std::max(0.0f, g.contentH - g.h); }

// ---------------------------------------------------------------- resources

void CreateFonts() {
    if (g.fBody) return;
    g.fLogo    = gfx::Font(22.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g.fTitle   = gfx::Font(16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g.fHeading = gfx::Font(17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g.fBody    = gfx::Font(14.0f);
    g.fSmall   = gfx::Font(12.5f);
    g.fCaption = gfx::Font(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    g.fKey     = gfx::Font(12.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fPath    = gfx::Font(13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    g.fCenter  = gfx::Font(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fCardTitle = gfx::Font(15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    g.fBadge   = gfx::Font(12.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, true);
}

void ReleaseFonts() {
    g.fLogo.Reset(); g.fTitle.Reset(); g.fHeading.Reset(); g.fBody.Reset(); g.fSmall.Reset();
    g.fCaption.Reset(); g.fKey.Reset(); g.fPath.Reset(); g.fCenter.Reset(); g.fCardTitle.Reset(); g.fBadge.Reset();
}

bool CreateDevice() {
    if (g.rt) return true;
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        gfx::kTargetType, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        static_cast<float>(g.dpi), static_cast<float>(g.dpi));
    D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(
        g.hwnd, D2D1::SizeU(static_cast<UINT32>(rc.right), static_cast<UINT32>(rc.bottom)));
    if (FAILED(gfx::D2D()->CreateHwndRenderTarget(props, hp, &g.rt))) return false;
    g.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(g.rt->CreateSolidColorBrush(gfx::C(theme::Text), &g.brush))) {
        g.rt.Reset();
        return false;
    }
    return true;
}

void DiscardDevice() {
    g.logo.Reset();
    g.brush.Reset();
    g.rt.Reset();
}

ID2D1SolidColorBrush* B(uint32_t rgb, float a = 1.0f) {
    g.brush->SetColor(gfx::C(rgb, a));
    return g.brush.Get();
}

float Dip(int px) { return static_cast<float>(px) * 96.0f / static_cast<float>(g.dpi); }
int Px(float dip) { return static_cast<int>(dip * static_cast<float>(g.dpi) / 96.0f + 0.5f); }

// Page content is drawn scrolled; hit rects are stored in client DIPs and clipped to the content viewport.
void AddHit(const D2D1_RECT_F& r, int id) {
    D2D1_RECT_F c = gfx::R(r.left, r.top - g.yOff, r.right, r.bottom - g.yOff);
    if (g.inContent) {
        if (c.bottom <= kTitleH || c.top >= g.h) return;
        c.top = std::max(c.top, kTitleH);
    }
    g.hits.emplace_back(c, id);
}

int HitTest(float x, float y) {
    for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it)
        if (gfx::Contains(it->first, x, y)) return it->second;
    return HNone;
}

const D2D1_RECT_F* HitRect(int id) {
    for (auto& h : g.hits)
        if (h.second == id) return &h.first;
    return nullptr;
}

bool Hovered(int id) { return g.hover == id; }

// ---------------------------------------------------------------- widgets

std::wstring KeyText(int index) {
    if (g.recording == index) {
        if (g.recMods == 0) return T(S::PressKeys);
        Hotkey partial{ g.recMods, 0 };
        std::wstring s;
        if (partial.mods & MOD_CONTROL) s += L"Ctrl + ";
        if (partial.mods & MOD_SHIFT) s += L"Shift + ";
        if (partial.mods & MOD_ALT) s += L"Alt + ";
        if (partial.mods & MOD_WIN) s += L"Win + ";
        return s + L"…";
    }
    return Hotkey_ToString(Cfg().hotkeys[index]);
}

D2D1_RECT_F Keycap(float right, float cy, const std::wstring& text, bool active, bool hot) {
    const float w = gfx::TextWidth(g.fKey.Get(), text) + 24.0f;
    D2D1_RECT_F r = gfx::R(right - w, cy - 15.0f, right, cy + 15.0f);
    gfx::FillRound(g.rt.Get(), r, 6.0f, B(hot ? theme::SurfaceHi : theme::Keycap));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 5.5f, B(active ? theme::Accent : theme::KeycapEdge), active ? 1.5f : 1.0f);
    gfx::Text(g.rt.Get(), g.fKey.Get(), text, r, B(active ? theme::Accent : theme::Text));
    return r;
}

void Switch(float right, float cy, bool on, bool hot) {
    D2D1_RECT_F r = gfx::R(right - 38.0f, cy - 11.0f, right, cy + 11.0f);
    uint32_t track = on ? theme::Accent : theme::SwitchOff;
    gfx::FillRound(g.rt.Get(), r, 11.0f, B(track, hot && !on ? 0.85f : 1.0f));
    const float kx = on ? r.right - 11.0f : r.left + 11.0f;
    g.rt->FillEllipse(D2D1::Ellipse(gfx::P(kx, cy), 7.5f, 7.5f), B(on ? 0xFFFFFF : 0xC9CBD1));
}

void LangSegment(float right, float cy) {
    const bool tr = g_lang.load() == Lang::TR;
    D2D1_RECT_F box = gfx::R(right - 92.0f, cy - 15.0f, right, cy + 15.0f);
    gfx::FillRound(g.rt.Get(), box, 7.0f, B(theme::Surface));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(box, -0.5f), 6.5f, B(theme::Border));
    D2D1_RECT_F en = gfx::R(box.left + 3.0f, box.top + 3.0f, box.left + 46.0f, box.bottom - 3.0f);
    D2D1_RECT_F trR = gfx::R(box.left + 46.0f, box.top + 3.0f, box.right - 3.0f, box.bottom - 3.0f);
    D2D1_RECT_F active = tr ? trR : en;
    gfx::FillRound(g.rt.Get(), active, 5.0f, B(theme::Accent));
    if (!tr && Hovered(HLangTR)) gfx::FillRound(g.rt.Get(), trR, 5.0f, B(theme::SurfaceHi));
    if (tr && Hovered(HLangEN)) gfx::FillRound(g.rt.Get(), en, 5.0f, B(theme::SurfaceHi));
    gfx::Text(g.rt.Get(), g.fCenter.Get(), L"EN", en, B(tr ? theme::TextDim : 0xFFFFFF));
    gfx::Text(g.rt.Get(), g.fCenter.Get(), L"TR", trR, B(tr ? 0xFFFFFF : theme::TextDim));
    AddHit(en, HLangEN);
    AddHit(trR, HLangTR);
}

void PathBox(const D2D1_RECT_F& r) {
    const bool hot = Hovered(HFolder);
    gfx::FillRound(g.rt.Get(), r, 7.0f, B(hot ? theme::SurfaceHi : theme::Surface));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 6.5f, B(hot ? theme::KeycapEdge : theme::Border));
    D2D1_RECT_F text = gfx::R(r.left + 12.0f, r.top, r.right - 48.0f, r.bottom);
    gfx::Text(g.rt.Get(), g.fPath.Get(), Cfg().savePath, text, B(theme::Text));
    g.rt->DrawLine(gfx::P(r.right - 40.0f, r.top + 1.0f), gfx::P(r.right - 40.0f, r.bottom - 1.0f), B(theme::Border), 1.0f);
    gfx::Text(g.rt.Get(), g.fCenter.Get(), L"…", gfx::R(r.right - 40.0f, r.top, r.right, r.bottom), B(theme::TextDim));
    AddHit(r, HFolder);
}

void Card(const D2D1_RECT_F& r, Icon icon, S title, S sub, int hotkeyIndex, int hitId) {
    const bool hot = Hovered(hitId);
    gfx::FillRound(g.rt.Get(), r, 10.0f, B(hot ? theme::SurfaceHi : theme::Surface));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 9.5f, B(hot ? theme::KeycapEdge : theme::Border));
    const float cy = (r.top + r.bottom) * 0.5f;
    DrawIcon(g.rt.Get(), icon, gfx::R(r.left + 24.0f, cy - 17.0f, r.left + 58.0f, cy + 17.0f), B(hot ? theme::Accent : theme::IconFg), 1.7f);
    gfx::Text(g.rt.Get(), g.fTitle.Get(), T(title), gfx::R(r.left + 82.0f, cy - 24.0f, r.right - 120.0f, cy - 2.0f), B(theme::Text));
    gfx::Text(g.rt.Get(), g.fSmall.Get(), T(sub), gfx::R(r.left + 82.0f, cy + 2.0f, r.right - 16.0f, cy + 24.0f), B(theme::TextDim));
    Keycap(r.right - 18.0f, cy - 12.0f, Hotkey_ToString(Cfg().hotkeys[hotkeyIndex]), false, false);
    AddHit(r, hitId);
}

// Bento action card: [icon tile]            [shortcut pill]
//                    Title
//                    Subtitle
void BentoCard(const D2D1_RECT_F& r, Icon icon, S title, S sub, HotkeyId hk, int hitId) {
    const bool hot = Hovered(hitId), down = hot && g.pressed == hitId;
    gfx::FillRound(g.rt.Get(), r, 12.0f, B(down ? theme::Keycap : (hot ? theme::SurfaceHi : theme::Surface)));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 11.5f, B(hot ? theme::Accent : theme::Border), hot ? 1.2f : 1.0f);

    const D2D1_RECT_F tile = gfx::R(r.left + 18.0f, r.top + 18.0f, r.left + 58.0f, r.top + 58.0f);
    gfx::FillRound(g.rt.Get(), tile, 10.0f, B(hot ? theme::Accent : theme::Keycap, hot ? 0.16f : 1.0f));
    DrawIcon(g.rt.Get(), icon, gfx::Inflate(tile, -9.0f), B(hot ? theme::Accent : theme::IconFg), 1.6f);

    const std::wstring key = Hotkey_ToString(Cfg().hotkeys[static_cast<int>(hk)]);
    const float maxW = (r.right - 14.0f) - (tile.right + 12.0f);
    const float kw = std::min(gfx::TextWidth(g.fBadge.Get(), key) + 22.0f, maxW);
    if (kw >= 44.0f) {
        const D2D1_RECT_F pill = gfx::R(r.right - 14.0f - kw, r.top + 25.0f, r.right - 14.0f, r.top + 51.0f);
        gfx::FillRound(g.rt.Get(), pill, 13.0f, B(theme::Keycap));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(pill, -0.5f), 12.5f, B(theme::KeycapEdge), 1.0f);
        gfx::Text(g.rt.Get(), g.fBadge.Get(), key, gfx::R(pill.left + 8.0f, pill.top, pill.right - 8.0f, pill.bottom), B(theme::TextDim));
    }
    gfx::Text(g.rt.Get(), g.fCardTitle.Get(), T(title), gfx::R(r.left + 18.0f, r.top + 70.0f, r.right - 14.0f, r.top + 92.0f), B(theme::Text));
    gfx::Text(g.rt.Get(), g.fCaption.Get(), T(sub), gfx::R(r.left + 18.0f, r.top + 94.0f, r.right - 14.0f, r.top + 114.0f), B(theme::TextDim));
    AddHit(r, hitId);
}

void Heading(float y, S text) {
    gfx::Text(g.rt.Get(), g.fHeading.Get(), T(text), gfx::R(kX0 + 10.0f, y, X1(), y + 26.0f), B(theme::Text));
}

void ShortcutRows(float y0) {
    static constexpr Icon icons[kHotkeyCount] = { Icon::Camera, Icon::Video, Icon::Pin, Icon::Eyedropper, Icon::Ocr, Icon::OcrEdit };
    static constexpr S labels[kHotkeyCount] = { S::Screenshot, S::ScreenVideo, S::PinToScreen, S::ColorPicker, S::OcrQuick, S::OcrEditor };
    constexpr float rowH = 49.0f;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const float top = y0 + rowH * static_cast<float>(i);
        const float cy = top + rowH * 0.5f;
        g.rt->DrawLine(gfx::P(kX0, top + 0.5f), gfx::P(X1(), top + 0.5f), B(theme::Border), 1.0f);
        DrawIcon(g.rt.Get(), icons[i], gfx::R(kX0 + 10.0f, cy - 11.0f, kX0 + 32.0f, cy + 11.0f), B(theme::IconDim), 1.6f);
        gfx::Text(g.rt.Get(), g.fBody.Get(), T(labels[i]), gfx::R(kX0 + 62.0f, top, X1() - 200.0f, top + rowH), B(theme::Text));
        const int id = HKey0 + i;
        D2D1_RECT_F kc = Keycap(X1() - 14.0f, cy, KeyText(i), g.recording == i, Hovered(id));
        AddHit(gfx::Inflate(kc, 4.0f), id);
    }
    const float bottom = y0 + rowH * static_cast<float>(kHotkeyCount);
    g.rt->DrawLine(gfx::P(kX0, bottom + 0.5f), gfx::P(X1(), bottom + 0.5f), B(theme::Border), 1.0f);
}

void ToggleRow(float left, float right, float cy, Icon icon, S label, bool on, int id) {
    const bool hot = Hovered(id);
    DrawIcon(g.rt.Get(), icon, gfx::R(left + 6.0f, cy - 10.0f, left + 26.0f, cy + 10.0f), B(theme::IconDim), 1.5f);
    gfx::Text(g.rt.Get(), g.fBody.Get(), T(label), gfx::R(left + 44.0f, cy - 14.0f, right - 50.0f, cy + 14.0f), B(theme::Text));
    Switch(right, cy, on, hot);
    AddHit(gfx::R(left, cy - 16.0f, right, cy + 16.0f), id);
}

enum class RowKind { Switch, Lang, Path, Value, None };

void SettingRow(float y, Icon icon, S title, const wchar_t* sub, RowKind kind, bool on, int id, const wchar_t* value = nullptr) {
    D2D1_RECT_F r = gfx::R(kX0, y, X1(), y + 60.0f);
    const bool hot = id != HNone && Hovered(id) && kind == RowKind::Switch;
    gfx::FillRound(g.rt.Get(), r, 10.0f, B(hot ? theme::SurfaceHi : theme::Surface));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 9.5f, B(theme::Border));
    const float cy = y + 30.0f;
    DrawIcon(g.rt.Get(), icon, gfx::R(kX0 + 18.0f, cy - 10.0f, kX0 + 38.0f, cy + 10.0f), B(theme::IconDim), 1.5f);
    const float pathW = std::clamp((X1() - kX0) * 0.5f, 220.0f, 444.0f);
    const float textRight = kind == RowKind::Path ? X1() - pathW - 36.0f : X1() - 140.0f;
    if (sub && *sub) {
        gfx::Text(g.rt.Get(), g.fBody.Get(), T(title), gfx::R(kX0 + 56.0f, y + 9.0f, textRight, y + 31.0f), B(theme::Text));
        gfx::Text(g.rt.Get(), g.fCaption.Get(), sub, gfx::R(kX0 + 56.0f, y + 30.0f, kind == RowKind::None ? X1() - 18.0f : textRight, y + 50.0f), B(theme::TextDim));
    } else {
        gfx::Text(g.rt.Get(), g.fBody.Get(), T(title), gfx::R(kX0 + 56.0f, y, textRight, y + 60.0f), B(theme::Text));
    }
    switch (kind) {
    case RowKind::Switch:
        Switch(X1() - 18.0f, cy, on, hot);
        AddHit(r, id);
        break;
    case RowKind::Lang:
        LangSegment(X1() - 18.0f, cy);
        break;
    case RowKind::Path:
        PathBox(gfx::R(X1() - 14.0f - pathW, cy - 18.0f, X1() - 14.0f, cy + 18.0f));
        break;
    case RowKind::Value:
        if (value) {
            float w = gfx::TextWidth(g.fSmall.Get(), value);
            gfx::Text(g.rt.Get(), g.fSmall.Get(), value, gfx::R(X1() - 18.0f - w - 2.0f, y, X1() - 16.0f, y + 60.0f), B(theme::TextDim));
        }
        break;
    case RowKind::None:
        break;
    }
}

// ---------------------------------------------------------------- frame parts

void DrawSidebar() {
    g.rt->DrawLine(gfx::P(kSidebar - 0.5f, 0.0f), gfx::P(kSidebar - 0.5f, g.h), B(theme::Border), 1.0f);

    {
        const D2D1_RECT_F box = gfx::R(24.0f, 26.0f, 62.0f, 64.0f);
        const int px = static_cast<int>(std::lround((box.right - box.left) * static_cast<float>(g.dpi) / 96.0f));
        if (g.logo && static_cast<int>(g.logo->GetPixelSize().width) != px) g.logo.Reset();
        if (!g.logo) g.logo = CreateOwlBitmap(g.rt.Get(), px);
        if (g.logo) g.rt->DrawBitmap(g.logo.Get(), box, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    gfx::Text(g.rt.Get(), g.fLogo.Get(), L"owlshot", gfx::R(72.0f, 26.0f, kSidebar - 8.0f, 64.0f), B(theme::Text));

    static constexpr Icon icons[5] = { Icon::Crop, Icon::Keyboard, Icon::Video, Icon::Gear, Icon::Info };
    static constexpr S labels[5] = { S::NavCapture, S::NavShortcuts, S::NavVideo, S::NavSettings, S::NavGuide };
    for (int i = 0; i < 5; ++i) {
        const float top = 104.0f + 50.0f * static_cast<float>(i);
        D2D1_RECT_F r = gfx::R(24.0f, top, kSidebar - 14.0f, top + 42.0f);
        const bool active = static_cast<int>(g.page) == i;
        const bool hot = Hovered(HNav0 + i);
        if (active) gfx::FillRound(g.rt.Get(), r, 8.0f, B(theme::Surface));
        else if (hot) gfx::FillRound(g.rt.Get(), r, 8.0f, B(theme::Surface, 0.6f));
        if (active) g.rt->FillEllipse(D2D1::Ellipse(gfx::P(14.0f, top + 21.0f), 3.5f, 3.5f), B(theme::Accent));
        const float cy = top + 21.0f;
        DrawIcon(g.rt.Get(), icons[i], gfx::R(r.left + 12.0f, cy - 10.0f, r.left + 32.0f, cy + 10.0f),
                 B(active || hot ? theme::Accent : theme::IconFg), 1.5f);
        gfx::Text(g.rt.Get(), g.fBody.Get(), T(labels[i]), gfx::R(r.left + 46.0f, top, r.right - 4.0f, top + 42.0f),
                  B(active ? theme::Text : theme::TextDim));
        AddHit(r, HNav0 + i);
    }

    const float sy = g.h - 56.0f;
    g.rt->DrawLine(gfx::P(0.0f, sy + 0.5f), gfx::P(kSidebar - 1.0f, sy + 0.5f), B(theme::Border), 1.0f);
    // The status pill itself is drawn with GDI+ (DrawStatus) so the 1 Hz RAM refresh never wakes Direct2D up.
}

void DrawTitleBar() {
    gfx::Text(g.rt.Get(), g.fCaption.Get(), T(S::TitleVersion), gfx::R(kX0 + 10.0f, 0.0f, kX0 + 300.0f, kTitleH), B(theme::TextMuted));

    struct Btn { int id; Icon icon; D2D1_RECT_F r; };
    const float W = g.w;
    const Btn btns[4] = {
        { HTrayInd, Icon::Tray,     gfx::R(W - 184.0f, 0.0f, W - 138.0f, kTitleH) },
        { HMin,     Icon::Minimize, gfx::R(W - 138.0f, 0.0f, W - 92.0f, kTitleH) },
        { HMax,     IsZoomed(g.hwnd) ? Icon::Restore : Icon::Maximize, gfx::R(W - 92.0f, 0.0f, W - 46.0f, kTitleH) },
        { HClose,   Icon::Close,    gfx::R(W - 46.0f, 0.0f, W, kTitleH) },
    };
    for (const Btn& b : btns) {
        const bool hot = Hovered(b.id);
        if (hot) g.rt->FillRectangle(b.r, B(b.id == HClose ? theme::CloseHover : theme::SurfaceHi));
        const float cx = (b.r.left + b.r.right) * 0.5f, cy = kTitleH * 0.5f;
        const float s = b.id == HTrayInd ? 8.0f : 7.0f;
        if (b.id == HTrayInd) g.rt->FillEllipse(D2D1::Ellipse(gfx::P(cx + 7.0f, cy - 7.0f), 2.5f, 2.5f), B(theme::Mint));
        DrawIcon(g.rt.Get(), b.icon, gfx::R(cx - s, cy - s, cx + s, cy + s), B(hot ? 0xFFFFFF : theme::IconDim), 1.2f);
        AddHit(b.r, b.id);
    }
}

float PageCapture() {
    // 6 bento action cards: 3 columns on wide windows, 2 columns when narrow.
    struct CardDef { Icon icon; S title, sub; HotkeyId hk; int hit; };
    static constexpr CardDef cards[6] = {
        { Icon::Camera,     S::CaptureImage, S::CaptureImageSub, HotkeyId::Capture,     HCardCapture },
        { Icon::Video,      S::RecordVideo,  S::RecordVideoSub,  HotkeyId::Record,      HCardRecord },
        { Icon::Ocr,        S::OcrQuick,     S::OcrQuickSub,     HotkeyId::OcrQuick,    HCardOcrQuick },
        { Icon::OcrEdit,    S::OcrEditor,    S::OcrEditorSub,    HotkeyId::OcrEditor,   HCardOcrEditor },
        { Icon::Pin,        S::PinToScreen,  S::PinSub,          HotkeyId::Pin,         HCardPin },
        { Icon::Eyedropper, S::ColorPicker,  S::ColorPickerSub,  HotkeyId::ColorPicker, HCardColor },
    };
    const float cw = X1() - kX0;
    const int cols = cw >= 600.0f ? 3 : 2;
    const int rows = (6 + cols - 1) / cols;
    constexpr float cardH = 132.0f;
    const float cardW = (cw - kGap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
    const float top = 64.0f;
    for (int i = 0; i < 6; ++i) {
        const float x = kX0 + static_cast<float>(i % cols) * (cardW + kGap);
        const float y = top + static_cast<float>(i / cols) * (cardH + kGap);
        const CardDef& c = cards[i];
        BentoCard(gfx::R(x, y, x + cardW, y + cardH), c.icon, c.title, c.sub, c.hk, c.hit);
    }
    float y = top + static_cast<float>(rows) * cardH + static_cast<float>(rows - 1) * kGap + 28.0f;

    Heading(y, S::QuickSettings);
    y += 26.0f + 2.0f * kGap;

    const Config& c = Cfg();
    const bool twoCol = cw >= 640.0f;
    const float colSplit = twoCol ? kX0 + std::min(340.0f, cw * 0.45f) : X1();
    const float toggleRight = twoCol ? colSplit - 30.0f : X1();
    ToggleRow(kX0, toggleRight, y + 18.0f, Icon::Mic, S::IncludeMic, c.includeMic, HMic);
    ToggleRow(kX0, toggleRight, y + 54.0f, Icon::Speaker, S::SystemAudio, c.systemAudio, HSys);
    ToggleRow(kX0, toggleRight, y + 90.0f, Icon::Clipboard, S::CopyToClipboard, c.autoCopy, HCopy);
    float ry = y;
    float rx = kX0;
    if (twoCol) {
        g.rt->DrawLine(gfx::P(colSplit + 0.5f, y), gfx::P(colSplit + 0.5f, y + 112.0f), B(theme::Border), 1.0f);
        rx = colSplit + 30.0f;
    } else {
        ry = y + 108.0f + 2.0f * kGap;
    }
    DrawIcon(g.rt.Get(), Icon::Folder, gfx::R(rx, ry + 4.0f, rx + 20.0f, ry + 24.0f), B(theme::IconDim), 1.5f);
    gfx::Text(g.rt.Get(), g.fBody.Get(), T(S::OutputFolder), gfx::R(rx + 38.0f, ry, X1(), ry + 28.0f), B(theme::Text));
    PathBox(gfx::R(rx + 38.0f, ry + 36.0f, X1(), ry + 72.0f));
    const float ly = ry + 72.0f + kGap + 15.0f;  // language row centre
    DrawIcon(g.rt.Get(), Icon::Globe, gfx::R(rx, ly - 10.0f, rx + 20.0f, ly + 10.0f), B(theme::IconDim), 1.5f);
    gfx::Text(g.rt.Get(), g.fBody.Get(), T(S::Language), gfx::R(rx + 38.0f, ly - 14.0f, X1() - 100.0f, ly + 14.0f), B(theme::Text));
    LangSegment(X1(), ly);
    return std::max(y + 108.0f, ly + 15.0f);
}

float PageShortcuts() {
    Heading(64.0f, S::Shortcuts);
    gfx::Text(g.rt.Get(), g.fSmall.Get(), T(S::ShortcutsHint), gfx::R(kX0 + 10.0f, 92.0f, X1(), 114.0f), B(theme::TextDim));
    ShortcutRows(130.0f);
    const float y = 130.0f + 49.0f * kHotkeyCount + 24.0f;
    const float w = gfx::TextWidth(g.fCenter.Get(), T(S::ResetDefaults)) + 36.0f;
    D2D1_RECT_F r = gfx::R(kX0, y, kX0 + w, y + 34.0f);
    const bool hot = Hovered(HReset);
    gfx::FillRound(g.rt.Get(), r, 7.0f, B(hot ? theme::SurfaceHi : theme::Surface));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 6.5f, B(hot ? theme::Accent : theme::Border));
    gfx::Text(g.rt.Get(), g.fCenter.Get(), T(S::ResetDefaults), r, B(hot ? theme::Accent : theme::Text));
    AddHit(r, HReset);
    return r.bottom;
}

float PageVideo() {
    Card(gfx::R(kX0, 64.0f, X1(), 164.0f), Icon::Video, S::RecordVideo, S::RecordVideoSub,
         static_cast<int>(HotkeyId::Record), HCardRecord);
    Heading(190.0f, S::AudioSources);
    const Config& c = Cfg();
    SettingRow(226.0f, Icon::Mic, S::IncludeMic, nullptr, RowKind::Switch, c.includeMic, HMic);
    SettingRow(296.0f, Icon::Speaker, S::SystemAudio, nullptr, RowKind::Switch, c.systemAudio, HSys);
    SettingRow(366.0f, Icon::Video, S::VideoFormat, nullptr, RowKind::Value, false, HNone, T(S::VideoFormatValue));
    SettingRow(436.0f, Icon::Folder, S::OutputFolder, nullptr, RowKind::Path, false, HFolder);
    return 496.0f;
}

float PageSettings() {
    const Config& c = Cfg();
    SettingRow(64.0f, Icon::Globe, S::Language, T(S::LanguageSub), RowKind::Lang, false, HNone);
    SettingRow(134.0f, Icon::Gear,S::StartWithWindows, T(S::StartWithWindowsSub),
               RowKind::Switch, c.startWithWindows, HStartup);
    SettingRow(204.0f, Icon::Clipboard, S::CopyToClipboard, T(S::CopyToClipboardSub), RowKind::Switch, c.autoCopy, HCopy);
    SettingRow(274.0f, Icon::Folder, S::OutputFolder, nullptr, RowKind::Path, false, HFolder);
    std::wstring about = std::wstring(T(S::ConfigFile)) + L":  " + Config_Path();
    SettingRow(344.0f, Icon::Info, S::TitleVersion, about.c_str(), RowKind::None, false, HNone);
    return 404.0f;
}

// Guide: friendly section cards, [disc icon] title / wrapped body / shortcut chips. Card height follows the
// measured body text, so nothing is ever cut in either language or at the minimum width.
float GuideBodyHeight(IDWriteTextFormat* fmt, const std::wstring& text, float width) {
    ComPtr<IDWriteTextLayout> layout;
    if (!fmt || FAILED(gfx::DW()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, width, 10000.0f, &layout)))
        return 20.0f;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return std::ceil(m.height);
}

float PageGuide() {
    struct Section { Icon icon; S title, body; int keys[2]; };
    static constexpr Section kSections[] = {
        { Icon::Camera,   S::Guide1Title, S::Guide1Body, { static_cast<int>(HotkeyId::Capture), -1 } },
        { Icon::Pen,      S::Guide2Title, S::Guide2Body, { -1, -1 } },
        { Icon::Ocr,      S::Guide3Title, S::Guide3Body, { static_cast<int>(HotkeyId::OcrQuick), static_cast<int>(HotkeyId::OcrEditor) } },
        { Icon::Video,    S::Guide4Title, S::Guide4Body, { static_cast<int>(HotkeyId::Record), -1 } },
        { Icon::Keyboard, S::Guide5Title, S::Guide5Body, { static_cast<int>(HotkeyId::Pin), static_cast<int>(HotkeyId::ColorPicker) } },
    };
    static constexpr S kKeyLabels[kHotkeyCount] = { S::Screenshot, S::ScreenVideo, S::PinToScreen, S::ColorPicker, S::OcrQuick, S::OcrEditor };

    Heading(64.0f, S::NavGuide);
    gfx::Text(g.rt.Get(), g.fSmall.Get(), T(S::GuideSub), gfx::R(kX0 + 10.0f, 92.0f, X1(), 114.0f), B(theme::TextDim));

    ComPtr<IDWriteTextFormat> wrap = gfx::Font(13.5f);
    if (wrap) {
        wrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        wrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    const float textX = kX0 + 78.0f, textR = X1() - 20.0f;
    float y = 130.0f;
    for (const Section& s : kSections) {
        const std::wstring body = T(s.body);
        const float bodyH = GuideBodyHeight(wrap.Get(), body, textR - textX);

        // Chips flow onto extra rows when they do not fit side by side.
        struct Chip { std::wstring label, key; float w; };
        std::vector<Chip> chips;
        for (int id : s.keys) {
            if (id < 0) continue;
            const Hotkey& hk = Cfg().hotkeys[id];
            Chip c{ T(kKeyLabels[id]), hk.Valid() ? Hotkey_ToString(hk) : std::wstring(T(S::KeyNone)), 0.0f };
            c.w = gfx::TextWidth(g.fSmall.Get(), c.label) + gfx::TextWidth(g.fKey.Get(), c.key) + 52.0f;
            chips.push_back(std::move(c));
        }
        int chipRows = chips.empty() ? 0 : 1;
        {
            float cx = textX;
            for (const Chip& c : chips) {
                if (cx > textX && cx + c.w > textR) { ++chipRows; cx = textX; }
                cx += c.w + 10.0f;
            }
        }
        const float h = 18.0f + 24.0f + 6.0f + bodyH + (chipRows ? 12.0f + 38.0f * static_cast<float>(chipRows) - 8.0f : 0.0f) + 18.0f;
        const D2D1_RECT_F r = gfx::R(kX0, y, X1(), y + h);
        gfx::FillRound(g.rt.Get(), r, 12.0f, B(theme::Surface));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 11.5f, B(theme::Border));

        const float dcx = kX0 + 40.0f, dcy = y + 38.0f;
        g.rt->FillEllipse(D2D1::Ellipse(gfx::P(dcx, dcy), 22.0f, 22.0f), B(theme::Accent, 0.14f));
        DrawIcon(g.rt.Get(), s.icon, gfx::R(dcx - 11.0f, dcy - 11.0f, dcx + 11.0f, dcy + 11.0f), B(theme::AccentHi), 1.7f);

        gfx::Text(g.rt.Get(), g.fTitle.Get(), T(s.title), gfx::R(textX, y + 18.0f, textR, y + 42.0f), B(theme::Text));
        const float by = y + 48.0f;
        if (wrap) gfx::Text(g.rt.Get(), wrap.Get(), body, gfx::R(textX, by, textR, by + bodyH + 2.0f), B(theme::TextDim));

        float cx = textX, cy = by + bodyH + 12.0f;
        for (const Chip& c : chips) {
            if (cx > textX && cx + c.w > textR) { cx = textX; cy += 38.0f; }
            const D2D1_RECT_F cr = gfx::R(cx, cy, cx + c.w, cy + 30.0f);
            gfx::FillRound(g.rt.Get(), cr, 8.0f, B(theme::Bg));
            gfx::StrokeRound(g.rt.Get(), gfx::Inflate(cr, -0.5f), 7.5f, B(theme::Border));
            const float lw = gfx::TextWidth(g.fSmall.Get(), c.label);
            gfx::Text(g.rt.Get(), g.fSmall.Get(), c.label, gfx::R(cx + 12.0f, cy, cx + 12.0f + lw + 1.0f, cy + 30.0f), B(theme::TextDim));
            const float kw = gfx::TextWidth(g.fKey.Get(), c.key) + 16.0f;
            const D2D1_RECT_F k = gfx::R(cr.right - 4.0f - kw, cy + 4.0f, cr.right - 4.0f, cy + 26.0f);
            gfx::FillRound(g.rt.Get(), k, 5.0f, B(theme::Keycap));
            gfx::StrokeRound(g.rt.Get(), gfx::Inflate(k, -0.5f), 4.5f, B(theme::KeycapEdge));
            gfx::Text(g.rt.Get(), g.fKey.Get(), c.key, k, B(theme::Text));
            cx += c.w + 10.0f;
        }
        y += h + kGap;
    }
    return y - kGap;
}

const wchar_t* TipFor(int id) {
    switch (id) {
    case HClose:   return T(S::TipClose);
    case HMin:     return T(S::TipMinimize);
    case HMax:     return T(IsZoomed(g.hwnd) ? S::TipRestore : S::TipMaximize);
    case HTrayInd: return T(S::TipHideToTray);
    default:
        if (id >= HKey0 && id <= HKeyLast) return g.recording < 0 ? T(S::TipChangeShortcut) : nullptr;
        return nullptr;
    }
}

void DrawTooltip() {
    if (!g.tipVisible) return;
    const wchar_t* tip = TipFor(g.hover);
    const D2D1_RECT_F* anchor = HitRect(g.hover);
    if (!tip || !anchor) return;
    const float w = gfx::TextWidth(g.fSmall.Get(), tip) + 20.0f;
    float left = (anchor->left + anchor->right) * 0.5f - w * 0.5f;
    if (left + w > g.w - 6.0f) left = g.w - 6.0f - w;
    if (left < kSidebar + 6.0f) left = kSidebar + 6.0f;
    float top = anchor->bottom + 6.0f;
    if (top + 28.0f > g.h - 6.0f) top = anchor->top - 34.0f;
    D2D1_RECT_F r = gfx::R(left, top, left + w, top + 28.0f);
    gfx::FillRound(g.rt.Get(), r, 6.0f, B(0x26282E));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 5.5f, B(theme::KeycapEdge));
    D2D1_RECT_F tr = gfx::R(r.left + 10.0f, r.top, r.right, r.bottom);
    gfx::Text(g.rt.Get(), g.fSmall.Get(), tip, tr, B(theme::Text));
}

void Paint() {
    CreateFonts();
    if (!CreateDevice()) return;
    g.hits.clear();
    g.rt->BeginDraw();
    g.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g.rt->Clear(gfx::C(theme::Bg));
    DrawSidebar();
    DrawTitleBar();

    // Page content: clipped below the title bar, scrolled vertically when the window is shorter than the page.
    const float off = std::round(g.scroll);
    g.rt->PushAxisAlignedClip(gfx::R(kSidebar, kTitleH, g.w, g.h), D2D1_ANTIALIAS_MODE_ALIASED);
    g.rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -off));
    g.yOff = off;
    g.inContent = true;
    float bottom = 0.0f;
    switch (g.page) {
    case Page::Capture:   bottom = PageCapture(); break;
    case Page::Shortcuts: bottom = PageShortcuts(); break;
    case Page::Video:     bottom = PageVideo(); break;
    case Page::Settings:  bottom = PageSettings(); break;
    case Page::Guide:     bottom = PageGuide(); break;
    }
    g.inContent = false;
    g.yOff = 0.0f;
    g.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g.rt->PopAxisAlignedClip();
    g.contentH = bottom + 24.0f;

    const float maxS = MaxScroll();
    if (maxS > 0.0f) {  // slim scroll indicator
        const float track = g.h - kTitleH - 12.0f;
        const float thumb = std::max(36.0f, track * (g.h - kTitleH) / (g.contentH - kTitleH));
        const float ty = kTitleH + 6.0f + (track - thumb) * (g.scroll / maxS);
        gfx::FillRound(g.rt.Get(), gfx::R(g.w - 7.0f, ty, g.w - 3.0f, ty + thumb), 2.0f, B(theme::KeycapEdge));
    }
    DrawTooltip();
    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) DiscardDevice();
    if (g.scroll > maxS || g.scrollTarget > maxS) {  // window grew or page got shorter
        g.scroll = std::min(g.scroll, maxS);
        g.scrollTarget = std::min(g.scrollTarget, maxS);
        InvalidateRect(g.hwnd, nullptr, FALSE);
    }
}

void Invalidate() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// Bottom-left status: "● Window Open • 4.6 MB". GDI+ straight onto the window DC, physical pixels.
void DrawStatus(HDC dc) {
    if (!dc) return;
    const float k = static_cast<float>(g.dpi) / 96.0f;
    const float sy = g.h - 56.0f;
    Gdiplus::Graphics gr(dc);
    gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gr.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    gr.ScaleTransform(k, k);
    const Gdiplus::RectF box(0.0f, sy + 1.0f, kSidebar - 1.0f, 55.0f);
    Gdiplus::SolidBrush bg(Gdiplus::Color(255, (theme::Bg >> 16) & 0xFF, (theme::Bg >> 8) & 0xFF, theme::Bg & 0xFF));
    gr.FillRectangle(&bg, box);
    const uint32_t dot = Recorder_IsActive() ? 0xFF4757u : theme::Mint;
    Gdiplus::SolidBrush dotBr(Gdiplus::Color(255, (dot >> 16) & 0xFF, (dot >> 8) & 0xFF, dot & 0xFF));
    gr.FillEllipse(&dotBr, 24.5f, sy + 24.5f, 7.0f, 7.0f);
    wchar_t status[96];
    swprintf_s(status, L"%s  •  %.1f MB", T(Recorder_IsActive() ? S::StatusRecording : S::StatusWindowOpen), g.ramMB);
    Gdiplus::FontFamily fam(L"Segoe UI");
    Gdiplus::Font font(&fam, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt;
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush textBr(Gdiplus::Color(255, (theme::TextDim >> 16) & 0xFF, (theme::TextDim >> 8) & 0xFF, theme::TextDim & 0xFF));
    gr.DrawString(status, -1, &font, Gdiplus::RectF(40.0f, sy + 16.0f, kSidebar - 48.0f, 24.0f), &fmt, &textBr);
}

void RefreshStatus() {
    if (!g.hwnd || !IsWindowVisible(g.hwnd) || IsIconic(g.hwnd)) return;
    HDC dc = GetDC(g.hwnd);
    DrawStatus(dc);
    ReleaseDC(g.hwnd, dc);
}

// Frees the render target, brushes, fonts and hit list; the next paint recreates them.
void ReleaseUi() {
    KillTimer(g.hwnd, kTimerRam);
    KillTimer(g.hwnd, kTimerTip);
    KillTimer(g.hwnd, kTimerScroll);
    KillTimer(g.hwnd, kTimerRelease);
    g.tipVisible = false;
    g.hover = HNone;
    DiscardDevice();
    ReleaseFonts();
    g.hits.clear();
    g.hits.shrink_to_fit();
    App_TrimMemory();  // also drops the D2D/DWrite factories and trims the working set
}

// ---------------------------------------------------------------- behaviour

void UpdateRam() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
        g.ramMB = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);  // private bytes: what Owlshot itself holds
}

void StopRecording(bool reinstall) {
    if (g.recording < 0) return;
    g.recording = -1;
    g.recMods = 0;
    Hotkeys_EndRecord();
    if (reinstall) App_Post(AppCmd::HotkeysChanged);
    Invalidate();
}

void StartRecording(int index) {
    if (g.recording == index) {
        StopRecording(true);
        return;
    }
    if (g.recording >= 0) Hotkeys_EndRecord();
    g.recording = index;
    g.recMods = 0;
    g.tipVisible = false;
    Hotkeys_Uninstall();
    Hotkeys_BeginRecord(g.hwnd);
    Invalidate();
}

bool AllowsBareKey(UINT vk) {
    return vk == VK_SNAPSHOT || vk == VK_PAUSE || vk == VK_SCROLL || vk == VK_INSERT || (vk >= VK_F1 && vk <= VK_F24);
}

void OnCaptured(UINT vk, UINT mods) {
    if (g.recording < 0) return;
    if (vk == 0) {
        StopRecording(true);
        return;
    }
    if (mods == 0 && !AllowsBareKey(vk)) return;  // a bare letter would hijack normal typing; keep listening
    Hotkey hk{ mods, vk };
    Config& c = Cfg();
    for (int i = 0; i < kHotkeyCount; ++i) {
        if (i != g.recording && c.hotkeys[i] == hk) {
            App_Toast(T(S::ToastHotkeyFailTitle), T(S::ToastDuplicateKey));
            StopRecording(true);
            return;
        }
    }
    c.hotkeys[g.recording] = hk;
    Config_Save();
    StopRecording(true);
}

void PickFolder() {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    FILEOPENDIALOGOPTIONS opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    dlg->SetTitle(T(S::ChooseFolder));
    ComPtr<IShellItem> start;
    if (SUCCEEDED(SHCreateItemFromParsingName(Cfg().savePath.c_str(), nullptr, IID_PPV_ARGS(&start))))
        dlg->SetFolder(start.Get());
    if (FAILED(dlg->Show(g.hwnd))) return;
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item))) return;
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
        Cfg().savePath = path;
        Config_Save();
    }
    CoTaskMemFree(path);
    Invalidate();
}

void HideToTray() {
    MainWindow_Hide(true);
    if (!g.toldAboutTray) {
        g.toldAboutTray = true;
        App_Toast(T(S::ToastRunningTitle), T(S::ToastRunningText));
    }
}

void Click(int id) {
    Config& c = Cfg();
    if (id >= HKey0 && id <= HKeyLast) {
        StartRecording(id - HKey0);
        Invalidate();
        return;
    }
    switch (id) {
    case HClose:
    case HTrayInd:     HideToTray(); break;
    case HMin:         ShowWindow(g.hwnd, SW_MINIMIZE); return;
    case HMax:         ShowWindow(g.hwnd, IsZoomed(g.hwnd) ? SW_RESTORE : SW_MAXIMIZE); break;
    case HNav0: case HNav1: case HNav2: case HNav3: case HNav4:
        StopRecording(true);
        g.page = static_cast<Page>(id - HNav0);
        g.scroll = g.scrollTarget = 0.0f;
        KillTimer(g.hwnd, kTimerScroll);
        break;
    case HCardCapture:   App_Post(AppCmd::Capture); break;
    case HCardRecord:    App_Post(AppCmd::Record); break;
    case HCardOcrQuick:  App_Post(AppCmd::OcrQuick); break;
    case HCardOcrEditor: App_Post(AppCmd::OcrEditor); break;
    case HCardPin:       App_Post(AppCmd::Pin); break;
    case HCardColor:     App_Post(AppCmd::ColorPicker); break;
    case HMic:  c.includeMic = !c.includeMic; Config_Save(); break;
    case HSys:  c.systemAudio = !c.systemAudio; Config_Save(); break;
    case HCopy: c.autoCopy = !c.autoCopy; Config_Save(); break;
    case HStartup:
        if (Config_ApplyStartup(!c.startWithWindows)) {
            c.startWithWindows = !c.startWithWindows;
            Config_Save();
        }
        break;
    case HFolder: PickFolder(); break;
    case HLangEN: App_Post(AppCmd::LangEN); break;
    case HLangTR: App_Post(AppCmd::LangTR); break;
    case HReset:
        StopRecording(false);
        Config_ResetHotkeys();
        Config_Save();
        App_Post(AppCmd::HotkeysChanged);
        break;
    default: break;
    }
    Invalidate();
}

void SetHover(int id) {
    if (id == g.hover) return;
    g.hover = id;
    g.tipVisible = false;
    KillTimer(g.hwnd, kTimerTip);
    if (TipFor(id)) SetTimer(g.hwnd, kTimerTip, 550, nullptr);
    Invalidate();
}

D2D1_POINT_2F ClientDip(LPARAM lParam) {
    return gfx::P(Dip(GET_X_LPARAM(lParam)), Dip(GET_Y_LPARAM(lParam)));
}

void ApplyDwmStyle(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    COLORREF border = RGB((theme::Border >> 16) & 0xFF, (theme::Border >> 8) & 0xFF, theme::Border & 0xFF);
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam) {  // the whole window is client area; DWM keeps shadow and rounded corners
            if (IsZoomed(hwnd)) {  // a maximized window overhangs the monitor by its frame: pull the client back in
                auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                const UINT dpi = GetDpiForWindow(hwnd);
                const int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                p->rgrc[0].left += fx;
                p->rgrc[0].right -= fx;
                p->rgrc[0].top += fy;
                p->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize = POINT{ Px(kMinW), Px(kMinH) };
        return 0;
    }

    case WM_NCACTIVATE:
        return DefWindowProcW(hwnd, msg, wParam, -1);  // never repaint the (non-existent) caption

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (!IsZoomed(hwnd)) {  // resize borders (the top band is thinner so the caption buttons stay easy to hit)
            RECT wr;
            GetWindowRect(hwnd, &wr);
            const int b = Px(7.0f), bt = Px(4.0f);
            const bool l = pt.x < wr.left + b, r = pt.x >= wr.right - b;
            const bool t = pt.y < wr.top + bt, bo = pt.y >= wr.bottom - b;
            const bool tc = pt.y < wr.top + b;  // corners use the full band
            if ((t || tc) && l) return HTTOPLEFT;
            if ((t || tc) && r) return HTTOPRIGHT;
            if (bo && l) return HTBOTTOMLEFT;
            if (bo && r) return HTBOTTOMRIGHT;
            if (l) return HTLEFT;
            if (r) return HTRIGHT;
            if (t) return HTTOP;
            if (bo) return HTBOTTOM;
        }
        ScreenToClient(hwnd, &pt);
        const float x = Dip(pt.x), y = Dip(pt.y);
        if (HitTest(x, y) != HNone) return HTCLIENT;
        if (y < kTitleH || (x < kSidebar && y < 90.0f)) return HTCAPTION;
        return HTCLIENT;
    }

    case WM_NCMOUSEMOVE:
        SetHover(HNone);
        break;

    case WM_MOUSEMOVE: {
        if (!g.tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            g.tracking = TrackMouseEvent(&tme) != FALSE;
        }
        D2D1_POINT_2F p = ClientDip(lParam);
        SetHover(HitTest(p.x, p.y));
        return 0;
    }

    case WM_MOUSELEAVE:
        g.tracking = false;
        SetHover(HNone);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            const bool hand = g.hover != HNone;
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN: {
        D2D1_POINT_2F p = ClientDip(lParam);
        g.pressed = HitTest(p.x, p.y);
        if (g.pressed != HNone) SetCapture(hwnd);
        Invalidate();
        if (g.recording >= 0 && g.pressed != HKey0 + g.recording) StopRecording(true);
        return 0;
    }

    case WM_LBUTTONUP: {
        D2D1_POINT_2F p = ClientDip(lParam);
        const int id = HitTest(p.x, p.y);
        const int pressed = g.pressed;
        g.pressed = HNone;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (id != HNone && id == pressed) Click(id);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);
        if (Dip(pt.x) < kSidebar || MaxScroll() <= 0.0f) return 0;
        const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
        g.scrollTarget = std::clamp(g.scrollTarget - delta * 72.0f, 0.0f, MaxScroll());
        SetTimer(hwnd, kTimerScroll, 15, nullptr);
        return 0;
    }

    case WM_TIMER:
        if (wParam == kTimerScroll) {  // eased smooth scrolling
            const float d = g.scrollTarget - g.scroll;
            if (std::fabs(d) < 0.5f) {
                g.scroll = g.scrollTarget;
                KillTimer(hwnd, kTimerScroll);
            } else {
                g.scroll += d * 0.3f;
            }
            UpdateWindow(hwnd);
            Invalidate();
            POINT cur;
            GetCursorPos(&cur);
            ScreenToClient(hwnd, &cur);
            SetHover(HitTest(Dip(cur.x), Dip(cur.y)));
        } else if (wParam == kTimerRam) {
            UpdateRam();
            RefreshStatus();
        } else if (wParam == kTimerRelease) {  // window has been still: hand the rasterizer memory back
            KillTimer(hwnd, kTimerRelease);
            if (g.pressed == HNone) {
                DiscardDevice();
                App_ReleaseGraphicsIfIdle();
            }
        } else if (wParam == kTimerTip) {
            KillTimer(hwnd, kTimerTip);
            g.tipVisible = TipFor(g.hover) != nullptr;
            Invalidate();
        }
        return 0;

    case WM_APP_HOTKEY_PREVIEW:
        g.recMods = static_cast<UINT>(lParam);
        Invalidate();
        return 0;

    case WM_APP_HOTKEY_CAPTURED:
        OnCaptured(static_cast<UINT>(wParam), static_cast<UINT>(lParam));
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) StopRecording(true);
        break;

    case WM_SYSKEYDOWN:
        if (wParam == VK_F4) break;
        return 0;

    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {  // nothing is on screen: give every UI resource back
            StopRecording(true);
            ReleaseUi();
            return 0;
        }
        g.w = Dip(LOWORD(lParam));
        g.h = Dip(HIWORD(lParam));
        if (g.rt) g.rt->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        if (IsWindowVisible(hwnd)) {
            UpdateRam();
            SetTimer(hwnd, kTimerRam, 1000, nullptr);
        }
        Invalidate();
        return 0;

    case WM_DPICHANGED: {
        g.dpi = HIWORD(wParam);
        if (g.rt) g.rt->SetDpi(static_cast<float>(g.dpi), static_cast<float>(g.dpi));
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        Paint();
        DrawStatus(dc);
        EndPaint(hwnd, &ps);
        SetTimer(hwnd, kTimerRelease, kReleaseIdleMs, nullptr);
        return 0;
    }

    case WM_CLOSE:
        HideToTray();
        return 0;

    case WM_DESTROY:
        StopRecording(false);
        KillTimer(hwnd, kTimerRam);
        KillTimer(hwnd, kTimerTip);
        DiscardDevice();
        ReleaseFonts();
        g.hits.clear();
        g.hits.shrink_to_fit();
        g.hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool EnsureWindow() {
    if (g.hwnd) return true;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = App_Instance();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = App_Icon(true);
        wc.hIconSm = App_Icon(false);
        wc.lpszClassName = kClass;
        if (!RegisterClassExW(&wc)) return false;
        registered = true;
    }

    POINT cursor;
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    g.dpi = dx;
    const RECT& wa = mi.rcWork;
    const float waW = Dip(wa.right - wa.left), waH = Dip(wa.bottom - wa.top);
    const float dw = std::max(std::min(kDefW, waW - 40.0f), std::min(kMinW, waW));
    const float dh = std::max(std::min(kDefH, waH - 40.0f), std::min(kMinH, waH));
    const int w = Px(dw), h = Px(dh);
    const int x = wa.left + ((wa.right - wa.left) - w) / 2;
    const int y = wa.top + ((wa.bottom - wa.top) - h) / 2;

    g.hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClass, T(S::AppName),
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME,
                             x, y, w, h, nullptr, nullptr, App_Instance(), nullptr);
    if (!g.hwnd) return false;

    const UINT actual = GetDpiForWindow(g.hwnd);
    if (actual != 0 && actual != g.dpi) {
        g.dpi = actual;
        SetWindowPos(g.hwnd, nullptr, 0, 0, Px(dw), Px(dh), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ApplyDwmStyle(g.hwnd);
    SetWindowPos(g.hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
    return true;
}

} // namespace

void MainWindow_Show(int page) {
    if (!EnsureWindow()) return;
    if (page >= 0 && page <= static_cast<int>(Page::Guide)) g.page = static_cast<Page>(page);
    SetWindowTextW(g.hwnd, T(S::AppName));
    UpdateRam();
    if (!App_Headless()) ShowWindow(g.hwnd, IsIconic(g.hwnd) ? SW_RESTORE : SW_SHOW);
    App_ForceForeground(g.hwnd);
    SetTimer(g.hwnd, kTimerRam, 1000, nullptr);
    Invalidate();
}

void MainWindow_Hide(bool releaseResources) {
    if (!g.hwnd) return;
    StopRecording(true);
    KillTimer(g.hwnd, kTimerRam);
    KillTimer(g.hwnd, kTimerTip);
    KillTimer(g.hwnd, kTimerScroll);
    g.tipVisible = false;
    g.hover = HNone;
    ShowWindow(g.hwnd, SW_HIDE);
    if (releaseResources) ReleaseUi();
}

bool MainWindow_HasDevice() { return g.rt != nullptr; }

bool MainWindow_IsVisible() { return g.hwnd && IsWindowVisible(g.hwnd) && !IsIconic(g.hwnd); }

void MainWindow_Refresh() {
    if (!g.hwnd) return;
    SetWindowTextW(g.hwnd, T(S::AppName));
    Invalidate();
}

void MainWindow_Destroy() {
    if (g.hwnd) DestroyWindow(g.hwnd);
}

namespace {
const wchar_t* HitName(int id) {
    static wchar_t buf[16];
    swprintf_s(buf, L"#%d", id);
    return buf;
}
} // namespace

bool MainWindow_SelfTest(std::wstring& log) {
    if (!EnsureWindow()) {
        log += L"  FAIL main window could not be created\n";
        return false;
    }
    bool ok = true;
    int overflow = 0;
    std::wstring textLog;
    gfx::SetTextAudit(&overflow, &textLog);
    const Lang savedLang = g_lang.load();
    struct Sz { float w, h; const wchar_t* name; };
    static constexpr Sz kSizes[] = { { kDefW, kDefH, L"default" }, { kMinW, kMinH, L"minimum" } };
    static constexpr const wchar_t* kPages[] = { L"capture", L"shortcuts", L"video", L"settings", L"guide" };
    int layouts = 0;
    for (const Sz& sz : kSizes) {
        SetWindowPos(g.hwnd, nullptr, 0, 0, Px(sz.w), Px(sz.h), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT rc;
        GetClientRect(g.hwnd, &rc);
        g.w = Dip(rc.right);
        g.h = Dip(rc.bottom);
        DiscardDevice();
        for (Lang lang : { Lang::EN, Lang::TR }) {
            g_lang.store(lang);
            for (int p = 0; p < 5; ++p) {
                g.page = static_cast<Page>(p);
                for (int pass = 0; pass < 2; ++pass) {  // top, then scrolled to the bottom
                    g.hover = HNone;
                    g.tipVisible = false;
                    g.scroll = g.scrollTarget = 0.0f;
                    Paint();
                    if (pass == 1) {
                        if (MaxScroll() <= 0.0f) continue;
                        g.scroll = g.scrollTarget = MaxScroll();
                        Paint();
                    }
                    ++layouts;
                    wchar_t ctx[96];
                    swprintf_s(ctx, L"%s/%s/%s%s", lang == Lang::TR ? L"TR" : L"EN", kPages[p], sz.name, pass ? L"/bottom" : L"");
                    const int before = overflow;
                    if (g.hits.empty()) {
                        log += std::wstring(L"  FAIL ") + ctx + L": nothing was laid out\n";
                        ok = false;
                    }
                    for (size_t i = 0; i < g.hits.size(); ++i) {
                        const D2D1_RECT_F& a = g.hits[i].first;
                        if (a.left < -0.5f || a.top < -0.5f || a.right > g.w + 0.5f || a.bottom > g.h + 0.5f) {
                            log += std::wstring(L"  FAIL ") + ctx + L": hit " + HitName(g.hits[i].second) + L" outside the client area\n";
                            ok = false;
                        }
                        for (size_t j = i + 1; j < g.hits.size(); ++j) {
                            const D2D1_RECT_F& b = g.hits[j].first;
                            const float ix = std::min(a.right, b.right) - std::max(a.left, b.left);
                            const float iy = std::min(a.bottom, b.bottom) - std::max(a.top, b.top);
                            if (ix > 0.5f && iy > 0.5f) {
                                log += std::wstring(L"  FAIL ") + ctx + L": hits " + HitName(g.hits[i].second);
                                log += std::wstring(L" and ") + HitName(g.hits[j].second) + L" overlap\n";
                                ok = false;
                            }
                        }
                    }
                    if (overflow != before) {
                        log += std::wstring(L"  FAIL ") + ctx + L": text does not fit\n" + textLog;
                        textLog.clear();
                        ok = false;
                    }
                }
            }
        }
    }
    gfx::SetTextAudit(nullptr, nullptr);
    g_lang.store(savedLang);
    wchar_t line[128];
    swprintf_s(line, L"  %s main window: %d layouts (EN+TR, 5 pages, default+minimum size), 0 overlaps required\n",
               ok ? L"ok  " : L"FAIL", layouts);
    log += line;
    MainWindow_Destroy();
    return ok && !g.hwnd;
}
