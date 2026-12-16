#include "pin_window.h"
#include "app.h"
#include "config.h"
#include "gdiplus_inc.h"
#include "localization.h"
#include "theme.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.Pin";
constexpr int kMinSide = 24;
constexpr double kMaxZoom = 6.0;
constexpr BYTE kOpacity[] = { 255, 204, 153, 102 };  // 100 / 80 / 60 / 40 %
constexpr BYTE kMinAlpha = 40;
constexpr int kEdge = 2;           // outer frame band (px) around the image
constexpr float kEdgeStroke = 1.5f;  // crisp coral outline inside that band

enum MenuId : UINT { MCopy = 1, MSave, MClose, MOpacity0 = 100 };

struct Pin {
    Image img;
    HBITMAP dib = nullptr;
    int w = 0, h = 0;      // current on-screen size
    BYTE alpha = 255;
    int wheelAcc = 0;
};

std::vector<HWND> g_pins;

Pin* PinOf(HWND hwnd) { return reinterpret_cast<Pin*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)); }

HBITMAP MakeDib(const Image& img) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = img.w;
    bi.bmiHeader.biHeight = -img.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && bits) std::memcpy(bits, img.px.data(), img.px.size() * sizeof(uint32_t));
    return bmp;
}

// Proportional resize that keeps the image point under `anchor` (screen coords) fixed.
void ResizeTo(HWND hwnd, Pin* p, int newW, POINT anchor) {
    const double ar = static_cast<double>(p->img.w) / p->img.h;
    int minW = static_cast<int>(std::ceil(std::max<double>(kMinSide, kMinSide * ar)));
    minW = std::min(minW, p->img.w);
    const int maxW = static_cast<int>(p->img.w * kMaxZoom);
    newW = std::clamp(newW, minW, std::max(minW, maxW));
    const int newH = std::max(1, static_cast<int>(std::lround(newW / ar)));
    if (newW == p->w && newH == p->h) return;

    RECT wr;
    GetWindowRect(hwnd, &wr);
    const double fx = static_cast<double>(anchor.x - wr.left - kEdge) / std::max(1, p->w);
    const double fy = static_cast<double>(anchor.y - wr.top - kEdge) / std::max(1, p->h);
    const int nl = anchor.x - static_cast<int>(std::lround(fx * newW)) - kEdge;
    const int nt = anchor.y - static_cast<int>(std::lround(fy * newH)) - kEdge;
    p->w = newW;
    p->h = newH;
    SetWindowPos(hwnd, nullptr, nl, nt, newW + 2 * kEdge, newH + 2 * kEdge, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void SetOpacity(HWND hwnd, Pin* p, int a) {
    p->alpha = static_cast<BYTE>(std::clamp(a, static_cast<int>(kMinAlpha), 255));
    SetLayeredWindowAttributes(hwnd, 0, p->alpha, LWA_ALPHA);
}

void CopyPin(HWND hwnd, Pin* p) {
    if (Clipboard_SetImage(hwnd, p->img)) App_Toast(T(S::ToastCopiedTitle), T(S::ToastCopiedText));
    else App_Toast(T(S::OvCopy), T(S::ToastClipboardFailed));
}

void SavePin(Pin* p) {
    const std::wstring path = Image_NewCapturePath(Cfg().savePath);
    if (Image_SavePng(p->img, path)) App_Toast(T(S::ToastSavedTitle), path);
    else App_Toast(T(S::OvSave), T(S::ToastSaveFailed));
}

void ShowMenu(HWND hwnd, POINT pt) {
    Pin* p = PinOf(hwnd);
    if (!p) return;
    HMENU op = CreatePopupMenu();
    for (UINT i = 0; i < static_cast<UINT>(std::size(kOpacity)); ++i) {
        wchar_t buf[16];
        swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(kOpacity[i] * 100.0 / 255.0)));
        AppendMenuW(op, MF_STRING | (p->alpha == kOpacity[i] ? MF_CHECKED : 0u), MOpacity0 + i, buf);
    }
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, MCopy, (std::wstring(T(S::OvCopy)) + L"\tCtrl+C").c_str());
    AppendMenuW(m, MF_STRING, MSave, (std::wstring(T(S::OvSave)) + L"\tCtrl+S").c_str());
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(op), T(S::PinOpacity));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, MClose, (std::wstring(T(S::PinClose)) + L"\tEsc").c_str());

    SetForegroundWindow(hwnd);
    const UINT cmd = static_cast<UINT>(TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr));
    DestroyMenu(m);  // also destroys the submenu
    PostMessageW(hwnd, WM_NULL, 0, 0);

    if (cmd == MCopy) CopyPin(hwnd, p);
    else if (cmd == MSave) SavePin(p);
    else if (cmd == MClose) DestroyWindow(hwnd);
    else if (cmd >= MOpacity0 && cmd < MOpacity0 + std::size(kOpacity)) SetOpacity(hwnd, p, kOpacity[cmd - MOpacity0]);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTCAPTION;  // native, smooth drag-anywhere move

    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        return TRUE;

    case WM_NCLBUTTONDBLCLK:
        DestroyWindow(hwnd);
        return 0;

    case WM_NCRBUTTONDOWN:
        return 0;
    case WM_NCRBUTTONUP:
        ShowMenu(hwnd, POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        return 0;
    case WM_CONTEXTMENU: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (pt.x == -1 && pt.y == -1) {
            RECT wr;
            GetWindowRect(hwnd, &wr);
            pt = POINT{ wr.left + 8, wr.top + 8 };
        }
        ShowMenu(hwnd, pt);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        Pin* p = PinOf(hwnd);
        if (!p) return 0;
        p->wheelAcc += GET_WHEEL_DELTA_WPARAM(wParam);
        const int notches = p->wheelAcc / WHEEL_DELTA;
        if (notches == 0) return 0;
        p->wheelAcc -= notches * WHEEL_DELTA;
        if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
            SetOpacity(hwnd, p, p->alpha + notches * 13);
        } else {
            const int newW = static_cast<int>(std::lround(p->w * std::pow(1.1, notches)));
            ResizeTo(hwnd, p, newW == p->w ? p->w + (notches > 0 ? 1 : -1) : newW,
                     POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        }
        return 0;
    }

    case WM_KEYDOWN: {
        Pin* p = PinOf(hwnd);
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (p && ctrl && wParam == 'C') CopyPin(hwnd, p);
        else if (p && ctrl && wParam == 'S') SavePin(p);
        else if (p && ctrl && wParam == '0') {
            RECT wr;
            GetWindowRect(hwnd, &wr);
            ResizeTo(hwnd, p, p->img.w, POINT{ wr.left, wr.top });
        }
        return 0;
    }

    case WM_DPICHANGED:
        return 0;  // keep the snapshot at its own pixel size

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (Pin* p = PinOf(hwnd); p && p->dib) {
            HDC mem = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(mem, p->dib);
            if (p->w == p->img.w && p->h == p->img.h) {
                BitBlt(dc, kEdge, kEdge, p->w, p->h, mem, 0, 0, SRCCOPY);
            } else {
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
                StretchBlt(dc, kEdge, kEdge, p->w, p->h, mem, 0, 0, p->img.w, p->img.h, SRCCOPY);
            }
            SelectObject(mem, old);
            DeleteDC(mem);
            // Outer frame: dark band + anti-aliased 1.5px coral outline, never covering the image itself.
            const int W = p->w + 2 * kEdge, H = p->h + 2 * kEdge;
            Gdiplus::Graphics gr(dc);
            Gdiplus::SolidBrush band(Gdiplus::Color(255, (theme::Bg >> 16) & 0xFF, (theme::Bg >> 8) & 0xFF, theme::Bg & 0xFF));
            gr.FillRectangle(&band, 0, 0, W, kEdge);
            gr.FillRectangle(&band, 0, H - kEdge, W, kEdge);
            gr.FillRectangle(&band, 0, kEdge, kEdge, p->h);
            gr.FillRectangle(&band, W - kEdge, kEdge, kEdge, p->h);
            gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            Gdiplus::Pen pen(Gdiplus::Color(255, (theme::Accent >> 16) & 0xFF, (theme::Accent >> 8) & 0xFF, theme::Accent & 0xFF), kEdgeStroke);
            const float o = kEdgeStroke * 0.5f;
            gr.DrawRectangle(&pen, o, o, static_cast<float>(W) - kEdgeStroke, static_cast<float>(H) - kEdgeStroke);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCDESTROY: {
        std::unique_ptr<Pin> p(PinOf(hwnd));
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (p && p->dib) DeleteObject(p->dib);
        p.reset();
        g_pins.erase(std::remove(g_pins.begin(), g_pins.end(), hwnd), g_pins.end());
        if (g_pins.empty()) g_pins.shrink_to_fit();
        App_TrimMemory();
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
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

} // namespace

bool Pin_Create(Image img, int x, int y) {
    if (img.Empty() || !RegisterOnce()) return false;
    auto pin = std::make_unique<Pin>();
    pin->dib = MakeDib(img);
    if (!pin->dib) return false;
    pin->img = std::move(img);
    pin->w = pin->img.w;
    pin->h = pin->img.h;

    x -= kEdge;  // the frame sits outside the captured pixels, so the image stays exactly where it was
    y -= kEdge;
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, kClass, T(S::PinToScreen), WS_POPUP,
                                x, y, pin->w + 2 * kEdge, pin->h + 2 * kEdge, nullptr, nullptr, App_Instance(), nullptr);
    if (!hwnd) {
        DeleteObject(pin->dib);
        return false;
    }
    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    const int w = pin->w + 2 * kEdge, h = pin->h + 2 * kEdge;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pin.release()));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    g_pins.push_back(hwnd);
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | (App_Headless() ? 0u : SWP_SHOWWINDOW));
    App_ForceForeground(hwnd);
    return true;
}

void Pin_CloseAll() {
    std::vector<HWND> pins = g_pins;
    for (HWND h : pins) DestroyWindow(h);
}
