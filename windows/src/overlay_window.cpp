#include "overlay_window.h"
#include "annotations.h"
#include "app.h"
#include "config.h"
#include "emoji_catalog.h"
#include "gfx.h"
#include "icons.h"
#include "image_utils.h"
#include "localization.h"
#include "ocr_engine.h"
#include "pin_window.h"
#include "theme.h"
#include "toast_window.h"

#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shellscalingapi.h>
#include <psapi.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kClass[] = L"Owlshot.Overlay";
constexpr int kLoupeCells = 31;  // odd so one cell sits exactly under the cursor
constexpr int kLoupeZoom = 4;
constexpr UINT_PTR kTimerCaret = 1;
constexpr UINT_PTR kTimerFocus = 2;  // re-checks foreground right after opening (LL-hook hotkeys carry no foreground right)
constexpr uint32_t kDockBg = 0x18191C;
constexpr uint32_t kDockBorder = 0x2A2C32;
constexpr uint32_t kDockHot = 0x26282E;
constexpr int kWidths[4] = { 2, 4, 8, 14 };
constexpr int kMinLevel = 1, kMaxLevel = 24;

enum HandleBits : int { HL = 1, HT = 2, HR = 4, HB = 8 };
enum class Drag { None, Create, Move, Resize, Draw, Shift };  // Shift: Select tool moving a layer
enum class Pop { None, Color, Emoji };
enum DockBtn : int {
    DNone = 0,
    DArrow, DRect, DPen, DHighlighter, DPixelate, DText, DStamp, DStep, DSpotlight, DMagnifier,  // == Tool values
    DColor, DUndo, DRedo, DOcr, DPin, DSave, DCopy,
    DCancel, DRecord,  // Video mode dock
    DSelect,           // Select / Move tool (first dock button)
    DSwatch0 = 100,    // + palette index
    DCustomColor = 150,
    DPillToggle = 160,
    DWidth0 = 200,
    DEmojiMore = 350,  // system emoji panel (Win + .)
    DGifImport = 360,  // small "GIF" import button in the picker's category row
    DPickSearch = 405,
    DPickCat0 = 410,   // + 0 Recent, 1.. catalog categories
    DPickItem0 = 1000, // + index in g.pickItems (open-ended: the whole catalog is one scrolling list)
};
constexpr int kPaletteCount = static_cast<int>(std::size(kPalette));
constexpr int kToolCount = DMagnifier - DArrow + 1;
static_assert(DArrow == static_cast<int>(Tool::Arrow) && DMagnifier == static_cast<int>(Tool::Magnifier));
static_assert(DSwatch0 + kPaletteCount <= DCustomColor);
constexpr int kPickCols = 10, kPickRows = 8;

struct State {
    HWND hwnd = nullptr;
    OverlayMode mode = OverlayMode::Capture;
    int vx = 0, vy = 0, vw = 0, vh = 0;

    HBITMAP dib = nullptr;
    uint32_t* bits = nullptr;

    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1Bitmap> shot;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> fPill, fHex, fDock, fHint, fEmoji, fField, fSection;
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
    Pop popover = Pop::None;
    std::wstring stamp = L"\U0001F525";  // emoji placed by the Stamp tool
    bool textPill = false;            // new Text layers get a filled background
    std::shared_ptr<const Image> sticker;  // GIF frame placed by the Sticker tool
    // Emoji picker (Pop::Emoji); the catalog is loaded when it first opens. Recent + every category form one
    // scrolling list with section headers; the category row jumps to a section and follows the scroll position.
    int pickCat = 0;                  // section in view: 0 Recent, 1.. catalog categories
    bool pickCatPinned = false;       // a category tab was clicked: keep it highlighted until the user scrolls
    std::wstring pickQuery;
    float pickScroll = 0.0f;
    std::vector<std::wstring> pickItems;               // all sections back to back, or the search hits
    std::vector<std::pair<int, int>> pickSections;     // first item, count (empty while searching)
    wchar_t pendingHigh = 0;          // high surrogate of an emoji typed through the system emoji panel
    COLORREF customColors[16]{};      // ChooseColor's custom slots
    std::vector<Annot> annots;
    // History: whole-list snapshots before each change (add, move, delete), newest last; any new change clears redo.
    std::vector<std::vector<Annot>> undo, redo;
    // Select tool: picked layer (index into annots, -1 none), last drag point and the list before the drag began.
    int picked = -1;
    D2D1_POINT_2F grab{};
    int handle = -1;                  // Select drag: -1 moves the layer, else the resize handle (Annot_Handles index)
    bool shifted = false;
    std::vector<Annot> dragFrom;
    Annot cur;
    bool editing = false;
    Annot edit;
    bool caretOn = true;

    // Smart detect: visible top-level windows (client coords, front to back) scanned once at open, the
    // window / inner box under the cursor, and inner boxes found so far keyed by 8 px cell.
    std::vector<RECT> winRects;
    bool winScanned = false;
    bool hasHover = false;
    RECT hover{};
    std::unordered_map<uint32_t, RECT> boxCache;
    HWND prevFg = nullptr;   // app that was in front before the overlay; gets focus back on cancel
    bool cancelled = false;  // Esc / right-click / Cancel: the host must not bring the main window back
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
    g.fField = gfx::Font(12.5f * s, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    g.fSection = gfx::Font(11.5f * s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    g.fEmoji.Reset();
    if (SUCCEEDED(gfx::DW()->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, 19.0f * s, L"", &g.fEmoji))) {
        g.fEmoji->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        g.fEmoji->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        g.fEmoji->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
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
bool InDockUi(POINT p) { return InRectF(g.dockRect, p) || (g.popover != Pop::None && InRectF(g.popRect, p)); }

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
    for (const Annot& a : g.annots) {
        a.bitmap.Reset();
        a.bitmapRt = nullptr;
    }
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

// Records `before` as one undo step; any new change ends the redo history.
void PushHistory(std::vector<Annot>&& before) {
    g.undo.push_back(std::move(before));
    g.redo.clear();
    g.redo.shrink_to_fit();
}

// Every user-made layer goes through here.
void AddAnnot(Annot&& a) {
    PushHistory(std::vector<Annot>(g.annots));
    g.annots.push_back(std::move(a));
}

void Deselect() {
    g.picked = -1;
    g.handle = -1;
    g.shifted = false;
    g.dragFrom.clear();
    g.dragFrom.shrink_to_fit();
}

void DeletePicked() {
    if (g.picked < 0 || g.picked >= static_cast<int>(g.annots.size())) return;
    PushHistory(std::vector<Annot>(g.annots));
    g.annots.erase(g.annots.begin() + g.picked);
    Deselect();
    Invalidate();
}

void EndText(bool commit) {
    if (!g.editing) return;
    KillTimer(g.hwnd, kTimerCaret);
    g.editing = false;
    if (commit && g.edit.text.find_first_not_of(L" \t\n") != std::wstring::npos) AddAnnot(std::move(g.edit));
    g.edit = Annot{};
    Invalidate();
}

void BeginText(POINT p) {
    g.editing = true;
    g.edit = Annot{};
    g.edit.tool = Tool::Text;
    g.edit.color = g.color;
    g.edit.width = StrokePx();
    g.edit.pill = g.textPill;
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

void PlaceStamp(POINT p) {
    if (g.stamp.empty()) return;
    Annot a;
    a.tool = Tool::Stamp;
    a.color = g.color;
    a.width = StrokePx();
    a.pts = { PF(p) };
    a.text = g.stamp;
    AddAnnot(std::move(a));
    Emoji_PushRecent(g.stamp);
    Invalidate();
}

int NextStep() {
    int n = 1;
    for (const Annot& a : g.annots) n += a.tool == Tool::Step ? 1 : 0;
    return n;
}

void PlaceStep(POINT p) {
    Annot a;
    a.tool = Tool::Step;
    a.color = g.color;
    a.width = StrokePx();
    a.pts = { PF(p) };
    a.text = std::to_wstring(NextStep());
    AddAnnot(std::move(a));
    Invalidate();
}

void PlaceSticker(POINT p) {
    if (!g.sticker) return;
    Annot a;
    a.tool = Tool::Sticker;
    a.width = StrokePx();
    a.pts = { PF(p) };
    a.image = g.sticker;
    AddAnnot(std::move(a));
    Invalidate();
}

// Rebuilds the emoji list: search hits, or Recent followed by every catalog category (one section each).
void PickRefresh() {
    g.pickScroll = 0.0f;
    g.pickCat = 0;
    g.pickCatPinned = false;
    g.pickSections.clear();
    if (!g.pickQuery.empty()) {
        g.pickItems = Emoji_Search(g.pickQuery);
        return;
    }
    g.pickItems = Emoji_Recent();
    g.pickSections.emplace_back(0, static_cast<int>(g.pickItems.size()));
    for (const EmojiCategory& c : Emoji_Categories()) {
        const int first = static_cast<int>(g.pickItems.size());
        for (const EmojiItem& e : c.items) g.pickItems.push_back(e.glyph);
        g.pickSections.emplace_back(first, static_cast<int>(c.items.size()));
    }
}

constexpr float kPickHeader = 24.0f;  // section title height (DIPs at scale 1)

// Top of section `i` inside the scrolling grid.
float PickSectionTop(size_t i, float s) {
    float y = 0.0f;
    for (size_t k = 0; k < i && k < g.pickSections.size(); ++k)
        y += kPickHeader * s + static_cast<float>((g.pickSections[k].second + kPickCols - 1) / kPickCols) * 32.0f * s;
    return y;
}

void OpenPicker() {
    Emoji_Load();
    g.pickQuery.clear();
    PickRefresh();
    g.popover = Pop::Emoji;
}

// Category tab: clears the search and scrolls to that section.
void PickJump(int cat) {
    if (!g.pickQuery.empty() || g.pickSections.empty()) {
        g.pickQuery.clear();
        PickRefresh();
    }
    g.pickScroll = PickSectionTop(static_cast<size_t>(cat), SelScale());
    g.pickCat = cat;
    g.pickCatPinned = true;
}

// Closes the Emoji picker and frees its grid (the catalog stays loaded until the overlay closes).
void ClosePicker() {
    if (g.popover == Pop::Emoji) g.popover = Pop::None;
    g.pickItems.clear();
    g.pickItems.shrink_to_fit();
    g.pickSections.clear();
    g.pickSections.shrink_to_fit();
    g.pickQuery.clear();
    g.pickQuery.shrink_to_fit();
}

void SelectGif(size_t index) {
    g.sticker = Gif_Frame(index);
    if (!g.sticker) return;
    g.tool = Tool::Sticker;
    g.popover = Pop::None;
    Invalidate();
}

void ImportGif() {
    if (App_Headless()) return;
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{ sizeof(ofn) };
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"GIF (*.gif)\0*.gif\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    std::vector<std::wstring> files;
    const std::wstring first = buf.data();
    const wchar_t* p = buf.data() + first.size() + 1;
    if (!*p) files.push_back(first);  // a single file: the buffer holds its full path
    for (; *p; p += wcslen(p) + 1) files.push_back(first + L"\\" + p);
    int added = 0;
    for (auto it = files.rbegin(); it != files.rend(); ++it) added += Gif_Add(*it) ? 1 : 0;
    if (added) SelectGif(0);
    else App_Toast(T(S::PickerGif), T(S::GifImportFailed));
}

void PasteGif() {
    if (Gif_AddFromClipboard(g.hwnd) > 0) {
        SelectGif(0);
    }
}

// Search box typing (Emoji tab). False = not a search character (emoji go to the stamp instead).
bool PickType(wchar_t ch) {
    if (ch == L'\b') {
        if (!g.pickQuery.empty()) g.pickQuery.pop_back();
    } else if (ch < 32) {
        return true;  // Enter / Esc / Tab: handled on WM_KEYDOWN
    } else if ((IsCharAlphaNumericW(ch) || ch == L' ' || ch == L'-') && !IS_HIGH_SURROGATE(ch) && !IS_LOW_SURROGATE(ch)) {
        if (g.pickQuery.size() < 32) g.pickQuery.push_back(ch);
    } else {
        return false;
    }
    PickRefresh();
    Invalidate();
    return true;
}

bool IsEmojiJoiner(uint32_t cp) {
    return cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x1F3FB && cp <= 0x1F3FF) || cp == 0x20E3;
}

// Characters typed while the Stamp tool is active (Win + . emoji panel, IME) become the stamp.
void TypeStampChar(wchar_t ch) {
    if (IS_HIGH_SURROGATE(ch)) {
        g.pendingHigh = ch;
        return;
    }
    std::wstring piece;
    uint32_t cp = ch;
    if (IS_LOW_SURROGATE(ch)) {
        if (!g.pendingHigh) return;
        piece = { g.pendingHigh, ch };
        cp = 0x10000u + ((static_cast<uint32_t>(g.pendingHigh) - 0xD800u) << 10) + (static_cast<uint32_t>(ch) - 0xDC00u);
    } else {
        if (ch < 0x80) return;  // ASCII keys stay shortcuts
        piece = { ch };
    }
    g.pendingHigh = 0;
    const bool joined = !g.stamp.empty() && g.stamp.back() == 0x200D;
    if (IsEmojiJoiner(cp) || joined) {
        if (g.stamp.size() < 32) g.stamp += piece;
    } else {
        g.stamp = piece;
    }
    g.popover = Pop::None;
    Invalidate();
}

// Opens the system emoji panel (Win + .); its pick arrives as WM_CHAR.
void OpenEmojiPanel() {
    if (App_Headless()) return;
    INPUT in[4]{};
    for (INPUT& i : in) i.type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_LWIN;
    in[1].ki.wVk = VK_OEM_PERIOD;
    in[2].ki.wVk = VK_OEM_PERIOD;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = VK_LWIN;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

// Native color dialog (with RGB fields), opened from the popover's "+".
void PickCustomColor() {
    if (App_Headless()) return;
    CHOOSECOLORW cc{ sizeof(cc) };
    cc.hwndOwner = g.hwnd;
    cc.rgbResult = RGB((g.color >> 16) & 0xFF, (g.color >> 8) & 0xFF, g.color & 0xFF);
    cc.lpCustColors = g.customColors;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (ChooseColorW(&cc))
        SetColor((static_cast<uint32_t>(GetRValue(cc.rgbResult)) << 16) | (static_cast<uint32_t>(GetGValue(cc.rgbResult)) << 8) |
                 GetBValue(cc.rgbResult));
}

bool InPalette(uint32_t c) {
    for (uint32_t p : kPalette)
        if (p == c) return true;
    return false;
}

void Undo() {
    if (g.editing) {
        EndText(false);
    } else if (!g.undo.empty()) {
        Deselect();
        g.redo.push_back(std::move(g.annots));
        g.annots = std::move(g.undo.back());
        g.undo.pop_back();
    }
    if (g.annots.empty()) g.annots.shrink_to_fit();
    if (g.undo.empty()) g.undo.shrink_to_fit();
    Invalidate();
}

void Redo() {
    if (g.editing) EndText(true);
    if (g.redo.empty()) return;
    Deselect();
    g.undo.push_back(std::move(g.annots));
    g.annots = std::move(g.redo.back());
    g.redo.pop_back();
    if (g.redo.empty()) g.redo.shrink_to_fit();
    Invalidate();
}

D2D1_POINT_2F Constrain(D2D1_POINT_2F a, D2D1_POINT_2F b, Tool t) {
    if (!(GetKeyState(VK_SHIFT) & 0x8000)) return b;
    const float dx = b.x - a.x, dy = b.y - a.y;
    if (t == Tool::Rect || t == Tool::Pixelate || t == Tool::Spotlight) {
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
    g.cur.zoom = (GetKeyState(VK_SHIFT) & 0x8000) ? 3.0f : 2.0f;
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
        a.pts[1] = a.tool == Tool::Magnifier ? f : Constrain(a.pts[0], f, a.tool);
    }
}

void FinishStroke() {
    Annot& a = g.cur;
    bool keep = false;
    if (a.tool == Tool::Pen || a.tool == Tool::Highlighter) {
        keep = !a.pts.empty();
    } else if (a.pts.size() >= 2) {
        const float dx = std::fabs(a.pts[1].x - a.pts[0].x), dy = std::fabs(a.pts[1].y - a.pts[0].y);
        keep = a.tool == Tool::Arrow       ? (dx * dx + dy * dy >= 16.0f)
             : a.tool == Tool::Magnifier ? (dx * dx + dy * dy >= 64.0f)
                                         : (dx >= 3.0f && dy >= 3.0f);
    }
    if (keep) {
        a.pts.shrink_to_fit();
        AddAnnot(std::move(a));
    }
    g.cur = Annot{};
}

// ---------------------------------------------------------------- smart detect (windows + inner boxes)

bool SmartDetect() { return g.mode != OverlayMode::ColorPicker; }

BOOL CALLBACK CollectWindow(HWND w, LPARAM) {
    if (g.winRects.size() >= 512 || !IsWindowVisible(w) || IsIconic(w)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (ex & WS_EX_TRANSPARENT) return TRUE;
    if (ex & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(w, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) return TRUE;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
    wchar_t cls[16]{};
    if (GetClassNameW(w, cls, 16) && (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0)) return TRUE;  // desktop
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) && !GetWindowRect(w, &r)) return TRUE;
    OffsetRect(&r, -g.vx, -g.vy);
    const RECT full{ 0, 0, g.vw, g.vh };
    RECT c{};
    if (!IntersectRect(&c, &r, &full) || c.right - c.left < 24 || c.bottom - c.top < 24) return TRUE;
    g.winRects.push_back(c);
    return TRUE;
}

void ScanWindows() {
    g.winRects.clear();
    g.boxCache.clear();
    g.hasHover = false;
    if (SmartDetect()) EnumWindows(CollectWindow, 0);  // EnumWindows walks the Z-order top to bottom
    g.winScanned = true;
}

void ClearSmartDetect() {
    std::vector<RECT>().swap(g.winRects);
    std::unordered_map<uint32_t, RECT>().swap(g.boxCache);
    g.winScanned = false;
    g.hasHover = false;
    g.hover = RECT{};
}

constexpr int kEdgeDiff = 30;  // summed |dR|+|dG|+|dB| that counts as an edge
constexpr int kMinLine = 40;   // a box side must be a straight edge at least this long (rejects text glyphs)

bool Differs(uint32_t a, uint32_t b) {
    const int dr = std::abs(static_cast<int>((a >> 16) & 0xFF) - static_cast<int>((b >> 16) & 0xFF));
    const int dg = std::abs(static_cast<int>((a >> 8) & 0xFF) - static_cast<int>((b >> 8) & 0xFF));
    const int db = std::abs(static_cast<int>(a & 0xFF) - static_cast<int>(b & 0xFF));
    return dr + dg + db >= kEdgeDiff;
}
uint32_t Px(int x, int y) { return g.bits[static_cast<size_t>(y) * static_cast<size_t>(g.vw) + static_cast<size_t>(x)]; }
// Edge between column x-1 and x on row y / between row y-1 and y on column x.
bool VEdge(int x, int y) { return x >= 1 && x < g.vw && y >= 0 && y < g.vh && Differs(Px(x - 1, y), Px(x, y)); }
bool HEdge(int x, int y) { return y >= 1 && y < g.vh && x >= 0 && x < g.vw && Differs(Px(x, y - 1), Px(x, y)); }

// Is there a straight edge of at least kMinLine through (x,y)? Gaps of up to 2 px are bridged.
bool LineThrough(bool vertical, int x, int y, const RECT& w) {
    auto edge = [&](int i) { return vertical ? VEdge(x, i) : HEdge(i, y); };
    const int c = vertical ? y : x, lo = vertical ? w.top : w.left, hi = vertical ? w.bottom : w.right;
    int n = 1, gap = 0;
    for (int i = c - 1; i >= lo && n < kMinLine; --i) {
        if (edge(i)) { ++n; gap = 0; } else if (++gap > 2) break;
    }
    gap = 0;
    for (int i = c + 1; i < hi && n < kMinLine; ++i) {
        if (edge(i)) { ++n; gap = 0; } else if (++gap > 2) break;
    }
    return n >= kMinLine;
}

// Next long edge from `from` stepping by `dir` (+1/-1) inside w; -1 when none.
int NextLine(bool vertical, int from, int dir, POINT p, const RECT& w) {
    const int lo = vertical ? w.left + 1 : w.top + 1, hi = vertical ? w.right - 1 : w.bottom - 1;
    for (int i = from; i >= lo && i <= hi; i += dir) {
        const bool e = vertical ? VEdge(i, p.y) : HEdge(p.x, i);
        if (e && (vertical ? LineThrough(true, i, p.y, w) : LineThrough(false, p.x, i, w))) return i;
    }
    return -1;
}

// At least 80% of a side (±1 px for anti-aliasing) is an edge.
bool SideCovered(bool vertical, int at, int from, int to) {
    if (to - from < 1) return false;
    int hit = 0;
    for (int i = from; i < to; ++i) {
        if (vertical ? (VEdge(at - 1, i) || VEdge(at, i) || VEdge(at + 1, i)) : (HEdge(i, at - 1) || HEdge(i, at) || HEdge(i, at + 1))) ++hit;
    }
    return hit * 10 >= (to - from) * 8;
}

// Receipts, cards, dialogs: the smallest box of long straight edges around p, or an empty rect.
RECT DetectBox(POINT p, const RECT& w) {
    if (!g.bits || !PtInRect(&w, p)) return RECT{};
    int l = NextLine(true, p.x, -1, p, w), r = NextLine(true, p.x + 1, 1, p, w);
    int t = NextLine(false, p.y, -1, p, w), b = NextLine(false, p.y + 1, 1, p, w);
    for (int attempt = 0; attempt < 6 && l >= 0 && r >= 0 && t >= 0 && b >= 0; ++attempt) {
        if (r - l < 40 || b - t < 24) return RECT{};
        if (!SideCovered(true, l, t, b)) { l = NextLine(true, l - 1, -1, p, w); continue; }
        if (!SideCovered(true, r, t, b)) { r = NextLine(true, r + 1, 1, p, w); continue; }
        if (!SideCovered(false, t, l, r)) { t = NextLine(false, t - 1, -1, p, w); continue; }
        if (!SideCovered(false, b, l, r)) { b = NextLine(false, b + 1, 1, p, w); continue; }
        const long long area = static_cast<long long>(r - l) * (b - t);
        const long long winArea = static_cast<long long>(w.right - w.left) * (w.bottom - w.top);
        if (area * 10 >= winArea * 9) return RECT{};  // that is just the window itself
        return RECT{ l, t, r, b };
    }
    return RECT{};
}

void UpdateHover(POINT p) {
    g.hasHover = false;
    if (!SmartDetect() || !g.winScanned) return;
    for (const RECT& w : g.winRects) {
        if (!PtInRect(&w, p)) continue;
        const uint32_t key = (static_cast<uint32_t>(p.x / 8) & 0xFFFF) | (static_cast<uint32_t>(p.y / 8) << 16);
        auto it = g.boxCache.find(key);
        if (it == g.boxCache.end()) {
            if (g.boxCache.size() > 8192) g.boxCache.clear();
            it = g.boxCache.emplace(key, DetectBox(POINT{ (p.x / 8) * 8 + 4, (p.y / 8) * 8 + 4 }, w)).first;
        }
        g.hover = IsRectEmpty(&it->second) ? w : it->second;
        if (!PtInRect(&g.hover, p)) g.hover = w;
        g.hasHover = true;
        return;
    }
}

bool HoverShown() {
    return g.hasHover && (!g.hasSel || (g.drag == Drag::Create && !g.moved));
}

// ---------------------------------------------------------------- drawing

void DrawTint() {
    ID2D1SolidColorBrush* tint = B(theme::Tint, theme::TintAlpha);
    const float W = static_cast<float>(g.vw), H = static_cast<float>(g.vh);
    const bool hover = !SelUsable() && HoverShown();
    if (!SelUsable() && !hover) {
        g.rt->FillRectangle(gfx::R(0, 0, W, H), tint);
        return;
    }
    const RECT& k = hover ? g.hover : g.sel;
    const float l = static_cast<float>(k.left), t = static_cast<float>(k.top);
    const float r = static_cast<float>(k.right), b = static_cast<float>(k.bottom);
    g.rt->FillRectangle(gfx::R(0, 0, W, t), tint);
    g.rt->FillRectangle(gfx::R(0, b, W, H), tint);
    g.rt->FillRectangle(gfx::R(0, t, l, b), tint);
    g.rt->FillRectangle(gfx::R(r, t, W, b), tint);
    if (hover) {  // smart-detect highlight: translucent fill + crisp border
        const float sw = 2.0f * ScaleAt(g.mouse);
        g.rt->FillRectangle(gfx::R(l, t, r, b), B(theme::Accent, 0.10f));
        g.rt->DrawRectangle(gfx::R(l + sw * 0.5f, t + sw * 0.5f, r - sw * 0.5f, b - sw * 0.5f), B(theme::Accent), sw);
    }
}

void DrawAnnotations() {
    if (g.annots.empty() && g.drag != Drag::Draw && !g.editing) return;
    const PixelSrc src = Src();
    g.rt->PushAxisAlignedClip(gfx::R(static_cast<float>(g.sel.left), static_cast<float>(g.sel.top),
                                     static_cast<float>(g.sel.right), static_cast<float>(g.sel.bottom)),
                              D2D1_ANTIALIAS_MODE_ALIASED);
    const D2D1_RECT_F area = gfx::R(static_cast<float>(g.sel.left), static_cast<float>(g.sel.top), static_cast<float>(g.sel.right),
                                    static_cast<float>(g.sel.bottom));
    Annot_DrawSpotlights(g.rt.Get(), area, g.annots, g.drag == Drag::Draw ? &g.cur : nullptr);
    for (const Annot& a : g.annots) Annot_Draw(g.rt.Get(), a, src, false);
    if (g.drag == Drag::Draw) Annot_Draw(g.rt.Get(), g.cur, src, false);
    if (g.editing) Annot_Draw(g.rt.Get(), g.edit, src, g.caretOn);
    g.rt->PopAxisAlignedClip();
    if (g.tool == Tool::Select && g.picked >= 0 && g.picked < static_cast<int>(g.annots.size())) {
        // Subtle selection box around the picked layer: dark halo + accent outline + faint fill.
        const float s = SelScale();
        const D2D1_RECT_F b = gfx::Inflate(Annot_Bounds(g.annots[static_cast<size_t>(g.picked)]), 5.0f * s);
        g.rt->FillRectangle(b, B(theme::Accent, 0.08f));
        g.rt->DrawRectangle(b, B(0x000000, 0.45f), 3.0f * s);
        g.rt->DrawRectangle(b, B(theme::Accent), 1.5f * s);
        // Resize handles: white squares on the box corners (round dots on arrow endpoints).
        const Annot& a = g.annots[static_cast<size_t>(g.picked)];
        const float r = 4.5f * s;
        for (const D2D1_POINT_2F& q : Annot_Handles(a, 5.0f * s)) {
            if (a.tool == Tool::Arrow) {
                const D2D1_ELLIPSE e = D2D1::Ellipse(q, r, r);
                g.rt->FillEllipse(e, B(0xFFFFFF));
                g.rt->DrawEllipse(e, B(theme::Accent), 1.5f * s);
            } else {
                const D2D1_RECT_F hr = gfx::R(q.x - r, q.y - r, q.x + r, q.y + r);
                g.rt->FillRectangle(hr, B(0xFFFFFF));
                g.rt->DrawRectangle(hr, B(theme::Accent), 1.5f * s);
            }
        }
    }
}

// Select tool: resize handle of the picked layer under `p`, or -1.
int PickedHandleAt(POINT p) {
    if (g.tool != Tool::Select || g.picked < 0 || g.picked >= static_cast<int>(g.annots.size())) return -1;
    const float s = SelScale(), reach = 7.0f * s;
    const std::vector<D2D1_POINT_2F> hs = Annot_Handles(g.annots[static_cast<size_t>(g.picked)], 5.0f * s);
    for (size_t i = 0; i < hs.size(); ++i)
        if (std::fabs(hs[i].x - static_cast<float>(p.x)) <= reach && std::fabs(hs[i].y - static_cast<float>(p.y)) <= reach)
            return static_cast<int>(i);
    return -1;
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
    case DSelect:      return T(S::ToolSelect);
    case DArrow:       return T(S::ToolArrow);
    case DRect:        return T(S::ToolRect);
    case DPen:         return T(S::ToolPen);
    case DHighlighter: return T(S::ToolHighlighter);
    case DPixelate:    return T(S::ToolPixelate);
    case DText:        return T(S::ToolText);
    case DStamp:       return T(S::ToolEmoji);
    case DStep:        return T(S::ToolStep);
    case DSpotlight:   return T(S::ToolSpotlight);
    case DMagnifier:   return T(S::ToolMagnifier);
    case DPillToggle:  return T(S::ToolTextPill);
    case DCustomColor: return T(S::ToolCustomColor);
    case DEmojiMore:   return std::wstring(T(S::ToolMoreEmoji)) + L"  Win+.";
    case DGifImport:   return std::wstring(T(S::GifImport)) + L"  \u2022  " + T(S::GifHint);
    case DColor:       return T(S::ToolColor);
    case DUndo:        return std::wstring(T(S::ToolUndo)) + L"  Ctrl+Z";
    case DRedo:        return std::wstring(T(S::ToolRedo)) + L"  Ctrl+Y";
    case DOcr:         return T(S::OcrTip);
    case DPin:         return std::wstring(T(S::PinToScreen)) + L"  Ctrl+P";
    case DSave:        return std::wstring(T(S::OvSave)) + L"  Ctrl+S";
    default:
        if (id >= DPickCat0 && id < DPickItem0) {
            if (id == DPickCat0) return T(S::EmojiRecent);
            const auto& cats = Emoji_Categories();
            const size_t i = static_cast<size_t>(id - DPickCat0 - 1);
            if (i < cats.size()) return g_lang.load() == Lang::TR ? cats[i].tr : cats[i].en;
        }
        return {};
    }
}

// Color popover: 6 x 2 palette + custom "+" | widths.
void DrawPopover(float s, const D2D1_RECT_F& anchor, const D2D1_RECT_F& dock, float ml, float mr, float mt, float mb) {
    const float pp = 10.0f * s, sw = 22.0f * s, sg = 8.0f * s, wb = 28.0f * s, sep = 15.0f * s;
    const float ph = pp + sw * 2.0f + sg + pp;
    const float pw = pp + 6.0f * sw + 5.0f * sg + sg + sw + sep + 4.0f * wb + sep + wb + pp;
    const float px = std::clamp((anchor.left + anchor.right) * 0.5f - pw * 0.5f, ml, std::max(ml, mr - pw));
    float py = dock.bottom + 8.0f * s;
    if (py + ph > mb) py = dock.top - 8.0f * s - ph;
    py = std::max(py, mt);
    const D2D1_RECT_F pr = gfx::R(px, py, px + pw, py + ph);
    g.popRect = pr;
    gfx::FillRound(g.rt.Get(), pr, 10.0f * s, B(kDockBg));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(pr, -0.5f), 9.5f * s, B(kDockBorder), 1.0f);

    auto swatch = [&](float x, float y, int id, uint32_t col, bool selected) {
        g.dock.emplace_back(gfx::R(x, y, x + sw, y + sw), id);
        const D2D1_POINT_2F c = gfx::P(x + sw * 0.5f, y + sw * 0.5f);
        const float rad = sw * 0.5f - (g.dockHover == id ? 1.0f : 2.0f) * s;
        g.rt->FillEllipse(D2D1::Ellipse(c, rad, rad), B(col));
        if (col == 0x111111) g.rt->DrawEllipse(D2D1::Ellipse(c, rad, rad), B(0xFFFFFF, 0.35f), 1.0f);  // black on the dark popover
        if (selected) g.rt->DrawEllipse(D2D1::Ellipse(c, rad + 3.0f * s, rad + 3.0f * s), B(theme::Text), 1.5f * s);
        return c;
    };
    for (int i = 0; i < kPaletteCount; ++i) {
        const float x = px + pp + static_cast<float>(i % 6) * (sw + sg);
        const float y = py + pp + static_cast<float>(i / 6) * (sw + sg);
        swatch(x, y, DSwatch0 + i, kPalette[i], g.color == kPalette[i]);
    }
    // "+": custom color (shows the current custom color once one is picked).
    float cx = px + pp + 6.0f * (sw + sg);
    {
        const bool custom = !InPalette(g.color);
        const float y = py + (ph - sw) * 0.5f;
        const bool hot = g.dockHover == DCustomColor;
        const D2D1_POINT_2F c = swatch(cx, y, DCustomColor, custom ? g.color : (hot ? kDockHot : 0x2A2C32), custom);
        const float a = 5.0f * s;
        const uint32_t plus = custom ? ((((g.color >> 16) & 0xFF) * 3 + ((g.color >> 8) & 0xFF) * 6 + (g.color & 0xFF)) / 10 > 140 ? 0x111111 : 0xFFFFFF)
                                     : (hot ? theme::AccentHi : theme::IconFg);
        g.rt->DrawLine(gfx::P(c.x - a, c.y), gfx::P(c.x + a, c.y), B(plus), 1.6f * s);
        g.rt->DrawLine(gfx::P(c.x, c.y - a), gfx::P(c.x, c.y + a), B(plus), 1.6f * s);
    }
    cx += sw;
    const float lx = cx + sep * 0.5f;
    g.rt->DrawLine(gfx::P(lx, py + 10.0f * s), gfx::P(lx, py + ph - 10.0f * s), B(kDockBorder), 1.0f);
    cx += sep;
    const float cy = py + ph * 0.5f;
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
    // Text background (pill) toggle.
    const float lx2 = cx + sep * 0.5f;
    g.rt->DrawLine(gfx::P(lx2, py + 10.0f * s), gfx::P(lx2, py + ph - 10.0f * s), B(kDockBorder), 1.0f);
    cx += sep;
    const D2D1_RECT_F tr = gfx::R(cx, cy - wb * 0.5f, cx + wb, cy + wb * 0.5f);
    g.dock.emplace_back(tr, DPillToggle);
    const bool hot = g.dockHover == DPillToggle;
    if (g.textPill) gfx::FillRound(g.rt.Get(), tr, 7.0f * s, B(theme::Accent, 0.16f));
    else if (hot) gfx::FillRound(g.rt.Get(), tr, 7.0f * s, B(kDockHot));
    const D2D1_RECT_F pill = gfx::R(tr.left + 4.0f * s, cy - 7.0f * s, tr.right - 4.0f * s, cy + 7.0f * s);
    const uint32_t pc = g.textPill ? theme::Accent : (hot ? theme::AccentHi : theme::IconFg);
    if (g.textPill) gfx::FillRound(g.rt.Get(), pill, 7.0f * s, B(pc));
    else gfx::StrokeRound(g.rt.Get(), pill, 7.0f * s, B(pc), 1.4f * s);
    const float ic = 5.5f * s;
    DrawIcon(g.rt.Get(), Icon::Text, gfx::R((tr.left + tr.right) * 0.5f - ic, cy - ic, (tr.left + tr.right) * 0.5f + ic, cy + ic),
             B(g.textPill ? 0xFFFFFF : pc), 1.4f * s);
}

// Emoji picker: search box, category row (Recent + catalog, small "GIF" import, "..." system panel) and one
// vertically scrolling 10-column grid holding every section under its own header (or the search hits).
// Only rows inside the viewport are drawn, with the system color emoji font.
void DrawPicker(float s, const D2D1_RECT_F& anchor, const D2D1_RECT_F& dock, float ml, float mr, float mt, float mb) {
    const float pp = 8.0f * s, cell = 32.0f * s, gap = 6.0f * s, rowH = 30.0f * s, head = kPickHeader * s;
    const float gridW = cell * kPickCols, gridH = cell * kPickRows;
    const float pw = pp + gridW + pp;
    const float ph = pp + rowH + gap + cell + gap + gridH + pp;
    const float px = std::clamp((anchor.left + anchor.right) * 0.5f - pw * 0.5f, ml, std::max(ml, mr - pw));
    float py = dock.bottom + 8.0f * s;
    if (py + ph > mb) py = dock.top - 8.0f * s - ph;
    py = std::max(py, mt);
    const D2D1_RECT_F pr = gfx::R(px, py, px + pw, py + ph);
    g.popRect = pr;
    gfx::FillRound(g.rt.Get(), pr, 10.0f * s, B(kDockBg));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(pr, -0.5f), 9.5f * s, B(kDockBorder), 1.0f);
    const float left = px + pp, right = px + pw - pp;
    float y = py + pp;

    // Search box (typing goes here while the picker is open).
    const D2D1_RECT_F sb = gfx::R(left, y, right, y + rowH);
    g.dock.emplace_back(sb, DPickSearch);
    gfx::FillRound(g.rt.Get(), sb, 7.0f * s, B(0x23252B));
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(sb, -0.5f), 6.5f * s, B(g.pickQuery.empty() ? kDockBorder : theme::Accent), 1.0f);
    const float mcx = sb.left + 14.0f * s, mcy = (sb.top + sb.bottom) * 0.5f - 1.0f * s;
    g.rt->DrawEllipse(D2D1::Ellipse(gfx::P(mcx, mcy), 4.5f * s, 4.5f * s), B(theme::TextDim), 1.4f * s);
    g.rt->DrawLine(gfx::P(mcx + 3.3f * s, mcy + 3.3f * s), gfx::P(mcx + 7.0f * s, mcy + 7.0f * s), B(theme::TextDim), 1.4f * s);
    const D2D1_RECT_F tr = gfx::R(sb.left + 28.0f * s, sb.top, sb.right - 10.0f * s, sb.bottom);
    if (g.pickQuery.empty()) {
        gfx::Text(g.rt.Get(), g.fField.Get(), T(S::EmojiSearch), tr, B(theme::TextMuted));
    } else {
        gfx::Text(g.rt.Get(), g.fField.Get(), g.pickQuery, tr, B(theme::Text));
        const float cx = std::min(tr.left + gfx::TextWidth(g.fField.Get(), g.pickQuery) + 1.5f * s, tr.right);
        if (g.caretOn) g.rt->DrawLine(gfx::P(cx, sb.top + 8.0f * s), gfx::P(cx, sb.bottom - 8.0f * s), B(theme::Text), 1.2f * s);
    }
    y += rowH + gap;

    // Grid geometry + scroll clamp (the category row below reads the section in view).
    const float gridTop = y + cell + gap;
    const D2D1_RECT_F grid = gfx::R(left, gridTop, right, gridTop + gridH);
    const int n = static_cast<int>(g.pickItems.size());
    const bool sections = g.pickQuery.empty() && !g.pickSections.empty();
    const float content = sections ? PickSectionTop(g.pickSections.size(), s)
                                   : static_cast<float>((n + kPickCols - 1) / kPickCols) * cell;
    const float maxScroll = std::max(0.0f, content - gridH);
    g.pickScroll = std::clamp(g.pickScroll, 0.0f, maxScroll);
    if (sections && !g.pickCatPinned) {
        g.pickCat = 0;
        for (size_t i = 1; i < g.pickSections.size(); ++i)
            if (PickSectionTop(i, s) <= g.pickScroll + 1.0f) g.pickCat = static_cast<int>(i);
    }

    // Category row: Recent + catalog | GIF import | "..." (system emoji panel).
    const auto& cats = Emoji_Categories();
    const int catCount = std::min(static_cast<int>(cats.size()) + 1, 10);
    const float catW = (gridW - 2.0f * cell) / static_cast<float>(catCount);
    for (int i = 0; i < catCount; ++i) {
        const int id = DPickCat0 + i;
        const float cx = left + catW * static_cast<float>(i);
        const D2D1_RECT_F r = gfx::R(cx, y, cx + catW, y + cell);
        g.dock.emplace_back(r, id);
        const bool active = g.pickQuery.empty() && g.pickCat == i;
        if (active) {
            gfx::FillRound(g.rt.Get(), gfx::Inflate(r, -1.0f * s), 8.0f * s, B(theme::Accent, 0.16f));
            g.rt->FillRectangle(gfx::R(r.left + 7.0f * s, r.bottom - 2.0f * s, r.right - 7.0f * s, r.bottom), B(theme::Accent));
        } else if (g.dockHover == id) {
            gfx::FillRound(g.rt.Get(), gfx::Inflate(r, -1.0f * s), 8.0f * s, B(kDockHot));
        }
        const std::wstring icon = i == 0 ? std::wstring(L"\U0001F558") : cats[static_cast<size_t>(i - 1)].icon;
        if (g.fEmoji)
            g.rt->DrawText(icon.c_str(), static_cast<UINT32>(icon.size()), g.fEmoji.Get(), gfx::Inflate(r, -3.0f * s),
                           B(theme::Text, active ? 1.0f : 0.62f), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }
    const D2D1_RECT_F gif = gfx::R(right - 2.0f * cell, y, right - cell, y + cell);
    g.dock.emplace_back(gif, DGifImport);
    const bool gifHot = g.dockHover == DGifImport;
    const D2D1_RECT_F gifPill = gfx::R(gif.left + 3.0f * s, gif.top + 8.0f * s, gif.right - 3.0f * s, gif.bottom - 8.0f * s);
    if (gifHot) gfx::FillRound(g.rt.Get(), gfx::Inflate(gif, -1.0f * s), 8.0f * s, B(kDockHot));
    gfx::StrokeRound(g.rt.Get(), gifPill, 4.0f * s, B(gifHot ? theme::AccentHi : theme::TextMuted), 1.0f * s);
    gfx::Text(g.rt.Get(), g.fHint.Get(), T(S::PickerGif), gifPill, B(gifHot ? theme::AccentHi : theme::TextDim));
    const D2D1_RECT_F more = gfx::R(right - cell, y, right, y + cell);
    g.dock.emplace_back(more, DEmojiMore);
    const bool moreHot = g.dockHover == DEmojiMore;
    if (moreHot) gfx::FillRound(g.rt.Get(), gfx::Inflate(more, -1.0f * s), 8.0f * s, B(kDockHot));
    const float my = (more.top + more.bottom) * 0.5f, mx = (more.left + more.right) * 0.5f, d = 2.0f * s;
    for (int i = -1; i <= 1; ++i)
        g.rt->FillEllipse(D2D1::Ellipse(gfx::P(mx + static_cast<float>(i) * 6.0f * s, my), d, d), B(moreHot ? theme::AccentHi : theme::IconFg));
    g.rt->FillRectangle(gfx::R(left, y + cell + gap * 0.5f, right, y + cell + gap * 0.5f + 1.0f), B(kDockBorder));

    // Grid
    if (n == 0) {
        gfx::Text(g.rt.Get(), g.fHint.Get(), T(S::EmojiNoResults), grid, B(theme::TextMuted));
        return;
    }
    auto visible = [&](D2D1_RECT_F r) {  // hit rect clipped to the grid
        r.top = std::max(r.top, grid.top);
        r.bottom = std::min(r.bottom, grid.bottom);
        return r;
    };
    auto drawItems = [&](int first, int count, float top) {  // `top`: content y of the section's first row
        const int rows = (count + kPickCols - 1) / kPickCols;
        const int r0 = std::max(0, static_cast<int>((g.pickScroll - top) / cell));
        const int r1 = std::min(rows, static_cast<int>((g.pickScroll + gridH - top) / cell) + 1);
        for (int row = r0; row < r1; ++row) {
            for (int col = 0; col < kPickCols; ++col) {
                const int k = row * kPickCols + col;
                if (k >= count) break;
                const int i = first + k;
                const float ty = grid.top + top + static_cast<float>(row) * cell - g.pickScroll;
                const float tx = left + static_cast<float>(col) * cell;
                const D2D1_RECT_F r = gfx::R(tx, ty, tx + cell, ty + cell);
                const int id = DPickItem0 + i;
                g.dock.emplace_back(visible(r), id);
                const std::wstring& e = g.pickItems[static_cast<size_t>(i)];
                if (g.tool == Tool::Stamp && e == g.stamp) gfx::FillRound(g.rt.Get(), r, 8.0f * s, B(theme::Accent, 0.16f));
                else if (g.dockHover == id) gfx::FillRound(g.rt.Get(), r, 8.0f * s, B(kDockHot));
                if (g.fEmoji)
                    g.rt->DrawText(e.c_str(), static_cast<UINT32>(e.size()), g.fEmoji.Get(), r, B(theme::Text),
                                   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
        }
    };
    g.rt->PushAxisAlignedClip(grid, D2D1_ANTIALIAS_MODE_ALIASED);
    if (!sections) {
        drawItems(0, n, 0.0f);
    } else {
        float top = 0.0f;
        for (size_t i = 0; i < g.pickSections.size(); ++i) {
            const auto [first, count] = g.pickSections[i];
            const float height = head + static_cast<float>((count + kPickCols - 1) / kPickCols) * cell;
            if (top + height > g.pickScroll && top < g.pickScroll + gridH) {
                const float hy = grid.top + top - g.pickScroll;
                const std::wstring title = i == 0 ? std::wstring(T(S::EmojiRecent))
                                                  : (g_lang.load() == Lang::TR ? cats[i - 1].tr : cats[i - 1].en);
                gfx::Text(g.rt.Get(), g.fSection.Get(), title, gfx::R(left + 6.0f * s, hy + 4.0f * s, right, hy + head), B(theme::TextDim));
                drawItems(first, count, top + head);
            }
            top += height;
        }
    }
    g.rt->PopAxisAlignedClip();
    if (maxScroll > 0.0f) {
        const float bh = std::max(24.0f * s, gridH * gridH / content);
        const float by = grid.top + (gridH - bh) * (g.pickScroll / maxScroll);
        gfx::FillRound(g.rt.Get(), gfx::R(right + 2.0f * s, by, right + 5.0f * s, by + bh), 1.5f * s, B(0xFFFFFF, 0.25f));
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
    const float w = pad + btn * static_cast<float>(kToolCount + 2) + sep + btn * 5.0f + gap + copyW + pad;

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

    static constexpr Icon kToolIcons[kToolCount] = { Icon::Arrow, Icon::Square, Icon::Pen, Icon::Highlighter,
                                                     Icon::Pixelate, Icon::Text, Icon::Smiley, Icon::Step, Icon::Spotlight,
                                                     Icon::Magnifier };
    {
        const bool active = g.tool == Tool::Select, hot = g.dockHover == DSelect;
        const D2D1_RECT_F r = slot(DSelect);
        background(r, active, hot);
        icon(r, Icon::Cursor, active ? theme::Accent : (hot ? theme::AccentHi : theme::IconFg));
    }
    D2D1_RECT_F stampBtn{};
    for (int i = 0; i < kToolCount; ++i) {
        const int id = DArrow + i;
        const bool active = static_cast<int>(g.tool) == id || (id == DStamp && g.tool == Tool::Sticker);
        const bool hot = g.dockHover == id;
        const D2D1_RECT_F r = slot(id);
        if (id == DStamp) stampBtn = r;
        background(r, active || (id == DStamp && g.popover == Pop::Emoji), hot);
        icon(r, kToolIcons[i], active ? theme::Accent : (hot ? theme::AccentHi : theme::IconFg));
    }

    const D2D1_RECT_F colorBtn = slot(DColor);
    background(colorBtn, g.popover == Pop::Color, g.dockHover == DColor);
    {
        const D2D1_POINT_2F c = gfx::P((colorBtn.left + colorBtn.right) * 0.5f, (colorBtn.top + colorBtn.bottom) * 0.5f);
        const float rad = 7.5f * s;
        g.rt->FillEllipse(D2D1::Ellipse(c, rad, rad), B(g.color));
        g.rt->DrawEllipse(D2D1::Ellipse(c, rad + 2.5f * s, rad + 2.5f * s), B(0xFFFFFF, 0.22f), 1.0f);
    }
    separator();

    const bool canUndo = !g.undo.empty() || g.editing;
    {
        const D2D1_RECT_F r = slot(DUndo);
        const bool hot = g.dockHover == DUndo && canUndo;
        background(r, false, hot);
        icon(r, Icon::Undo, canUndo ? (hot ? theme::AccentHi : theme::IconFg) : theme::TextMuted);
    }
    const bool canRedo = !g.redo.empty();
    {
        const D2D1_RECT_F r = slot(DRedo);
        const bool hot = g.dockHover == DRedo && canRedo;
        background(r, false, hot);
        icon(r, Icon::Redo, canRedo ? (hot ? theme::AccentHi : theme::IconFg) : theme::TextMuted);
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

    if (g.popover == Pop::Color) DrawPopover(s, colorBtn, dock, ml, mr, mt, mb);
    else if (g.popover == Pop::Emoji) DrawPicker(s, stampBtn, dock, ml, mr, mt, mb);
    const bool popOpen = g.popover != Pop::None;
    if (popOpen && g.dockHover < DSwatch0) return;  // while a popover is open only its own buttons get tips

    // Tooltip for the hovered icon button (on the far side of an open popover).
    const std::wstring tip = TipFor(g.dockHover);
    if (tip.empty()) return;
    const bool popBelow = popOpen && g.popRect.top > dock.top;
    for (auto& d : g.dock) {
        if (d.second != g.dockHover) continue;
        const float tw = gfx::TextWidth(g.fHint.Get(), tip) + 20.0f * s, th = 28.0f * s;
        const float tx = std::clamp((d.first.left + d.first.right) * 0.5f - tw * 0.5f, ml, std::max(ml, mr - tw));
        float ty = dock.top - 8.0f * s - th;
        if (popOpen) ty = popBelow ? g.popRect.bottom + 8.0f * s : g.popRect.top - 8.0f * s - th;
        else if (ty < mt) ty = dock.bottom + 8.0f * s;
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
    if ((g.tool == Tool::Stamp || g.tool == Tool::Step || g.tool == Tool::Sticker) && InsideSel(g.mouse)) {
        Annot a;
        a.tool = g.tool;
        a.color = g.color;
        a.width = StrokePx();
        a.pts = { PF(g.mouse) };
        a.text = g.tool == Tool::Step ? std::to_wstring(NextStep()) : g.stamp;
        a.image = g.sticker;
        g.rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::IdentityMatrix(), 0.55f),
                        nullptr);
        Annot_Draw(g.rt.Get(), a, Src());
        g.rt->PopLayer();
        return;
    }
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
    // Whatever path closed the picker (click outside, Esc, tool change, pick), its grid is freed on the next frame.
    if (g.popover != Pop::Emoji && (!g.pickItems.empty() || !g.pickSections.empty())) ClosePicker();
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

// Esc / right-click / Cancel: close silently and hand focus back to the app the user was in.
void Cancel() {
    if (!g.hwnd) return;
    g.cancelled = true;
    if (!App_Headless() && g.prevFg && IsWindow(g.prevFg) && !IsIconic(g.prevFg)) SetForegroundWindow(g.prevFg);
    Overlay_Close();
}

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
    if (id >= DPickItem0) {
        const size_t i = static_cast<size_t>(id - DPickItem0);
        if (i < g.pickItems.size()) {
            g.stamp = g.pickItems[i];
            g.tool = Tool::Stamp;
            g.popover = Pop::None;
        }
    } else if (id >= DPickCat0) {
        PickJump(id - DPickCat0);
    } else if (id == DPickSearch) {
        // typing always goes to the search box while the picker is open
    } else if (id == DGifImport) {
        ImportGif();
    } else if (id == DEmojiMore) {
        g.tool = Tool::Stamp;
        g.popover = Pop::None;
        OpenEmojiPanel();
    } else if (id >= DWidth0) {
        SetLevel(kWidths[id - DWidth0]);
        g.popover = Pop::None;
    } else if (id == DPillToggle) {
        g.textPill = !g.textPill;
        if (g.editing) g.edit.pill = g.textPill;
    } else if (id == DCustomColor) {
        g.popover = Pop::None;
        Invalidate();
        PickCustomColor();
    } else if (id >= DSwatch0) {
        SetColor(kPalette[id - DSwatch0]);
        g.popover = Pop::None;
    } else if (id == DStamp) {
        EndText(true);
        if (g.tool != Tool::Sticker) g.tool = Tool::Stamp;
        if (g.popover == Pop::Emoji) g.popover = Pop::None;
        else OpenPicker();
    } else if ((id >= DArrow && id <= DMagnifier) || id == DSelect) {
        EndText(true);
        const Tool t = id == DSelect ? Tool::Select : static_cast<Tool>(id);
        g.tool = g.tool == t ? Tool::None : t;
        g.popover = Pop::None;
        if (g.tool != Tool::Select) Deselect();
    } else {
        switch (id) {
        case DColor: g.popover = g.popover == Pop::Color ? Pop::None : Pop::Color; break;
        case DUndo:  Undo(); break;
        case DRedo:  Redo(); break;
        case DOcr:   ActionOcr(OcrTarget::Editor); return;
        case DPin:   ActionPin(); return;
        case DSave:  ActionSave(); return;
        case DCopy:  ActionCopy(); return;
        case DCancel: Cancel(); return;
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
    g.popover = Pop::None;

    if (Annotating() && g.tool == Tool::Select) {
        EndText(true);
        const int handle = PickedHandleAt(p), keep = g.picked;
        Deselect();
        if (handle >= 0) {  // resize the picked layer; the drag is one undo step like a move
            g.picked = keep;
            g.handle = handle;
            SetCapture(g.hwnd);
            g.drag = Drag::Shift;
            g.grab = PF(p);
            g.dragFrom = g.annots;
        } else if (InsideSel(p)) {
            const D2D1_POINT_2F f = PF(p);
            g.picked = Annot_Pick(g.annots, f, 4.0f * SelScale());
            if (g.picked >= 0) {
                SetCapture(g.hwnd);
                g.drag = Drag::Shift;
                g.grab = f;
                g.dragFrom = g.annots;
            }
        }
        Invalidate();
        return;
    }
    if (Annotating() && g.tool != Tool::None) {
        EndText(true);
        if (g.tool == Tool::Text) {
            if (InsideSel(p)) BeginText(p);
        } else if (g.tool == Tool::Stamp) {
            if (InsideSel(p)) PlaceStamp(p);
        } else if (g.tool == Tool::Step) {
            if (InsideSel(p)) PlaceStep(p);
        } else if (g.tool == Tool::Sticker) {
            if (InsideSel(p)) PlaceSticker(p);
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
        if (!g.hasSel) UpdateHover(p);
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
    case Drag::Shift:
        if (g.picked >= 0 && g.picked < static_cast<int>(g.annots.size())) {
            // Keep the grab point inside the selection so a layer can never be dragged out of reach.
            const POINT q{ std::clamp<LONG>(p.x, g.sel.left, g.sel.right - 1), std::clamp<LONG>(p.y, g.sel.top, g.sel.bottom - 1) };
            const D2D1_POINT_2F f = PF(q);
            if (g.handle >= 0) {  // handles may sit just outside the selection, so follow the raw point
                const D2D1_POINT_2F hp = PF(p);
                if (hp.x != g.grab.x || hp.y != g.grab.y) g.shifted = true;
                if (g.shifted && g.picked < static_cast<int>(g.dragFrom.size()))
                    Annot_Resize(g.annots[static_cast<size_t>(g.picked)], g.dragFrom[static_cast<size_t>(g.picked)], g.handle, hp, 5.0f * SelScale());
            } else if (f.x != g.grab.x || f.y != g.grab.y) {
                Annot_Offset(g.annots[static_cast<size_t>(g.picked)], f.x - g.grab.x, f.y - g.grab.y);
                g.grab = f;
                g.shifted = true;
            }
        }
        break;
    case Drag::None:
        g.dockHover = DockAt(p);
        if (!g.hasSel) UpdateHover(p);
        break;
    }
    Invalidate();
}

void OnUp(POINT p) {
    if (g.drag == Drag::Shift) {  // before ReleaseCapture, whose WM_CAPTURECHANGED would end the drag early
        OnMove(p);
        if (g.shifted) PushHistory(std::move(g.dragFrom));  // one undo step per drag
        g.dragFrom.clear();
        g.dragFrom.shrink_to_fit();
        g.shifted = false;
        g.handle = -1;
        g.drag = Drag::None;
    }
    // Before ReleaseCapture: its WM_CAPTURECHANGED resets g.drag, which would turn a click into a no-op.
    if (g.drag == Drag::Create && !g.moved) {  // single click: the highlighted window / box, else the monitor
        if (g.hasHover) {
            g.sel = g.hover;
            g.hasSel = true;
        } else {
            SelectMonitorAt(p);
        }
        g.hasHover = false;
        g.drag = Drag::None;
    }
    if (g.drag == Drag::Draw) {  // same reason: finish the stroke with the release point while the drag is live
        ExtendStroke(p);
        FinishStroke();
        g.drag = Drag::None;
    }
    if (GetCapture() == g.hwnd) ReleaseCapture();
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
    if (Annotating() && g.tool == Tool::Select && g.drag != Drag::Draw) {  // resize handles of the picked layer
        const int h = g.drag == Drag::Shift ? g.handle : (g.drag == Drag::None ? PickedHandleAt(p) : -1);
        if (h >= 0) {
            if (g.annots[static_cast<size_t>(g.picked)].tool == Tool::Arrow) return IDC_SIZEALL;
            return (h % 2 == 0) ? IDC_SIZENWSE : IDC_SIZENESW;
        }
    }
    if (g.drag == Drag::Move || g.drag == Drag::Shift) return IDC_SIZEALL;
    if (g.drag == Drag::Create || g.drag == Drag::Draw) return IDC_CROSS;
    if (DockAt(p)) return IDC_HAND;
    if (InDockUi(p)) return IDC_ARROW;
    if (Annotating() && g.tool == Tool::Select)
        return InsideSel(p) && Annot_Pick(g.annots, PF(p), 4.0f * SelScale()) >= 0 ? IDC_SIZEALL : IDC_ARROW;
    if (Annotating() && g.tool == Tool::Text) return InsideSel(p) ? IDC_IBEAM : IDC_ARROW;
    if (Annotating() && (g.tool == Tool::Stamp || g.tool == Tool::Step || g.tool == Tool::Sticker))
        return InsideSel(p) ? IDC_HAND : IDC_ARROW;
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

    if (g.popover == Pop::Emoji) {
        if (vk == VK_ESCAPE) {
            if (!g.pickQuery.empty()) {
                g.pickQuery.clear();
                PickRefresh();
            } else {
                g.popover = Pop::None;
            }
            Invalidate();
            return;
        }
        if (vk == VK_RETURN) {
            if (!g.pickItems.empty()) RunDock(DPickItem0);
            return;
        }
        if (!ctrl) return;  // letters go to the search box (WM_CHAR)
    }

    const int step = shift && !ctrl ? 10 : 1;
    switch (vk) {
    case VK_ESCAPE:
        if (g.popover != Pop::None) {
            g.popover = Pop::None;
            Invalidate();
        } else if (g.picked >= 0) {
            Deselect();
            Invalidate();
        } else {
            Cancel();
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
    case 'Z':
        if (ctrl && (GetKeyState(VK_SHIFT) & 0x8000)) Redo();
        else if (ctrl) Undo();
        break;
    case 'Y': if (ctrl) Redo(); break;
    case VK_DELETE:
    case VK_BACK:
        if (g.drag == Drag::None) DeletePicked();
        break;
    case 'V': if (ctrl && Annotating()) PasteGif(); break;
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
        else if (g.popover != Pop::None) g.popover = Pop::None;
        else if (g.picked >= 0) Deselect();
        else if (g.tool != Tool::None) g.tool = Tool::None;
        else {
            Cancel();
            return 0;
        }
        Invalidate();
        return 0;
    case WM_MOUSEWHEEL: {
        if (!Annotating()) return 0;
        if (g.popover == Pop::Emoji && InRectF(g.popRect, g.mouse)) {
            g.pickScroll -= static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA * 96.0f * SelScale();
            g.pickCatPinned = false;
            Invalidate();
            return 0;
        }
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
            if (g.drag == Drag::Shift && g.shifted) PushHistory(std::move(g.dragFrom));
            g.shifted = false;
            g.handle = -1;
            g.dragFrom.clear();
            g.drag = Drag::None;
            Invalidate();
        }
        return 0;

    case WM_KEYDOWN:
        OnKey(wParam);
        return 0;

    case WM_CHAR:
        if (g.editing) TypeChar(static_cast<wchar_t>(wParam));
        else if (g.popover == Pop::Emoji && PickType(static_cast<wchar_t>(wParam))) {}
        else if (Annotating() && (g.tool == Tool::Stamp || g.popover == Pop::Emoji)) TypeStampChar(static_cast<wchar_t>(wParam));
        return 0;

    case WM_DROPFILES: {  // .gif files dropped on the overlay become stickers (placed at the drop point)
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        POINT pt{};
        DragQueryPoint(drop, &pt);
        const int added = Annotating() ? Gif_AddFromDrop(drop) : 0;
        DragFinish(drop);
        if (added) {
            SelectGif(0);
            if (InsideSel(pt)) PlaceSticker(pt);
        }
        return 0;
    }

    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;  // the first click both activates and draws / selects

    case WM_TIMER:
        if (wParam == kTimerFocus) {
            KillTimer(hwnd, kTimerFocus);
            if (GetForegroundWindow() != hwnd) App_ForceForeground(hwnd);
            return 0;
        }
        if (wParam == kTimerCaret && (g.editing || g.popover == Pop::Emoji)) {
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
        Cancel();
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
        Cancel();
        return 0;

    case WM_DESTROY: {
        KillTimer(hwnd, kTimerCaret);
        KillTimer(hwnd, kTimerFocus);
        DiscardDevice();
        g.fPill.Reset(); g.fHex.Reset(); g.fDock.Reset(); g.fHint.Reset(); g.fEmoji.Reset(); g.fField.Reset();
        g.fontScale = 0.0f;
        if (g.dib) DeleteObject(g.dib);
        g.dib = nullptr;
        g.bits = nullptr;
        g.dock.clear();
        g.dock.shrink_to_fit();
        g.annots.clear();
        g.annots.shrink_to_fit();
        g.undo.clear();
        g.undo.shrink_to_fit();
        g.redo.clear();
        g.redo.shrink_to_fit();
        Deselect();
        g.cur = Annot{};
        g.edit = Annot{};
        g.editing = false;
        g.popover = Pop::None;
        g.pendingHigh = 0;
        g.tool = Tool::None;
        g.sticker.reset();
        g.pickItems.clear();
        g.pickItems.shrink_to_fit();
        g.pickQuery.clear();
        g.pickSections.clear();
        g.pickSections.shrink_to_fit();
        Emoji_Unload();
        Gif_ReleaseFrames();
        ClearSmartDetect();
        g.prevFg = nullptr;
        g.hwnd = nullptr;
        PostMessageW(App_Host(), WM_APP_OVERLAY_DONE, g.cancelled ? 1 : 0, 0);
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
    g.cancelled = false;
    g.prevFg = GetForegroundWindow();
    if (g.prevFg) {
        DWORD pid = 0;
        GetWindowThreadProcessId(g.prevFg, &pid);
        if (pid == GetCurrentProcessId()) g.prevFg = nullptr;  // our own (hidden) main window never comes back
    }
    ScanWindows();
    g.hasSel = false;
    g.sel = RECT{};
    g.drag = Drag::None;
    g.dockHover = DNone;
    g.tool = Tool::None;
    g.popover = Pop::None;
    g.editing = false;
    g.pendingHigh = 0;
    g.wheelAcc = 0;
    g.annots.clear();
    g.undo.clear();
    g.redo.clear();
    Deselect();
    POINT cur;
    GetCursorPos(&cur);
    g.mouse = POINT{ cur.x - g.vx, cur.y - g.vy };
    UpdateHover(g.mouse);

    g.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"Owlshot Capture", WS_POPUP,
                             g.vx, g.vy, g.vw, g.vh, nullptr, nullptr, App_Instance(), nullptr);
    if (!g.hwnd) {
        ClearSmartDetect();
        DeleteObject(g.dib);
        g.dib = nullptr;
        g.bits = nullptr;
        return false;
    }
    DragAcceptFiles(g.hwnd, TRUE);
    // Windows may have moved/resized the popup for DPI reasons during creation; pin it back to the virtual screen.
    SetWindowPos(g.hwnd, HWND_TOPMOST, g.vx, g.vy, g.vw, g.vh, SWP_NOACTIVATE);
    if (!App_Headless()) ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    App_ForceForeground(g.hwnd);
    if (!App_Headless()) {
        SetTimer(g.hwnd, kTimerFocus, 60, nullptr);
    }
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
        { OverlayMode::Capture, L"capture", { DSelect, DArrow, DRect, DPen, DHighlighter, DPixelate, DText, DStamp, DStep, DSpotlight, DMagnifier, DColor, DUndo, DRedo, DOcr, DPin, DSave, DCopy } },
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
                const D2D1_POINT_2F mid = D2D1::Point2F(static_cast<float>(c.x), static_cast<float>(c.y));
                a.tool = Tool::Stamp;
                a.pts = { mid };
                a.text = L"\U0001F525";
                g.annots.push_back(a);
                a.tool = Tool::Step;
                a.text = L"1";
                a.pts = { D2D1::Point2F(mid.x - 120.0f, mid.y) };
                g.annots.push_back(a);
                a.tool = Tool::Spotlight;
                a.pts = { D2D1::Point2F(mid.x - 60.0f, mid.y - 60.0f), D2D1::Point2F(mid.x + 60.0f, mid.y + 60.0f) };
                g.annots.push_back(a);
                a.tool = Tool::Magnifier;
                a.pts = { D2D1::Point2F(mid.x + 150.0f, mid.y), D2D1::Point2F(mid.x + 200.0f, mid.y) };
                g.annots.push_back(a);
                a.tool = Tool::Text;
                a.pill = true;
                a.text = L"Owlshot \u0130\u011F";
                a.pts = { D2D1::Point2F(mid.x - 200.0f, mid.y + 100.0f) };
                g.annots.push_back(a);
                a = Annot{};
                a.tool = Tool::Sticker;
                a.width = 4.0f;
                a.pts = { D2D1::Point2F(mid.x, mid.y - 100.0f) };
                auto sticker = std::make_shared<Image>();
                sticker->w = sticker->h = 16;
                sticker->px.assign(256, 0xFF2ED573u);
                a.image = sticker;
                g.annots.push_back(a);
            }
            // Capture: paint with each popover open (color palette + custom; emoji picker at the top, jumped to a middle
            // and the last section, search hits, no results) and finally with none.
            struct Pass { Pop pop; int cat; const wchar_t* query; std::vector<int> ids; };
            std::vector<Pass> passes;
            if (m.mode == OverlayMode::Capture) {
                std::vector<int> colorIds{ DCustomColor, DPillToggle, DWidth0, DWidth0 + 3 };
                for (int i = 0; i < kPaletteCount; ++i) colorIds.push_back(DSwatch0 + i);
                std::vector<int> emojiIds{ DPickSearch, DEmojiMore, DGifImport, DPickItem0 };
                for (int i = 0; i <= static_cast<int>(Emoji_Categories().size()); ++i) emojiIds.push_back(DPickCat0 + i);
                passes.push_back({ Pop::Color, 0, L"", std::move(colorIds) });
                passes.push_back({ Pop::Emoji, 0, L"", emojiIds });
                passes.push_back({ Pop::Emoji, 3, L"", { DPickCat0 + 3 } });
                passes.push_back({ Pop::Emoji, 8, L"", { DPickCat0 + 8, DGifImport } });
                passes.push_back({ Pop::Emoji, 0, lang == Lang::TR ? L"kalp" : L"heart", { DPickItem0 } });
                passes.push_back({ Pop::Emoji, 0, L"zzzqqq", { DPickSearch } });
            }
            passes.push_back({ Pop::None, 0, L"", m.dock });
            for (auto& [pop, cat, query, ids] : passes) {
                if (pop == Pop::Emoji) {
                    OpenPicker();
                    g.pickQuery = query;
                    PickRefresh();
                    if (cat > 0) PickJump(cat);
                }
                g.popover = pop;
                Paint();
                if (pop == Pop::Emoji && !*query) {
                    // A browsed (not searched) picker shows a full viewport of emoji, and a category tab lands on its section.
                    int shown = 0;
                    for (auto& d : g.dock) shown += d.second >= DPickItem0 ? 1 : 0;
                    if (shown < kPickCols * (kPickRows - 2)) fail(ctx, L"emoji grid not filled");
                    if (g.pickCat != cat) fail(ctx, L"category tab did not jump to its section");
                }
                if (!g.rt || !g.shot) fail(ctx, L"render target / frozen bitmap not created");
                for (int id : ids) {
                    bool found = false;
                    for (auto& d : g.dock) found |= d.second == id;
                    if (!found) fail(ctx, pop == Pop::None ? L"dock button missing" : L"popover button missing");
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
                if (pop != Pop::None && !(g.popRect.right > g.popRect.left)) fail(ctx, L"popover not drawn");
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
            if (g.hwnd || g.dib || g.bits || g.rt || g.shot || g.brush || g.fDock || !g.annots.empty() || !Emoji_Categories().empty() ||
                !g.pickItems.empty() || !g.pickSections.empty())
                fail(ctx, L"resources not released on close");
        }
    }
    gfx::SetTextAudit(nullptr, nullptr);

    // New tools one by one on a clean capture: each must change the export, Undo must restore it exactly.
    // Then the Emoji picker's memory: overlay idle → picker open (full catalog scroll / category jumps / searches) → closed.
    if (Overlay_Open(OverlayMode::Capture)) {
        ++runs;
        const POINT c{ GetSystemMetrics(SM_CXSCREEN) / 2 - g.vx, GetSystemMetrics(SM_CYSCREEN) / 2 - g.vy };
        g.mouse = c;
        g.hasSel = true;
        g.sel = RECT{ c.x - 240, c.y - 160, c.x + 240, c.y + 160 };
        Paint();
        const D2D1_POINT_2F mid = D2D1::Point2F(static_cast<float>(c.x), static_cast<float>(c.y));
        const Image blank = ComposeSelection();
        auto sticker = std::make_shared<Image>();
        sticker->w = sticker->h = 16;
        sticker->px.assign(256, 0xFF2ED573u);
        struct ToolCase { const wchar_t* name; Annot a; };
        std::vector<ToolCase> cases;
        auto make = [&](Tool t, std::vector<D2D1_POINT_2F> pts, const wchar_t* text) {
            Annot a;
            a.tool = t;
            a.color = 0xFF4757;
            a.width = 4.0f;
            a.pts = std::move(pts);
            a.text = text;
            return a;
        };
        cases.push_back({ L"step badge", make(Tool::Step, { mid }, L"1") });
        cases.push_back({ L"spotlight", make(Tool::Spotlight, { D2D1::Point2F(mid.x - 60, mid.y - 40), D2D1::Point2F(mid.x + 60, mid.y + 40) }, L"") });
        cases.push_back({ L"magnifier 2x", make(Tool::Magnifier, { mid, D2D1::Point2F(mid.x + 50, mid.y) }, L"") });
        cases.push_back({ L"magnifier 3x", make(Tool::Magnifier, { mid, D2D1::Point2F(mid.x + 50, mid.y) }, L"") });
        cases.back().a.zoom = 3.0f;
        cases.push_back({ L"text pill", make(Tool::Text, { D2D1::Point2F(mid.x - 100, mid.y) }, L"Pill \u0130\u011F") });
        cases.back().a.pill = true;
        cases.push_back({ L"GIF sticker", make(Tool::Sticker, { mid }, L"") });
        cases.back().a.image = sticker;
        int toolOk = 0;
        Image plainText;
        for (ToolCase& tc : cases) {
            const std::wstring ctx = std::wstring(L"tool/") + tc.name;
            AddAnnot(Annot(tc.a));
            Paint();
            const Image with = ComposeSelection();
            if (with.Empty() || with.px == blank.px) {
                fail(ctx, L"did not render into the export");
            } else {
                ++toolOk;
            }
            Undo();
            Paint();
            if (!g.annots.empty() || ComposeSelection().px != blank.px) fail(ctx, L"undo did not restore the export");
            Redo();
            Paint();
            if (g.annots.size() != 1 || !g.redo.empty() || ComposeSelection().px != with.px) fail(ctx, L"redo did not bring the layer back");
            Undo();
            if (tc.a.tool == Tool::Text) {   // the pill must differ from the same text without background
                Annot noPill = tc.a;
                noPill.pill = false;
                AddAnnot(std::move(noPill));
                plainText = ComposeSelection();
                Undo();
                if (plainText.px == with.px) fail(ctx, L"pill background not drawn");
            }
        }
        // Several new layers together, then undo all the way back.
        for (ToolCase& tc : cases) AddAnnot(Annot(tc.a));
        Paint();
        const Image all = ComposeSelection();
        for (size_t i = 0; i < cases.size(); ++i) Undo();
        if (!g.annots.empty() || ComposeSelection().px != blank.px) fail(L"tool/all", L"undo stack did not unwind");
        for (size_t i = 0; i < cases.size(); ++i) Redo();
        if (g.annots.size() != cases.size() || ComposeSelection().px != all.px) fail(L"tool/all", L"redo stack did not rewind");
        for (int i = 0; i < 2; ++i) Undo();
        AddAnnot(Annot(cases[0].a));   // a new layer ends the redo history
        Redo();
        if (!g.redo.empty() || g.annots.size() != cases.size() - 1) fail(L"tool/all", L"new layer did not clear redo");
        g.annots.clear();
        g.undo.clear();
        g.redo.clear();
        wchar_t buf[200];

        // Select / Move tool on an emoji stamp: click picks it, drag moves it, Delete removes it, each one undo step.
        {
            const bool selOkBefore = ok;
            const wchar_t* sctx = L"tool/select";
            AddAnnot(make(Tool::Stamp, { mid }, L"\U0001F525"));
            g.tool = Tool::Select;
            Paint();
            const Image placed = ComposeSelection();
            const POINT at{ c.x, c.y }, to{ c.x + 60, c.y + 40 };
            const D2D1_POINT_2F moved = D2D1::Point2F(mid.x + 60.0f, mid.y + 40.0f);
            auto same = [](D2D1_POINT_2F a, D2D1_POINT_2F b) { return std::fabs(a.x - b.x) < 0.01f && std::fabs(a.y - b.y) < 0.01f; };
            OnDown(at);
            if (g.picked != 0 || g.drag != Drag::Shift) fail(sctx, L"click did not select the stamp");
            Paint();  // selection box drawn
            OnMove(POINT{ c.x + 30, c.y + 20 });
            OnMove(to);
            OnUp(to);
            Paint();
            const Image shifted = ComposeSelection();
            if (g.annots.size() != 1 || !same(g.annots[0].pts[0], moved)) fail(sctx, L"drag did not move the stamp");
            if (g.picked != 0) fail(sctx, L"stamp not still selected after the drag");
            if (g.undo.size() != 2 || shifted.px == placed.px) fail(sctx, L"move not recorded as one undo step / export unchanged");
            Undo();
            if (g.annots.size() != 1 || !same(g.annots[0].pts[0], mid) || ComposeSelection().px != placed.px) fail(sctx, L"undo did not restore the position");
            Redo();
            if (g.annots.size() != 1 || !same(g.annots[0].pts[0], moved) || ComposeSelection().px != shifted.px) fail(sctx, L"redo did not move it again");
            OnDown(POINT{ g.sel.left + 4, g.sel.top + 4 });  // empty space deselects, overlay stays open
            OnUp(POINT{ g.sel.left + 4, g.sel.top + 4 });
            if (g.picked != -1 || !g.hwnd) fail(sctx, L"click on empty space did not deselect");
            OnDown(to);
            OnUp(to);
            if (g.picked != 0 || g.undo.size() != 2) fail(sctx, L"click without drag added history / did not select");
            OnKey(VK_ESCAPE);
            if (g.picked != -1 || !g.hwnd) fail(sctx, L"Esc did not just deselect");
            OnDown(to);
            OnUp(to);
            OnKey(VK_DELETE);
            Paint();
            if (!g.annots.empty() || g.picked != -1 || ComposeSelection().px != blank.px) fail(sctx, L"Delete did not remove the stamp");
            Undo();
            if (g.annots.size() != 1 || !same(g.annots[0].pts[0], moved) || ComposeSelection().px != shifted.px) fail(sctx, L"undo did not bring the deleted stamp back");
            Redo();
            if (!g.annots.empty()) fail(sctx, L"redo did not delete it again");
            Undo();
            OnDown(to);
            OnUp(to);
            OnKey(VK_BACK);
            if (!g.annots.empty()) fail(sctx, L"Backspace did not delete");
            for (int i = 0; i < 3; ++i) Undo();
            if (!g.annots.empty() || !g.undo.empty() || ComposeSelection().px != blank.px) fail(sctx, L"undo stack did not unwind to blank");
            g.tool = Tool::None;
            g.redo.clear();
            swprintf_s(buf, L"  %s select tool: click selects stamp, drag moves it, Esc / empty click deselect, Delete + Backspace remove, undo / redo each step\n",
                       ok && selOkBefore ? L"ok  " : L"FAIL");
            log += buf;
        }

        // Select tool resize handles: emoji corner scales uniformly with the opposite corner anchored, a rectangle
        // corner stretches it, an arrow endpoint moves; each drag is one undo step that undo / redo restore exactly.
        {
            const bool resOkBefore = ok;
            const wchar_t* rctx = L"tool/resize";
            const float pad = 5.0f * SelScale();
            auto approx = [](float a, float b) { return std::fabs(a - b) <= 1.0f; };
            auto pt = [](D2D1_POINT_2F f) { return POINT{ std::lround(f.x), std::lround(f.y) }; };
            auto resetAll = [&]() {
                Deselect();
                g.annots.clear();
                g.undo.clear();
                g.redo.clear();
            };
            g.tool = Tool::Select;

            // Emoji: drag the bottom-right handle out by 40 px.
            AddAnnot(make(Tool::Stamp, { mid }, L"\U0001F525"));
            OnDown(c);
            OnUp(c);
            if (g.picked != 0) fail(rctx, L"click did not select the stamp");
            Paint();
            const Image smallImg = ComposeSelection();
            const D2D1_RECT_F b0 = Annot_Bounds(g.annots[0]);
            const POINT h2 = pt(Annot_Handles(g.annots[0], pad)[2]);
            OnDown(h2);
            if (g.drag != Drag::Shift || g.handle != 2) fail(rctx, L"click on the corner handle did not start a resize");
            OnMove(POINT{ h2.x + 20, h2.y + 20 });
            OnMove(POINT{ h2.x + 40, h2.y + 40 });
            OnUp(POINT{ h2.x + 40, h2.y + 40 });
            Paint();
            const Image bigImg = ComposeSelection();
            const float bigWidth = g.annots.empty() ? 0.0f : g.annots[0].width;
            const D2D1_RECT_F b1 = g.annots.empty() ? D2D1_RECT_F{} : Annot_Bounds(g.annots[0]);
            if (bigWidth <= 4.0f || b1.right - b1.left <= b0.right - b0.left + 20.0f) fail(rctx, L"handle drag did not enlarge the emoji");
            if (!approx(b1.left, b0.left) || !approx(b1.top, b0.top)) fail(rctx, L"opposite (top-left) corner did not stay anchored");
            if (g.undo.size() != 2 || bigImg.px == smallImg.px || g.picked != 0) fail(rctx, L"resize not one undo step / export unchanged / deselected");
            Undo();
            if (g.annots.size() != 1 || g.annots[0].width != 4.0f || ComposeSelection().px != smallImg.px) fail(rctx, L"undo did not restore the emoji size");
            Redo();
            if (g.annots.size() != 1 || g.annots[0].width != bigWidth || ComposeSelection().px != bigImg.px) fail(rctx, L"redo did not resize it again");
            resetAll();

            // Rectangle: drag the top-left handle 30 / 20 px outwards, bottom-right stays put.
            AddAnnot(make(Tool::Rect, { gfx::P(mid.x - 60.0f, mid.y - 40.0f), gfx::P(mid.x + 60.0f, mid.y + 40.0f) }, L""));
            OnDown(POINT{ c.x + 60, c.y });  // on the outline
            OnUp(POINT{ c.x + 60, c.y });
            if (g.picked != 0) fail(rctx, L"click on the outline did not select the rectangle");
            const POINT h0 = pt(Annot_Handles(g.annots[0], pad)[0]);
            OnDown(h0);
            OnMove(POINT{ h0.x - 30, h0.y - 20 });
            OnUp(POINT{ h0.x - 30, h0.y - 20 });
            {
                const Annot& r = g.annots[0];
                const float l = std::min(r.pts[0].x, r.pts[1].x), t = std::min(r.pts[0].y, r.pts[1].y);
                const float rr = std::max(r.pts[0].x, r.pts[1].x), bb = std::max(r.pts[0].y, r.pts[1].y);
                if (!approx(l, mid.x - 90.0f) || !approx(t, mid.y - 60.0f) || !approx(rr, mid.x + 60.0f) || !approx(bb, mid.y + 40.0f))
                    fail(rctx, L"rectangle corner drag did not resize with the opposite corner anchored");
            }
            Undo();
            if (g.annots.size() != 1 || !approx(g.annots[0].pts[0].x, mid.x - 60.0f) || !approx(g.annots[0].pts[1].y, mid.y + 40.0f))
                fail(rctx, L"undo did not restore the rectangle");
            resetAll();

            // Arrow: drag the end point; the start stays.
            AddAnnot(make(Tool::Arrow, { gfx::P(mid.x - 80.0f, mid.y), gfx::P(mid.x + 80.0f, mid.y) }, L""));
            OnDown(c);
            OnUp(c);
            if (g.picked != 0) fail(rctx, L"click did not select the arrow");
            const POINT endH = pt(Annot_Handles(g.annots[0], pad)[1]);
            OnDown(endH);
            OnMove(POINT{ endH.x - 20, endH.y + 50 });
            OnUp(POINT{ endH.x - 20, endH.y + 50 });
            if (g.annots[0].pts.size() != 2 || !approx(g.annots[0].pts[0].x, mid.x - 80.0f) || !approx(g.annots[0].pts[1].x, mid.x + 60.0f) ||
                !approx(g.annots[0].pts[1].y, mid.y + 50.0f))
                fail(rctx, L"arrow end handle did not change length / angle");
            Undo();
            if (!approx(g.annots[0].pts[1].x, mid.x + 80.0f) || !approx(g.annots[0].pts[1].y, mid.y)) fail(rctx, L"undo did not restore the arrow");
            resetAll();
            g.tool = Tool::None;
            swprintf_s(buf, L"  %s select resize: emoji corner scales (opposite corner anchored), rectangle corner, arrow endpoint, one undo / redo step each\n",
                       ok && resOkBefore ? L"ok  " : L"FAIL");
            log += buf;
        }

        swprintf_s(buf, L"  %s new tools: %d/%zu render into the export, undo / redo restore it exactly, new layer clears redo\n", toolOk == static_cast<int>(cases.size()) ? L"ok  " : L"FAIL",
                   toolOk, cases.size());
        log += buf;

        auto priv = []() {
            PROCESS_MEMORY_COUNTERS_EX pmc{};
            pmc.cb = sizeof(pmc);
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
            return static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        };
        Emoji_Unload();
        Paint();
        App_TrimMemory();
        const double idle = priv();
        double peak = idle;
        OpenPicker();
        Paint();
        const double first = priv();
        const wchar_t* queries[] = { L"", L"kalp", L"heart", L"zzzqqq" };
        for (int round = 0; round < 3; ++round) {
            OpenPicker();
            // Scroll through the whole catalog (every glyph rasterized once), then jump to each category tab.
            const float s = SelScale(), total = PickSectionTop(g.pickSections.size(), s);
            for (float y = 0.0f; y < total; y += 32.0f * s * kPickRows) {
                g.pickScroll = y;
                g.pickCatPinned = false;
                Paint();
                peak = std::max(peak, priv());
            }
            for (int cat = 0; cat <= static_cast<int>(Emoji_Categories().size()); ++cat) {
                PickJump(cat);
                Paint();
                peak = std::max(peak, priv());
            }
            for (const wchar_t* q : queries) {
                g.pickQuery = q;
                PickRefresh();
                Paint();
                peak = std::max(peak, priv());
            }
            ClosePicker();
            Paint();
        }
        // The CPU rasterizer frees its glyph caches shortly after the last frame that used them.
        const ULONGLONG t0 = GetTickCount64();
        App_TrimMemory();
        double closed = priv();
        while (closed - idle >= 2.0 && GetTickCount64() - t0 < 4000) {
            Sleep(50);
            App_TrimMemory();
            closed = priv();
        }
        const ULONGLONG settle = GetTickCount64() - t0;
        if (!g.pickItems.empty() || g.popover != Pop::None) fail(L"picker", L"grid not released on close");
        Overlay_Close();
        if (!Emoji_Categories().empty() || g.rt || g.hwnd) fail(L"picker", L"catalog / overlay not released");
        swprintf_s(buf, L"  %s Emoji picker RAM (catalog scroll) (private): overlay idle %.1f MB, first open %.1f MB (%+.1f), peak %.1f MB (%+.1f), "
                        L"closed %.1f MB (%+.1f) after %llu ms, 3 open/close rounds\n",
                   closed - idle < 2.0 ? L"ok  " : L"FAIL", idle, first, first - idle, peak, peak - idle, closed, closed - idle, settle);
        log += buf;
        if (closed - idle >= 2.0) ok = false;
    } else {
        fail(L"tools", L"could not open the capture overlay");
    }

    // Smart detect: window-rect cache built at open, inner box found on a synthetic receipt, all freed on close.
    if (Overlay_Open(OverlayMode::Capture)) {
        ++runs;
        const RECT full{ 0, 0, g.vw, g.vh };
        if (!g.winScanned) fail(L"smart-detect", L"window cache not initialised at open");
        for (const RECT& r : g.winRects) {
            RECT in{};
            if (IsRectEmpty(&r) || !IntersectRect(&in, &r, &full) || !EqualRect(&in, &r)) {
                fail(L"smart-detect", L"cached window rect empty or off-screen");
                break;
            }
        }
        const POINT c{ GetSystemMetrics(SM_CXSCREEN) / 2 - g.vx, GetSystemMetrics(SM_CYSCREEN) / 2 - g.vy };
        const RECT win{ c.x - 300, c.y - 200, c.x + 300, c.y + 200 }, box{ c.x - 120, c.y - 80, c.x + 120, c.y + 80 };
        auto put = [&](int x, int y, uint32_t v) { g.bits[static_cast<size_t>(y) * static_cast<size_t>(g.vw) + static_cast<size_t>(x)] = v; };
        for (int y = win.top; y < win.bottom; ++y)
            for (int x = win.left; x < win.right; ++x) {
                const bool inBox = x >= box.left && x < box.right && y >= box.top && y < box.bottom;
                const bool border = inBox && (x == box.left || x == box.right - 1 || y == box.top || y == box.bottom - 1);
                put(x, y, border ? 0x808080u : inBox ? 0xFFFFFFu : 0xF0F0F0u);
            }
        for (int i = 0; i < 12; ++i)  // "text" strokes inside the receipt must not be taken for its edges
            for (int y = c.y - 30; y < c.y - 18; ++y) put(c.x - 90 + i * 14, y, 0x202020u);
        g.winRects.assign(1, win);
        g.boxCache.clear();
        const RECT got = DetectBox(POINT{ c.x + 3, c.y + 5 }, win);
        if (std::abs(got.left - box.left) > 2 || std::abs(got.top - box.top) > 2 || std::abs(got.right - box.right) > 2 || std::abs(got.bottom - box.bottom) > 2)
            fail(L"smart-detect", L"inner box (receipt) not detected");
        UpdateHover(POINT{ c.x, c.y + 40 });
        if (!g.hasHover || !EqualRect(&g.hover, &got)) fail(L"smart-detect", L"hover does not pick the inner box");
        UpdateHover(POINT{ win.left + 20, win.top + 20 });
        if (!g.hasHover || !EqualRect(&g.hover, &win)) fail(L"smart-detect", L"hover outside the box does not pick the window");
        g.drag = Drag::Create;  // single click (no move) selects the highlighted rect, with real mouse capture
        g.hasSel = true;
        g.moved = false;
        g.sel = RECT{ win.left + 20, win.top + 20, win.left + 20, win.top + 20 };
        SetCapture(g.hwnd);
        OnUp(POINT{ win.left + 20, win.top + 20 });
        if (!g.hasSel || !EqualRect(&g.sel, &win)) fail(L"smart-detect", L"single click does not select the highlight");
        Paint();
        Overlay_Close();
        if (g.winScanned || !g.winRects.empty() || g.winRects.capacity() != 0 || !g.boxCache.empty() || g.hasHover || g.prevFg)
            fail(L"smart-detect", L"cache not cleared on close");
        wchar_t sd[160];
        swprintf_s(sd, L"  %s smart-detect: window cache init/clear, receipt box, hover + single-click select\n", ok ? L"ok  " : L"FAIL");
        log += sd;
    } else {
        fail(L"smart-detect", L"could not open the capture overlay");
    }

    g_lang.store(savedLang);
    wchar_t line[256];
    swprintf_s(line, L"  %s overlay: %d opens (capture dock + all tools, color + Emoji pickers, color picker, video dock, OCR; EN+TR), all released\n",
               ok ? L"ok  " : L"FAIL", runs);
    log += line;
    return ok;
}
