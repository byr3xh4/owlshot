#include "recording_bar.h"
#include "app.h"
#include "gfx.h"
#include "icons.h"
#include "recorder.h"
#include "theme.h"

#include <windowsx.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.RecBar";
constexpr UINT_PTR kTimerTick = 1;
constexpr UINT kTickMs = 50;
constexpr uint32_t kBg = 0x18191C;
constexpr uint32_t kBorder = 0x2A2C32;
constexpr uint32_t kHot = 0x26282E;
constexpr uint32_t kStop = 0xFF4757;

enum Btn : int { BNone = 0, BPause, BMic, BStop };

struct State {
    HWND hwnd = nullptr;
    HDC mem = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ old = nullptr;
    ComPtr<ID2D1DCRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> br;
    ComPtr<IDWriteTextFormat> font;
    float s = 1.0f;
    int w = 0, h = 0;
    D2D1_RECT_F pauseR{}, micR{}, stopR{};
    int hover = BNone;
    bool tracking = false;
};
State b;

ID2D1SolidColorBrush* B(uint32_t rgb, float a = 1.0f) {
    b.br->SetColor(gfx::C(rgb, a));
    return b.br.Get();
}

void FreeSurface() {
    b.br.Reset();
    b.rt.Reset();
    b.font.Reset();
    if (b.mem) {
        if (b.old) SelectObject(b.mem, b.old);
        DeleteDC(b.mem);
    }
    if (b.dib) DeleteObject(b.dib);
    b.mem = nullptr;
    b.dib = nullptr;
    b.old = nullptr;
}

bool CreateSurface() {
    const float s = b.s;
    const float pad = 6.0f * s, dot = 30.0f * s, btn = 30.0f * s, gap = 4.0f * s, sep = 13.0f * s;
    b.font = gfx::Font(13.5f * s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    if (!b.font) return false;
    const float timeW = gfx::TextWidth(b.font.Get(), L"00:00") + 6.0f * s;
    b.w = static_cast<int>(std::ceil(pad + dot + timeW + sep + btn + gap + btn + gap + btn + pad));
    b.h = static_cast<int>(std::ceil(42.0f * s));
    const float by = (static_cast<float>(b.h) - btn) * 0.5f;
    float x = pad + dot + timeW + sep;
    b.pauseR = gfx::R(x, by, x + btn, by + btn);
    x += btn + gap;
    b.micR = gfx::R(x, by, x + btn, by + btn);
    x += btn + gap;
    b.stopR = gfx::R(x, by, x + btn, by + btn);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = b.w;
    bi.bmiHeader.biHeight = -b.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    b.mem = CreateCompatibleDC(nullptr);
    if (!b.mem) return false;
    void* bits = nullptr;
    b.dib = CreateDIBSection(b.mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b.dib) return false;
    b.old = SelectObject(b.mem, b.dib);

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        gfx::kTargetType, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (FAILED(gfx::D2D()->CreateDCRenderTarget(&props, &b.rt))) return false;
    RECT rc{ 0, 0, b.w, b.h };
    if (FAILED(b.rt->BindDC(b.mem, &rc))) return false;
    b.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return SUCCEEDED(b.rt->CreateSolidColorBrush(gfx::C(kBg), &b.br));
}

void Render(const POINT* pos) {
    if (!b.rt) return;
    const float s = b.s;
    const float W = static_cast<float>(b.w), H = static_cast<float>(b.h);
    b.rt->BeginDraw();
    b.rt->Clear(D2D1::ColorF(0, 0.0f));
    const D2D1_RECT_F pill = gfx::R(0.5f, 0.5f, W - 0.5f, H - 0.5f);
    gfx::FillRound(b.rt.Get(), pill, H * 0.5f, B(kBg, 0.98f));
    gfx::StrokeRound(b.rt.Get(), pill, H * 0.5f - 0.5f, B(kBorder), 1.0f);

    // Pulsing coral dot with an expanding halo (1.2 s period); steady and dimmed while paused.
    const int64_t ms = Recorder_ElapsedMs();
    const bool paused = Recorder_IsPaused();
    const float phase = static_cast<float>(GetTickCount64() % 1200) / 1200.0f;
    const D2D1_POINT_2F c = gfx::P(6.0f * s + 15.0f * s, H * 0.5f);
    const float rad = 5.0f * s;
    if (paused) {
        b.rt->FillEllipse(D2D1::Ellipse(c, rad, rad), B(theme::Accent, 0.45f));
    } else {
        b.rt->FillEllipse(D2D1::Ellipse(c, rad + 6.0f * s * phase, rad + 6.0f * s * phase), B(theme::Accent, 0.35f * (1.0f - phase)));
        b.rt->FillEllipse(D2D1::Ellipse(c, rad, rad), B(theme::Accent, 0.70f + 0.30f * std::cos(phase * 6.2831853f)));
    }

    wchar_t t[16];
    const int64_t sec = ms / 1000;
    if (sec >= 3600) swprintf_s(t, L"%lld:%02lld:%02lld", sec / 3600, (sec / 60) % 60, sec % 60);
    else swprintf_s(t, L"%02lld:%02lld", sec / 60, sec % 60);
    gfx::Text(b.rt.Get(), b.font.Get(), t, gfx::R(6.0f * s + 30.0f * s, 0, b.micR.left - 8.0f * s, H), B(paused ? theme::TextDim : theme::Text));

    const float lx = b.pauseR.left - 6.5f * s;
    b.rt->DrawLine(gfx::P(lx, H * 0.28f), gfx::P(lx, H * 0.72f), B(kBorder), 1.0f);

    // Pause / resume: two bars while recording, a play triangle while paused.
    {
        const bool hot = b.hover == BPause;
        if (hot) gfx::FillRound(b.rt.Get(), b.pauseR, 8.0f * s, B(kHot));
        const float px = (b.pauseR.left + b.pauseR.right) * 0.5f, py = (b.pauseR.top + b.pauseR.bottom) * 0.5f;
        const uint32_t col = paused ? theme::Accent : (hot ? theme::AccentHi : theme::IconFg);
        if (paused) {
            ComPtr<ID2D1PathGeometry> tri;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(gfx::D2D()->CreatePathGeometry(&tri)) && SUCCEEDED(tri->Open(&sink))) {
                sink->BeginFigure(gfx::P(px - 4.0f * s, py - 6.0f * s), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(gfx::P(px + 6.0f * s, py));
                sink->AddLine(gfx::P(px - 4.0f * s, py + 6.0f * s));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                b.rt->FillGeometry(tri.Get(), B(col));
            }
        } else {
            const float bw = 3.0f * s, bh = 12.0f * s, gapX = 2.5f * s;
            gfx::FillRound(b.rt.Get(), gfx::R(px - gapX - bw, py - bh * 0.5f, px - gapX, py + bh * 0.5f), 1.0f * s, B(col));
            gfx::FillRound(b.rt.Get(), gfx::R(px + gapX, py - bh * 0.5f, px + gapX + bw, py + bh * 0.5f), 1.0f * s, B(col));
        }
    }

    // Microphone toggle.
    const bool micOk = Recorder_MicAvailable();
    const bool muted = !micOk || Recorder_MicMuted();
    if (b.hover == BMic && micOk) gfx::FillRound(b.rt.Get(), b.micR, 8.0f * s, B(kHot));
    const float is = 9.0f * s;
    const float mx = (b.micR.left + b.micR.right) * 0.5f, my = (b.micR.top + b.micR.bottom) * 0.5f;
    const uint32_t micCol = !micOk ? theme::TextMuted : (muted ? theme::Accent : (b.hover == BMic ? theme::AccentHi : theme::IconFg));
    DrawIcon(b.rt.Get(), Icon::Mic, gfx::R(mx - is, my - is, mx + is, my + is), B(micCol), 1.5f * s);
    if (muted)
        b.rt->DrawLine(gfx::P(mx - is * 0.85f, my - is * 0.85f), gfx::P(mx + is * 0.85f, my + is * 0.85f), B(micCol), 1.6f * s,
                       gfx::RoundStroke());

    // Stop & finish.
    gfx::FillRound(b.rt.Get(), b.stopR, 8.0f * s, B(kStop, b.hover == BStop ? 0.30f : 0.16f));
    const float q = 5.0f * s;
    const float sx = (b.stopR.left + b.stopR.right) * 0.5f, sy = (b.stopR.top + b.stopR.bottom) * 0.5f;
    gfx::FillRound(b.rt.Get(), gfx::R(sx - q, sy - q, sx + q, sy + q), 2.0f * s, B(kStop));

    if (b.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        FreeSurface();
        if (CreateSurface()) Render(pos);
        return;
    }
    GdiFlush();
    POINT src{ 0, 0 };
    SIZE size{ b.w, b.h };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(b.hwnd, nullptr, const_cast<POINT*>(pos), &size, b.mem, &src, 0, &bf, ULW_ALPHA);
}

int BtnAt(POINT client) {
    const float x = static_cast<float>(client.x), y = static_cast<float>(client.y);
    if (gfx::Contains(b.pauseR, x, y)) return BPause;
    if (gfx::Contains(b.micR, x, y)) return BMic;
    if (gfx::Contains(b.stopR, x, y)) return BStop;
    return BNone;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST: {
        POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &p);
        return BtnAt(p) ? HTCLIENT : HTCAPTION;  // drag anywhere but the buttons
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!b.tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            b.tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const int hv = BtnAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        if (hv != b.hover) {
            b.hover = hv;
            Render(nullptr);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
    case WM_NCMOUSEMOVE:
        b.tracking = msg == WM_NCMOUSEMOVE && b.tracking;
        if (b.hover != BNone) {
            b.hover = BNone;
            Render(nullptr);
        }
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, LOWORD(lParam) == HTCLIENT ? IDC_HAND : IDC_SIZEALL));
        return TRUE;
    case WM_LBUTTONUP: {
        const int id = BtnAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        if (id == BPause) {
            Recorder_SetPaused(!Recorder_IsPaused());
            Render(nullptr);
        } else if (id == BMic && Recorder_MicAvailable()) {
            Recorder_SetMicMuted(!Recorder_MicMuted());
            Render(nullptr);
        } else if (id == BStop) {
            App_Post(AppCmd::Record);  // same toggle as the hotkey: stops the recording
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerTick) Render(nullptr);
        return 0;
    case WM_DPICHANGED:
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerTick);
        FreeSurface();
        b.hwnd = nullptr;
        b.hover = BNone;
        b.tracking = false;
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
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

} // namespace

void RecBar_Show(RECT region) {
    RecBar_Hide();
    if (!RegisterOnce()) return;
    POINT c{ (region.left + region.right) / 2, (region.top + region.bottom) / 2 };
    HMONITOR mon = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    b.s = SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) ? static_cast<float>(dx) / 96.0f : 1.0f;

    b.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kClass, L"Owlshot Recording",
                             WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, App_Instance(), nullptr);
    if (!b.hwnd) return;
    if (!CreateSurface()) {
        DestroyWindow(b.hwnd);
        return;
    }
    SetWindowDisplayAffinity(b.hwnd, WDA_EXCLUDEFROMCAPTURE);  // never appears in the video (or screenshots)

    // Outside the recorded area: below it, else above it, else inside its top edge (full-monitor recordings).
    const RECT& m = mi.rcMonitor;
    const int margin = static_cast<int>(std::lround(12.0f * b.s));
    POINT pos{ c.x - b.w / 2, region.bottom + margin };
    if (pos.y + b.h > m.bottom - margin) pos.y = region.top - margin - b.h;
    if (pos.y < m.top + margin) pos.y = region.top + margin;
    pos.x = std::max<LONG>(m.left + margin, std::min<LONG>(pos.x, m.right - margin - b.w));

    Render(&pos);
    SetWindowPos(b.hwnd, HWND_TOPMOST, pos.x, pos.y, b.w, b.h, SWP_NOACTIVATE | (App_Headless() ? 0u : SWP_SHOWWINDOW));
    SetTimer(b.hwnd, kTimerTick, kTickMs, nullptr);
}

bool RecBar_IsOpen() { return b.hwnd != nullptr; }

void RecBar_Hide() {
    if (b.hwnd) DestroyWindow(b.hwnd);
}

void RecBar_Refresh() {
    if (b.hwnd) Render(nullptr);
}
