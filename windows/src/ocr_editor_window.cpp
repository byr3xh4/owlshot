#include "ocr_editor_window.h"
#include "app.h"
#include "gfx.h"
#include "icons.h"
#include "image_utils.h"
#include "localization.h"
#include "ocr_engine.h"
#include "theme.h"
#include "toast_window.h"

#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.OcrEditor";
constexpr float kW = 640.0f, kH = 440.0f;        // client size in DIPs
constexpr float kTitleH = 46.0f;
constexpr float kPad = 16.0f;
constexpr float kToolY = 50.0f, kToolH = 32.0f;
constexpr float kFooterH = 64.0f;
constexpr uint32_t kOnMint = 0x0B1F17;
constexpr UINT_PTR kSubclassId = 1;

enum Hit : int { HNone = 0, HClose, HJoin, HClean, HUpper, HLower, HCopy };

struct State {
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    HFONT editFont = nullptr;
    HBRUSH editBrush = nullptr;
    float s = 1.0f;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> fTitle, fBtn, fHint;
    std::vector<std::pair<D2D1_RECT_F, int>> hits;
    int hover = HNone, pressed = HNone;
    bool tracking = false;
    bool emptyResult = false;
};
State g;

float Px(float dip) { return dip * g.s; }

ID2D1SolidColorBrush* B(uint32_t rgb, float a = 1.0f) {
    g.brush->SetColor(gfx::C(rgb, a));
    return g.brush.Get();
}

void Invalidate() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- text utilities (operate on '\n' text)

std::wstring ToLf(const std::wstring& t) {
    std::wstring o;
    o.reserve(t.size());
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == L'\r') {
            if (i + 1 < t.size() && t[i + 1] == L'\n') continue;
            o.push_back(L'\n');
        } else {
            o.push_back(t[i]);
        }
    }
    return o;
}

std::wstring ToCrLf(const std::wstring& t) {
    std::wstring o;
    o.reserve(t.size() + t.size() / 16);
    for (wchar_t c : t) {
        if (c == L'\n') o += L"\r\n";
        else o.push_back(c);
    }
    return o;
}

std::vector<std::wstring> SplitLines(const std::wstring& t) {
    std::vector<std::wstring> lines;
    size_t start = 0;
    for (;;) {
        const size_t nl = t.find(L'\n', start);
        lines.emplace_back(t.substr(start, nl == std::wstring::npos ? std::wstring::npos : nl - start));
        if (nl == std::wstring::npos) break;
        start = nl + 1;
    }
    return lines;
}

bool IsSpace(wchar_t c) { return c == L' ' || c == L'\t' || c == 0x00A0 || c == 0x3000 || c == L'\f' || c == L'\v'; }

std::wstring TrimWs(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && IsSpace(s[a])) ++a;
    while (b > a && IsSpace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// Hard line breaks inside a paragraph become spaces; blank lines still separate paragraphs.
// "exam-\nple" (hyphenated word split across lines) is rejoined as "example".
std::wstring JoinLines(const std::wstring& t) {
    std::wstring out, para;
    auto flush = [&]() {
        if (para.empty()) return;
        if (!out.empty()) out += L"\n\n";
        out += para;
        para.clear();
    };
    for (const std::wstring& raw : SplitLines(t)) {
        const std::wstring line = TrimWs(raw);
        if (line.empty()) {
            flush();
            continue;
        }
        if (para.empty()) {
            para = line;
        } else if (para.size() >= 2 && para.back() == L'-' && iswalpha(para[para.size() - 2]) && iswlower(line[0])) {
            para.pop_back();
            para += line;
        } else {
            para += L' ';
            para += line;
        }
    }
    flush();
    return out;
}

// Collapses runs of spaces/tabs on each line into one space, trims every line and drops every blank
// (empty or whitespace-only) line so lines sit tightly stacked (macOS `OcrText.cleanSpaces`).
std::wstring CleanSpaces(const std::wstring& t) {
    std::wstring out;
    for (const std::wstring& raw : SplitLines(ToLf(t))) {
        std::wstring line;
        bool space = false;
        for (wchar_t c : raw) {
            if (IsSpace(c)) {
                space = true;
                continue;
            }
            if (space && !line.empty()) line.push_back(L' ');
            space = false;
            line.push_back(c);
        }
        if (line.empty()) continue;
        if (!out.empty()) out += L'\n';
        out += line;
    }
    return out;
}

// Locale-aware case mapping: Turkish UI maps i ↔ İ and ı ↔ I correctly.
std::wstring MapCase(const std::wstring& t, bool upper) {
    if (t.empty()) return t;
    const wchar_t* locale = g_lang.load() == Lang::TR ? L"tr-TR" : LOCALE_NAME_USER_DEFAULT;
    const DWORD flags = (upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE) | LCMAP_LINGUISTIC_CASING;
    const int n = LCMapStringEx(locale, flags, t.c_str(), static_cast<int>(t.size()), nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return t;
    std::wstring o(static_cast<size_t>(n), L'\0');
    LCMapStringEx(locale, flags, t.c_str(), static_cast<int>(t.size()), o.data(), n, nullptr, nullptr, 0);
    return o;
}

std::wstring EditText() {
    if (!g.edit) return {};
    const int len = GetWindowTextLengthW(g.edit);
    std::wstring t(static_cast<size_t>(len) + 1, L'\0');
    const int got = GetWindowTextW(g.edit, t.data(), len + 1);
    t.resize(static_cast<size_t>(std::max(0, got)));
    return t;
}

// Replaces the whole text through EM_REPLACESEL so Ctrl+Z can undo the cleanup.
void ApplyTransform(std::wstring (*fn)(const std::wstring&)) {
    const std::wstring before = ToLf(EditText());
    const std::wstring after = ToCrLf(fn(before));
    if (ToCrLf(before) == after) return;
    SendMessageW(g.edit, EM_SETSEL, 0, -1);
    SendMessageW(g.edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(after.c_str()));
    SendMessageW(g.edit, EM_SETSEL, 0, 0);
    SendMessageW(g.edit, EM_SCROLLCARET, 0, 0);
    g.emptyResult = false;
    SetFocus(g.edit);
    Invalidate();
}

std::wstring Upper(const std::wstring& t) { return MapCase(t, true); }
std::wstring Lower(const std::wstring& t) { return MapCase(t, false); }

void CopyAndClose() {
    const std::wstring text = EditText();
    if (TrimWs(ToLf(text)).find_first_not_of(L"\n") == std::wstring::npos) {
        MessageBeep(MB_OK);
        return;
    }
    if (!Clipboard_SetText(g.hwnd, text)) {
        App_Toast(T(S::OcrEditor), T(S::ToastClipboardFailed));
        return;
    }
    wchar_t buf[96];
    swprintf_s(buf, T(S::OcrCopiedFmt), Ocr_CountChars(text));
    const std::wstring msg = buf;
    DestroyWindow(g.hwnd);
    Toast_ShowText(msg, theme::Mint);
}

void Run(int id) {
    switch (id) {
    case HClose: DestroyWindow(g.hwnd); break;
    case HJoin:  ApplyTransform(JoinLines); break;
    case HClean: ApplyTransform(CleanSpaces); break;
    case HUpper: ApplyTransform(Upper); break;
    case HLower: ApplyTransform(Lower); break;
    case HCopy:  CopyAndClose(); break;
    default: break;
    }
}

// ---------------------------------------------------------------- layout & drawing

int ClientW() { return static_cast<int>(std::lround(Px(kW))); }
int ClientH() { return static_cast<int>(std::lround(Px(kH))); }

D2D1_RECT_F EditorBox() {
    return gfx::R(Px(kPad), Px(kToolY + kToolH + 12.0f), Px(kW - kPad), Px(kH - kFooterH));
}

void LayoutEdit() {
    if (!g.edit) return;
    const D2D1_RECT_F r = EditorBox();
    const int in = static_cast<int>(std::lround(Px(10.0f)));
    const int l = static_cast<int>(r.left) + in, t = static_cast<int>(r.top) + in;
    const int w = static_cast<int>(r.right - r.left) - 2 * in + static_cast<int>(std::lround(Px(6.0f)));  // scrollbar hugs the border
    const int h = static_cast<int>(r.bottom - r.top) - 2 * in;
    SetWindowPos(g.edit, nullptr, l, t, std::max(1, w), std::max(1, h), SWP_NOZORDER | SWP_NOACTIVATE);
}

void EnsureResources() {
    g.fTitle = gfx::Font(Px(14.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g.fBtn = gfx::Font(Px(12.5f), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fHint = gfx::Font(Px(12.0f), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);

    HFONT old = g.editFont;
    g.editFont = CreateFontW(-static_cast<int>(std::lround(Px(14.5f))), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (g.edit) {
        SendMessageW(g.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.editFont), TRUE);
        const int m = static_cast<int>(std::lround(Px(2.0f)));
        SendMessageW(g.edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(m, m));
    }
    if (old) DeleteObject(old);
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

void DrawButton(const D2D1_RECT_F& r, int id, S label) {
    const bool hot = g.hover == id, down = hot && g.pressed == id;
    gfx::FillRound(g.rt.Get(), r, Px(7.0f), B(down ? theme::Keycap : (hot ? theme::SurfaceHi : theme::Surface)));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), Px(6.5f), B(hot ? theme::KeycapEdge : theme::Border), 1.0f);
    gfx::Text(g.rt.Get(), g.fBtn.Get(), T(label), r, B(hot ? theme::Text : theme::TextDim));
    g.hits.emplace_back(r, id);
}

void Paint() {
    if (!CreateDevice()) return;
    g.hits.clear();
    const float W = Px(kW), H = Px(kH);
    g.rt->BeginDraw();
    g.rt->Clear(gfx::C(theme::Bg));

    // Title bar: [OCR icon] OCR Editor ............ [×]
    const float ic = Px(10.0f), cy = Px(kTitleH * 0.5f + 2.0f);
    DrawIcon(g.rt.Get(), Icon::OcrEdit, gfx::R(Px(kPad + 2.0f), cy - ic, Px(kPad + 2.0f) + ic * 2.0f, cy + ic), B(theme::Accent), Px(1.6f));
    gfx::Text(g.rt.Get(), g.fTitle.Get(), T(S::OcrEditor), gfx::R(Px(kPad + 34.0f), cy - Px(14.0f), W - Px(60.0f), cy + Px(14.0f)), B(theme::Text));
    const D2D1_RECT_F close = gfx::R(W - Px(46.0f), 0.0f, W, Px(kTitleH));
    if (g.hover == HClose) g.rt->FillRectangle(close, B(theme::CloseHover));
    const float cx = (close.left + close.right) * 0.5f, ccy = (close.top + close.bottom) * 0.5f, cs = Px(8.0f);
    DrawIcon(g.rt.Get(), Icon::Close, gfx::R(cx - cs, ccy - cs, cx + cs, ccy + cs), B(g.hover == HClose ? 0xFFFFFF : theme::IconDim), Px(1.5f));
    g.hits.emplace_back(close, HClose);

    // Toolbar: cleanup utilities.
    float x = Px(kPad);
    const float ty = Px(kToolY), th = Px(kToolH);
    for (auto [id, label] : { std::pair{ HJoin, S::OcrJoin }, std::pair{ HClean, S::OcrClean },
                              std::pair{ HUpper, S::OcrUpper }, std::pair{ HLower, S::OcrLower } }) {
        const float w = gfx::TextWidth(g.fBtn.Get(), T(label)) + Px(28.0f);
        DrawButton(gfx::R(x, ty, x + w, ty + th), id, label);
        x += w + Px(8.0f);
    }

    // Editor surface (the EDIT child paints its own text inside it).
    const D2D1_RECT_F ed = EditorBox();
    gfx::FillRound(g.rt.Get(), ed, Px(9.0f), B(theme::Surface));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(ed, -0.5f), Px(8.5f), B(theme::Border), 1.0f);

    // Footer: hint (or "no text") on the left, mint Copy Text on the right.
    const std::wstring copy = T(S::OcrCopy);
    const float bh = Px(36.0f), bw = gfx::TextWidth(g.fBtn.Get(), copy) + Px(60.0f);
    const float by = H - Px(kFooterH) + (Px(kFooterH) - bh) * 0.5f;
    const D2D1_RECT_F cr = gfx::R(W - Px(kPad) - bw, by, W - Px(kPad), by + bh);
    const bool copyHot = g.hover == HCopy;
    gfx::FillRound(g.rt.Get(), cr, Px(8.0f), B(theme::Mint, copyHot ? (g.pressed == HCopy ? 0.78f : 0.88f) : 1.0f));
    const float is = Px(9.5f), iy = (cr.top + cr.bottom) * 0.5f;
    DrawIcon(g.rt.Get(), Icon::Clipboard, gfx::R(cr.left + Px(14.0f), iy - is, cr.left + Px(14.0f) + is * 2.0f, iy + is), B(kOnMint), Px(1.7f));
    gfx::Text(g.rt.Get(), g.fBtn.Get(), copy, gfx::R(cr.left + Px(32.0f), cr.top, cr.right - Px(8.0f), cr.bottom), B(kOnMint));
    g.hits.emplace_back(cr, HCopy);

    const bool empty = g.emptyResult;
    gfx::Text(g.rt.Get(), g.fHint.Get(), empty ? T(S::OcrNoText) : T(S::OcrEditorHint),
              gfx::R(Px(kPad + 4.0f), cr.top, cr.left - Px(12.0f), cr.bottom), B(empty ? theme::Accent : theme::TextMuted));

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

// ---------------------------------------------------------------- edit subclass: Ctrl+Enter, Ctrl+A, Esc

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN && ctrl) { CopyAndClose(); return 0; }
        if (wParam == VK_ESCAPE) { DestroyWindow(g.hwnd); return 0; }
        if (wParam == 'A' && ctrl) { SendMessageW(hwnd, EM_SETSEL, 0, -1); return 0; }
    } else if (msg == WM_CHAR) {
        // Swallow the control characters produced by the shortcuts above (LF, ^A, ESC, Ctrl+Backspace).
        if (wParam == 0x0A || wParam == 0x01 || wParam == 0x1B || wParam == 0x7F) return 0;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, EditProc, kSubclassId);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------- window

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
        const int h = HitAt(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
        SetHover(h);
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        SetHover(HNone);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && reinterpret_cast<HWND>(wParam) == hwnd) {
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

    case WM_KEYDOWN:  // only when focus is not in the edit (rare)
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        else if (wParam == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000)) CopyAndClose();
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && g.edit) SetFocus(g.edit);
        return 0;

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB((theme::Text >> 16) & 0xFF, (theme::Text >> 8) & 0xFF, theme::Text & 0xFF));
        SetBkColor(dc, RGB((theme::Surface >> 16) & 0xFF, (theme::Surface >> 8) & 0xFF, theme::Surface & 0xFF));
        return reinterpret_cast<LRESULT>(g.editBrush);
    }

    case WM_SIZE:
        if (g.rt) g.rt->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        LayoutEdit();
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
        g.edit = nullptr;  // destroyed with us
        g.brush.Reset();
        g.rt.Reset();
        g.fTitle.Reset();
        g.fBtn.Reset();
        g.fHint.Reset();
        if (g.editFont) DeleteObject(g.editFont);
        if (g.editBrush) DeleteObject(g.editBrush);
        g.editFont = nullptr;
        g.editBrush = nullptr;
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

std::wstring OcrEditor_Normalize(const std::wstring& text) {
    std::wstring t = ToLf(text);
    for (wchar_t& c : t)
        if (c == 0x00A0) c = L' ';
    return t;
}

std::wstring OcrEditor_CleanSpaces(const std::wstring& text) { return CleanSpaces(text); }

void OcrEditor_Show(const std::wstring& text) {
    const std::wstring crlf = ToCrLf(OcrEditor_Normalize(text));
    if (g.hwnd) {  // a newer extraction replaces the text of the open editor
        SetWindowTextW(g.edit, crlf.c_str());
        g.emptyResult = text.empty();
        Invalidate();
        App_ForceForeground(g.hwnd);
        if (g.edit) SetFocus(g.edit);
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
    g.emptyResult = text.empty();

    const int w = ClientW(), h = ClientH();
    const RECT& work = mi.rcWork;
    const int x = work.left + std::max(0L, ((work.right - work.left) - w) / 2);
    const int y = work.top + std::max(0L, ((work.bottom - work.top) - h) / 2);

    g.hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClass, T(S::OcrEditor),
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                             x, y, w, h, nullptr, nullptr, App_Instance(), nullptr);
    if (!g.hwnd) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(g.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    COLORREF border = RGB((theme::Border >> 16) & 0xFF, (theme::Border >> 8) & 0xFF, theme::Border & 0xFF);
    DwmSetWindowAttribute(g.hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));

    g.editBrush = CreateSolidBrush(RGB((theme::Surface >> 16) & 0xFF, (theme::Surface >> 8) & 0xFF, theme::Surface & 0xFF));
    g.edit = CreateWindowExW(0, L"EDIT", nullptr,
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
                             0, 0, 10, 10, g.hwnd, nullptr, App_Instance(), nullptr);
    if (g.edit) {
        SetWindowTheme(g.edit, L"DarkMode_Explorer", nullptr);  // dark scrollbar
        SendMessageW(g.edit, EM_SETLIMITTEXT, 0, 0);
        SetWindowSubclass(g.edit, EditProc, kSubclassId, 0);
    }
    EnsureResources();
    if (g.edit) SetWindowTextW(g.edit, crlf.c_str());

    // Windows may have resized us for DPI during creation: restore the exact client size.
    SetWindowPos(g.hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    LayoutEdit();
    if (!App_Headless()) ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    App_ForceForeground(g.hwnd);
    if (g.edit) {
        SetFocus(g.edit);
        SendMessageW(g.edit, EM_SETSEL, 0, 0);
    }
}

bool OcrEditor_IsOpen() { return g.hwnd != nullptr; }

void OcrEditor_Close() {
    if (g.hwnd) DestroyWindow(g.hwnd);
}

void OcrEditor_Refresh() {
    if (!g.hwnd) return;
    SetWindowTextW(g.hwnd, T(S::OcrEditor));
    Invalidate();
}
