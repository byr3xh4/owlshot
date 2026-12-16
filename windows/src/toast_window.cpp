#include "toast_window.h"
#include "app.h"
#include "gfx.h"
#include "localization.h"
#include "theme.h"

#include <shellscalingapi.h>
#include <cmath>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.Toast";
constexpr UINT_PTR kTimerHold = 1;
constexpr UINT_PTR kTimerFade = 2;
constexpr UINT kHoldMs = 1700;
constexpr UINT kFadeTickMs = 15;
constexpr int kFadeStep = 26;

struct State {
    HWND hwnd = nullptr;
    HDC mem = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ old = nullptr;
    int w = 0, h = 0;
    POINT pos{};
    int alpha = 255;
};
State t;

void FreeSurface() {
    if (t.mem) {
        if (t.old) SelectObject(t.mem, t.old);
        DeleteDC(t.mem);
    }
    if (t.dib) DeleteObject(t.dib);
    t.mem = nullptr;
    t.dib = nullptr;
    t.old = nullptr;
}

void Present() {
    POINT src{ 0, 0 };
    SIZE size{ t.w, t.h };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, static_cast<BYTE>(t.alpha), AC_SRC_ALPHA };
    UpdateLayeredWindow(t.hwnd, nullptr, &t.pos, &size, t.mem, &src, 0, &bf, ULW_ALPHA);
}

// Draws the toast once into a premultiplied 32-bit DIB; fading only changes the blend constant.
bool Render(const std::wstring& text, uint32_t rgb, float s) {
    ComPtr<IDWriteTextFormat> font = gfx::Font(13.5f * s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    if (!font) return false;
    const float sw = 16.0f * s, padL = 14.0f * s, padR = 18.0f * s, gap = 10.0f * s;
    const int w = static_cast<int>(std::ceil(padL + sw + gap + gfx::TextWidth(font.Get(), text) + padR));
    const int h = static_cast<int>(std::ceil(44.0f * s));

    FreeSurface();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    t.mem = CreateCompatibleDC(nullptr);
    if (!t.mem) return false;
    void* bits = nullptr;
    t.dib = CreateDIBSection(t.mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!t.dib) return false;
    t.old = SelectObject(t.mem, t.dib);

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        gfx::kTargetType, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1DCRenderTarget> rt;
    if (FAILED(gfx::D2D()->CreateDCRenderTarget(&props, &rt))) return false;
    RECT rc{ 0, 0, w, h };
    if (FAILED(rt->BindDC(t.mem, &rc))) return false;
    ComPtr<ID2D1SolidColorBrush> br;
    if (FAILED(rt->CreateSolidColorBrush(gfx::C(theme::Surface), &br))) return false;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0.0f));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    const D2D1_RECT_F box = gfx::R(0.5f, 0.5f, static_cast<float>(w) - 0.5f, static_cast<float>(h) - 0.5f);
    const float rad = 10.0f * s;
    br->SetColor(gfx::C(theme::Surface, 0.97f));
    gfx::FillRound(rt.Get(), box, rad, br.Get());
    br->SetColor(gfx::C(0x2A2C32));
    gfx::StrokeRound(rt.Get(), box, rad, br.Get(), 1.0f);

    const float sy = (static_cast<float>(h) - sw) * 0.5f;
    const D2D1_RECT_F swatch = gfx::R(padL, sy, padL + sw, sy + sw);
    br->SetColor(gfx::C(rgb));
    gfx::FillRound(rt.Get(), swatch, 4.0f * s, br.Get());
    br->SetColor(gfx::C(0xFFFFFF, 0.25f));
    gfx::StrokeRound(rt.Get(), swatch, 4.0f * s, br.Get(), 1.0f);

    br->SetColor(gfx::C(theme::Text));
    gfx::Text(rt.Get(), font.Get(), text, gfx::R(padL + sw + gap, 0, static_cast<float>(w), static_cast<float>(h)), br.Get());
    if (FAILED(rt->EndDraw())) return false;
    GdiFlush();
    t.w = w;
    t.h = h;
    return true;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DPICHANGED:
        return 0;
    case WM_TIMER:
        if (wParam == kTimerHold) {
            KillTimer(hwnd, kTimerHold);
            SetTimer(hwnd, kTimerFade, kFadeTickMs, nullptr);
        } else if (wParam == kTimerFade) {
            t.alpha -= kFadeStep;
            if (t.alpha <= 0) DestroyWindow(hwnd);
            else Present();
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerHold);
        KillTimer(hwnd, kTimerFade);
        FreeSurface();
        t.hwnd = nullptr;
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
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

} // namespace

void Toast_ShowColor(const std::wstring& hex, uint32_t rgb) {
    Toast_ShowText(std::wstring(T(S::ToastHexCopied)) + L" " + hex, rgb);
}

void Toast_ShowText(const std::wstring& text, uint32_t rgb) {
    if (!RegisterOnce()) return;
    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    const float s = SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) ? static_cast<float>(dx) / 96.0f : 1.0f;

    if (!t.hwnd) {
        t.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                                 kClass, L"Owlshot", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, App_Instance(), nullptr);
        if (!t.hwnd) return;
    }
    if (!Render(text, rgb, s)) {
        DestroyWindow(t.hwnd);
        return;
    }
    const int margin = static_cast<int>(std::lround(20.0f * s));
    t.pos = POINT{ mi.rcWork.right - t.w - margin, mi.rcWork.bottom - t.h - margin };
    t.alpha = 255;
    Present();
    SetWindowPos(t.hwnd, HWND_TOPMOST, t.pos.x, t.pos.y, t.w, t.h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    KillTimer(t.hwnd, kTimerFade);
    SetTimer(t.hwnd, kTimerHold, kHoldMs, nullptr);
}

bool Toast_IsOpen() { return t.hwnd != nullptr; }

void Toast_Close() {
    if (t.hwnd) DestroyWindow(t.hwnd);
}
