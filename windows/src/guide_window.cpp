#include "guide_window.h"
#include "app.h"
#include "config.h"
#include "gfx.h"
#include "icons.h"
#include "localization.h"
#include "theme.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.Guide";
constexpr float kW = 560.0f, kH = 430.0f;  // client size in DIPs
constexpr float kTitleH = 46.0f;
constexpr float kPad = 22.0f;
constexpr float kBodyX = 48.0f, kBodyY = 210.0f, kBodyH = 66.0f;
constexpr float kChipY = 290.0f, kChipH = 32.0f;
constexpr float kDotsY = 344.0f;
constexpr float kFooterH = 64.0f;
constexpr uint32_t kOnMint = 0x0B1F17;

struct Card {
    Icon icon;
    S title;
    S body;
    int keys[2];  // HotkeyId, -1 = none
};
constexpr Card kCards[] = {
    { Icon::Camera,   S::Guide1Title, S::Guide1Body, { static_cast<int>(HotkeyId::Capture), -1 } },
    { Icon::Pen,      S::Guide2Title, S::Guide2Body, { -1, -1 } },
    { Icon::Ocr,      S::Guide3Title, S::Guide3Body, { static_cast<int>(HotkeyId::OcrQuick), static_cast<int>(HotkeyId::OcrEditor) } },
    { Icon::Video,    S::Guide4Title, S::Guide4Body, { static_cast<int>(HotkeyId::Record), -1 } },
    { Icon::Keyboard, S::Guide5Title, S::Guide5Body, { static_cast<int>(HotkeyId::Pin), static_cast<int>(HotkeyId::ColorPicker) } },
};
constexpr int kCardCount = static_cast<int>(std::size(kCards));
constexpr S kKeyLabels[kHotkeyCount] = { S::Screenshot, S::ScreenVideo, S::PinToScreen, S::ColorPicker, S::OcrQuick, S::OcrEditor };

enum Hit : int { HNone = 0, HClose, HSkip, HBack, HNext, HDot0 };

struct State {
    HWND hwnd = nullptr;
    float s = 1.0f;
    int card = 0;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> fTitle, fHead, fBody, fBtn, fChip, fKey;
    std::vector<std::pair<D2D1_RECT_F, int>> hits;
    int hover = HNone, pressed = HNone;
    bool tracking = false;
    int* fitFail = nullptr;      // --selftest: wrapped body / chip row overflow counter
    std::wstring* fitLog = nullptr;
};
State g;

float Px(float dip) { return dip * g.s; }
int ClientW() { return static_cast<int>(std::lround(Px(kW))); }
int ClientH() { return static_cast<int>(std::lround(Px(kH))); }

ID2D1SolidColorBrush* B(uint32_t rgb, float a = 1.0f) {
    g.brush->SetColor(gfx::C(rgb, a));
    return g.brush.Get();
}

void Invalidate() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void Finish() {
    if (g.hwnd) DestroyWindow(g.hwnd);
}

void Go(int card) {
    g.card = std::clamp(card, 0, kCardCount - 1);
    Invalidate();
}

void Run(int id) {
    switch (id) {
    case HClose:
    case HSkip: Finish(); break;
    case HBack: Go(g.card - 1); break;
    case HNext:
        if (g.card == kCardCount - 1) Finish();
        else Go(g.card + 1);
        break;
    default:
        if (id >= HDot0 && id < HDot0 + kCardCount) Go(id - HDot0);
        break;
    }
}

void EnsureResources() {
    g.fTitle = gfx::Font(Px(14.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g.fHead = gfx::Font(Px(21.0f), DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fBody = gfx::Font(Px(14.0f), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (g.fBody) {
        g.fBody->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        g.fBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    g.fBtn = gfx::Font(Px(13.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fChip = gfx::Font(Px(12.5f), DWRITE_FONT_WEIGHT_NORMAL);
    g.fKey = gfx::Font(Px(12.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
}

bool CreateDevice() {
    if (g.rt) return true;
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        gfx::kTargetType, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(
        g.hwnd, D2D1::SizeU(static_cast<UINT32>(rc.right), static_cast<UINT32>(rc.bottom)));
    if (FAILED(gfx::D2D()->CreateHwndRenderTarget(props, hp, &g.rt))) return false;
    g.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(g.rt->CreateSolidColorBrush(gfx::C(theme::Text), &g.brush))) {
        g.rt.Reset();
        return false;
    }
    return true;
}

void Fail(const std::wstring& what) {
    if (!g.fitFail) return;
    ++*g.fitFail;
    if (g.fitLog) *g.fitLog += L"      overflow: " + what + L"\n";
}

// Wrapped body text must fit its box (gfx's audit only covers single-line text).
void CheckBodyFits(const std::wstring& text, float width, float height) {
    if (!g.fitFail || !g.fBody) return;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(gfx::DW()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), g.fBody.Get(), width, 10000.0f, &layout)))
        return;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    if (m.height > height + 0.5f) Fail(L"guide body \"" + text + L"\"");
}

std::wstring KeyText(int id) {
    const Hotkey& hk = Cfg().hotkeys[id];
    return hk.Valid() ? Hotkey_ToString(hk) : std::wstring(T(S::KeyNone));
}

// [label  (keycap)] chips, centred in one row.
void DrawChips(const Card& c, float W) {
    struct Chip { std::wstring label, key; float lw, kw; };
    std::vector<Chip> chips;
    for (int id : c.keys) {
        if (id < 0) continue;
        Chip ch{ T(kKeyLabels[id]), KeyText(id), 0.0f, 0.0f };
        ch.lw = gfx::TextWidth(g.fChip.Get(), ch.label);
        ch.kw = gfx::TextWidth(g.fKey.Get(), ch.key) + Px(16.0f);
        chips.push_back(std::move(ch));
    }
    if (chips.empty()) return;
    const float gap = Px(10.0f), inner = Px(8.0f);
    float total = 0.0f;
    for (const Chip& ch : chips) total += Px(12.0f) + ch.lw + inner + ch.kw + Px(4.0f);
    total += gap * static_cast<float>(chips.size() - 1);
    if (total > W - Px(2.0f * kPad)) Fail(L"guide shortcut chips");
    float x = (W - total) * 0.5f;
    const float y0 = Px(kChipY), y1 = Px(kChipY + kChipH);
    for (const Chip& ch : chips) {
        const float w = Px(12.0f) + ch.lw + inner + ch.kw + Px(4.0f);
        const D2D1_RECT_F r = gfx::R(x, y0, x + w, y1);
        gfx::FillRound(g.rt.Get(), r, Px(8.0f), B(theme::Surface));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), Px(7.5f), B(theme::Border), 1.0f);
        gfx::Text(g.rt.Get(), g.fChip.Get(), ch.label, gfx::R(x + Px(12.0f), y0, x + Px(12.0f) + ch.lw + 1.0f, y1), B(theme::TextDim));
        const float kx = x + Px(12.0f) + ch.lw + inner;
        const D2D1_RECT_F k = gfx::R(kx, y0 + Px(4.0f), kx + ch.kw, y1 - Px(4.0f));
        gfx::FillRound(g.rt.Get(), k, Px(5.0f), B(theme::Keycap));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(k, -0.5f), Px(4.5f), B(theme::KeycapEdge), 1.0f);
        gfx::Text(g.rt.Get(), g.fKey.Get(), ch.key, k, B(theme::Text));
        x += w + gap;
    }
}

void Button(const D2D1_RECT_F& r, int id, S label, bool primary) {
    const bool hot = g.hover == id, down = hot && g.pressed == id;
    if (primary) {
        gfx::FillRound(g.rt.Get(), r, Px(8.0f), B(theme::Mint, hot ? (down ? 0.78f : 0.88f) : 1.0f));
        gfx::Text(g.rt.Get(), g.fBtn.Get(), T(label), r, B(kOnMint));
    } else {
        gfx::FillRound(g.rt.Get(), r, Px(8.0f), B(down ? theme::Keycap : (hot ? theme::SurfaceHi : theme::Surface)));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), Px(7.5f), B(hot ? theme::KeycapEdge : theme::Border), 1.0f);
        gfx::Text(g.rt.Get(), g.fBtn.Get(), T(label), r, B(hot ? theme::Text : theme::TextDim));
    }
    g.hits.emplace_back(r, id);
}

void Paint() {
    if (!CreateDevice()) return;
    g.hits.clear();
    const float W = Px(kW), H = Px(kH);
    const Card& c = kCards[g.card];
    g.rt->BeginDraw();
    g.rt->Clear(gfx::C(theme::Bg));

    // Title bar: [info] Guide ............ [×]
    const float ic = Px(10.0f), cy = Px(kTitleH * 0.5f + 2.0f);
    DrawIcon(g.rt.Get(), Icon::Info, gfx::R(Px(kPad), cy - ic, Px(kPad) + ic * 2.0f, cy + ic), B(theme::Accent), Px(1.6f));
    gfx::Text(g.rt.Get(), g.fTitle.Get(), T(S::TrayGuide), gfx::R(Px(kPad + 32.0f), cy - Px(14.0f), W - Px(60.0f), cy + Px(14.0f)), B(theme::Text));
    const D2D1_RECT_F close = gfx::R(W - Px(46.0f), 0.0f, W, Px(kTitleH));
    if (g.hover == HClose) g.rt->FillRectangle(close, B(theme::CloseHover));
    const float ccx = (close.left + close.right) * 0.5f, ccy = (close.top + close.bottom) * 0.5f, cs = Px(8.0f);
    DrawIcon(g.rt.Get(), Icon::Close, gfx::R(ccx - cs, ccy - cs, ccx + cs, ccy + cs), B(g.hover == HClose ? 0xFFFFFF : theme::IconDim), Px(1.5f));
    g.hits.emplace_back(close, HClose);

    // Hero: soft coral disc with the card's icon.
    const float hx = W * 0.5f, hy = Px(116.0f), hr = Px(42.0f);
    g.rt->FillEllipse(D2D1::Ellipse(gfx::P(hx, hy), hr, hr), B(theme::Accent, 0.14f));
    g.rt->DrawEllipse(D2D1::Ellipse(gfx::P(hx, hy), hr, hr), B(theme::Accent, 0.35f), 1.0f);
    const float is = Px(20.0f);
    DrawIcon(g.rt.Get(), c.icon, gfx::R(hx - is, hy - is, hx + is, hy + is), B(theme::AccentHi), Px(2.0f));

    gfx::Text(g.rt.Get(), g.fHead.Get(), T(c.title), gfx::R(Px(kPad), Px(170.0f), W - Px(kPad), Px(202.0f)), B(theme::Text));
    const std::wstring body = T(c.body);
    const D2D1_RECT_F bodyR = gfx::R(Px(kBodyX), Px(kBodyY), W - Px(kBodyX), Px(kBodyY + kBodyH));
    CheckBodyFits(body, bodyR.right - bodyR.left, bodyR.bottom - bodyR.top);
    gfx::Text(g.rt.Get(), g.fBody.Get(), body, bodyR, B(theme::TextDim));

    DrawChips(c, W);

    // Progress dots (clickable).
    const float dr = Px(4.0f), dgap = Px(18.0f), dy = Px(kDotsY);
    const float dx0 = W * 0.5f - dgap * static_cast<float>(kCardCount - 1) * 0.5f;
    for (int i = 0; i < kCardCount; ++i) {
        const float x = dx0 + dgap * static_cast<float>(i);
        const bool on = i == g.card;
        if (on) gfx::FillRound(g.rt.Get(), gfx::R(x - Px(9.0f), dy - dr, x + Px(9.0f), dy + dr), dr, B(theme::Accent));
        else g.rt->FillEllipse(D2D1::Ellipse(gfx::P(x, dy), dr, dr), B(g.hover == HDot0 + i ? theme::TextDim : theme::KeycapEdge));
        g.hits.emplace_back(gfx::R(x - Px(8.0f), dy - Px(8.0f), x + Px(8.0f), dy + Px(8.0f)), HDot0 + i);
    }

    // Footer: Skip on the left, Back + Next/Done on the right.
    const bool last = g.card == kCardCount - 1;
    const float bh = Px(36.0f), by = H - Px(kFooterH) + (Px(kFooterH) - bh) * 0.5f;
    const S nextLabel = last ? S::GuideDone : S::GuideNext;
    const float nw = std::max(Px(96.0f), gfx::TextWidth(g.fBtn.Get(), T(nextLabel)) + Px(36.0f));
    const D2D1_RECT_F next = gfx::R(W - Px(kPad) - nw, by, W - Px(kPad), by + bh);
    Button(next, HNext, nextLabel, true);
    if (g.card > 0) {
        const float bw = std::max(Px(80.0f), gfx::TextWidth(g.fBtn.Get(), T(S::GuideBack)) + Px(32.0f));
        Button(gfx::R(next.left - Px(10.0f) - bw, by, next.left - Px(10.0f), by + bh), HBack, S::GuideBack, false);
    }
    if (!last) {
        const float sw = gfx::TextWidth(g.fBtn.Get(), T(S::GuideSkip)) + Px(28.0f);
        const D2D1_RECT_F skip = gfx::R(Px(kPad) - Px(8.0f), by, Px(kPad) - Px(8.0f) + sw, by + bh);
        gfx::Text(g.rt.Get(), g.fBtn.Get(), T(S::GuideSkip), skip, B(g.hover == HSkip ? theme::Accent : theme::TextMuted));
        g.hits.emplace_back(skip, HSkip);
    }

    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        g.brush.Reset();
        g.rt.Reset();
    }
}

int HitAt(POINT p) {
    for (auto& h : g.hits)
        if (gfx::Contains(h.first, static_cast<float>(p.x), static_cast<float>(p.y))) return h.second;
    return HNone;
}

void SetHover(int id) {
    if (g.hover == id) return;
    g.hover = id;
    Invalidate();
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam) return 0;  // whole window is client area; DWM keeps shadow and rounded corners
        break;

    case WM_NCACTIVATE:
        return DefWindowProcW(hwnd, msg, wParam, -1);

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);
        if (HitAt(pt) != HNone) return HTCLIENT;
        if (pt.y < static_cast<LONG>(Px(kTitleH))) return HTCAPTION;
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
        SetHover(HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }));
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        SetHover(HNone);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, g.hover != HNone ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
        g.pressed = HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        if (g.pressed != HNone) SetCapture(hwnd);
        Invalidate();
        return 0;
    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) ReleaseCapture();
        const int id = HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        const int was = g.pressed;
        g.pressed = HNone;
        Invalidate();
        if (id != HNone && id == was) Run(id);  // may destroy the window
        return 0;
    }

    case WM_KEYDOWN:
        switch (wParam) {
        case VK_ESCAPE: Finish(); break;
        case VK_RIGHT:
        case VK_RETURN:
        case VK_SPACE: Run(HNext); break;
        case VK_LEFT:
        case VK_BACK: Run(HBack); break;
        default: break;
        }
        return 0;

    case WM_SIZE:
        if (g.rt) g.rt->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        Invalidate();
        return 0;

    case WM_DPICHANGED: {
        g.s = static_cast<float>(HIWORD(wParam)) / 96.0f;
        EnsureResources();
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r->left, r->top, ClientW(), ClientH(), SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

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
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g.brush.Reset();
        g.rt.Reset();
        g.fTitle.Reset();
        g.fHead.Reset();
        g.fBody.Reset();
        g.fBtn.Reset();
        g.fChip.Reset();
        g.fKey.Reset();
        g.hits.clear();
        g.hits.shrink_to_fit();
        g.hover = g.pressed = HNone;
        g.tracking = false;
        g.hwnd = nullptr;
        App_TrimMemory();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool RegisterOnce() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = App_Instance();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = App_Icon(true);
    wc.hIconSm = App_Icon(false);
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

} // namespace

void Guide_Show() {
    if (g.hwnd) {
        Go(0);
        App_ForceForeground(g.hwnd);
        return;
    }
    if (!RegisterOnce()) return;

    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    g.s = static_cast<float>(dx) / 96.0f;
    g.card = 0;

    const int w = ClientW(), h = ClientH();
    const RECT& work = mi.rcWork;
    const int x = work.left + std::max(0L, ((work.right - work.left) - w) / 2);
    const int y = work.top + std::max(0L, ((work.bottom - work.top) - h) / 2);

    g.hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClass, T(S::TrayGuide), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             x, y, w, h, nullptr, nullptr, App_Instance(), nullptr);
    if (!g.hwnd) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(g.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    COLORREF border = RGB((theme::Border >> 16) & 0xFF, (theme::Border >> 8) & 0xFF, theme::Border & 0xFF);
    DwmSetWindowAttribute(g.hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    EnsureResources();

    // Windows may have resized us for DPI during creation: restore the exact client size.
    SetWindowPos(g.hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (!App_Headless()) ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    App_ForceForeground(g.hwnd);
}

bool Guide_IsOpen() { return g.hwnd != nullptr; }

void Guide_Close() {
    if (g.hwnd) DestroyWindow(g.hwnd);
}

void Guide_Refresh() {
    if (!g.hwnd) return;
    SetWindowTextW(g.hwnd, T(S::TrayGuide));
    Invalidate();
}

bool Guide_SelfTest(std::wstring& log) {
    bool ok = true;
    auto check = [&](bool pass, const wchar_t* text) {
        log += pass ? L"  ok   " : L"  FAIL ";
        log += text;
        log += L"\n";
        ok &= pass;
    };
    Guide_Show();
    check(g.hwnd && !IsWindowVisible(g.hwnd), L"guide created hidden");
    if (!g.hwnd) return false;

    int overflow = 0;
    std::wstring overflowLog;
    g.fitFail = &overflow;
    g.fitLog = &overflowLog;
    gfx::SetTextAudit(&overflow, &overflowLog);
    const Lang saved = g_lang.load();
    for (Lang l : { Lang::EN, Lang::TR }) {
        g_lang.store(l);
        Guide_Refresh();
        for (int i = 0; i < kCardCount; ++i) {
            g.card = i;
            Paint();
        }
    }
    g_lang.store(saved);
    gfx::SetTextAudit(nullptr, nullptr);
    g.fitFail = nullptr;
    g.fitLog = nullptr;
    check(overflow == 0, L"guide: 5 cards painted EN + TR, titles/body/chips/buttons fit");
    log += overflowLog;

    g.card = 0;
    Run(HBack);
    const bool clampLow = g.card == 0;
    for (int i = 0; i < kCardCount - 1; ++i) Run(HNext);
    const bool atLast = g.card == kCardCount - 1 && g.hwnd != nullptr;
    Run(HNext);  // Done closes
    check(clampLow && atLast && !g.hwnd, L"guide Back/Next steps 1..5, Done closes");
    Guide_Close();
    return ok;
}
