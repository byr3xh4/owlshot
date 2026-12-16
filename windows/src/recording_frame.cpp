#include "recording_frame.h"
#include "app.h"
#include "theme.h"

namespace {

constexpr wchar_t kClass[] = L"Owlshot.RecFrame";
constexpr int kThickness = 2;

HWND g_strips[4] = {};

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DPICHANGED:
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        HBRUSH br = CreateSolidBrush(RGB((theme::Accent >> 16) & 0xFF, (theme::Accent >> 8) & 0xFF, theme::Accent & 0xFF));
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, br);
        DeleteObject(br);
        EndPaint(hwnd, &ps);
        return 0;
    }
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

void RecFrame_Show(RECT region) {
    RecFrame_Hide();
    if (!RegisterOnce()) return;
    const int t = kThickness;
    // Outer rectangle = region inflated by 2px; each strip lies entirely outside the region.
    const RECT strips[4] = {
        { region.left - t, region.top - t, region.right + t, region.top },        // top
        { region.left - t, region.bottom, region.right + t, region.bottom + t },  // bottom
        { region.left - t, region.top, region.left, region.bottom },              // left
        { region.right, region.top, region.right + t, region.bottom },            // right
    };
    for (int i = 0; i < 4; ++i) {
        const RECT& s = strips[i];
        HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 kClass, L"", WS_POPUP, s.left, s.top, s.right - s.left, s.bottom - s.top,
                                 nullptr, nullptr, App_Instance(), nullptr);
        if (!h) continue;
        SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA);
        SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE);
        SetWindowPos(h, HWND_TOPMOST, s.left, s.top, s.right - s.left, s.bottom - s.top, SWP_NOACTIVATE | (App_Headless() ? 0u : SWP_SHOWWINDOW));
        g_strips[i] = h;
    }
}

void RecFrame_Hide() {
    for (HWND& h : g_strips) {
        if (h) DestroyWindow(h);
        h = nullptr;
    }
}
