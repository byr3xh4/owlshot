#include "video_preview_window.h"
#include "app.h"
#include "gfx.h"
#include "icons.h"
#include "localization.h"
#include "theme.h"

#include <windowsx.h>
#include <d3d11_4.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <mfmediaengine.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <oleidl.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <string>

#ifdef GetCurrentTime  // winbase.h macro collides with IMFMediaEngine::GetCurrentTime
#undef GetCurrentTime
#endif

namespace {

constexpr wchar_t kClass[] = L"Owlshot.VideoPreview";
constexpr UINT WM_PV_EVENT = WM_APP + 40;  // wParam = MF_MEDIA_ENGINE_EVENT (posted from MF threads)
constexpr UINT_PTR kTimerFrame = 1;
constexpr UINT kFrameMs = 15;
constexpr uint32_t kBg = 0x121316;
constexpr uint32_t kBtn = 0x1E2024;
constexpr uint32_t kBtnHot = 0x272A30;
constexpr uint32_t kEdge = 0x2A2C32;
constexpr uint32_t kDanger = 0xFF4757;

enum Hit : int { HNone = 0, HPlay, HMute, HTimeline, HCopy, HFolder, HDelete, HClose };

// Media engine events arrive on Media Foundation worker threads: forward them to the window.
class Notify final : public IMFMediaEngineNotify {
public:
    explicit Notify(HWND h) : hwnd_(h) {}
    void Detach() { hwnd_.store(nullptr); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify)) {
            *ppv = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR, DWORD) override {
        if (HWND h = hwnd_.load()) PostMessageW(h, WM_PV_EVENT, event, 0);
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{ 1 };
    std::atomic<HWND> hwnd_;
};

struct State {
    HWND hwnd = nullptr;
    std::wstring path;
    float s = 1.0f;
    int cw = 0, ch = 0;
    D2D1_RECT_F box{}, video{}, playR{}, muteR{}, timeR{}, trackR{}, copyR{}, folderR{}, deleteR{}, closeR{};

    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> br;
    ComPtr<ID2D1Bitmap> frame;
    ComPtr<IDWriteTextFormat> fBtn, fTime, fMsg;

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IMFDXGIDeviceManager> mgr;
    UINT token = 0;
    ComPtr<IMFMediaEngine> engine;
    Notify* notify = nullptr;
    ComPtr<ID3D11Texture2D> tex, staging;
    UINT texW = 0, texH = 0;
    bool mf = false;

    double duration = 0.0;
    bool error = false;
    bool scrubbing = false;
    double scrubTime = 0.0;
    int hover = HNone;
    int pressed = HNone;
    bool tracking = false;
};
State g;

ID2D1SolidColorBrush* B(uint32_t rgb, float a = 1.0f) {
    g.br->SetColor(gfx::C(rgb, a));
    return g.br.Get();
}

std::wstring Clock(double sec) {
    if (!(sec > 0.0)) sec = 0.0;
    const long long t = static_cast<long long>(sec);
    wchar_t buf[24];
    if (t >= 3600) swprintf_s(buf, L"%lld:%02lld:%02lld", t / 3600, (t / 60) % 60, t % 60);
    else swprintf_s(buf, L"%02lld:%02lld", t / 60, t % 60);
    return buf;
}

// ---------------------------------------------------------------- layout

void Layout(int videoW, int videoH) {
    const float s = g.s;
    const float aspect = videoW > 0 && videoH > 0 ? static_cast<float>(videoW) / static_cast<float>(videoH) : 16.0f / 9.0f;
    float dw = 960.0f, dh = dw / aspect;
    if (dh > 540.0f) {
        dh = 540.0f;
        dw = dh * aspect;
    }
    if (dw < 240.0f) {  // very tall recordings
        dw = 240.0f;
        dh = dw / aspect;
    }
    const float pad = 16.0f, boxW = std::max(dw, 620.0f), boxH = std::max(dh, 160.0f);
    g.box = gfx::R(pad * s, pad * s, (pad + boxW) * s, (pad + boxH) * s);
    const float vx = g.box.left + (boxW - dw) * 0.5f * s, vy = g.box.top + (boxH - dh) * 0.5f * s;
    g.video = gfx::R(std::round(vx), std::round(vy), std::round(vx + dw * s), std::round(vy + dh * s));

    const float cy = g.box.bottom + 10.0f * s, btn = 36.0f * s;
    g.playR = gfx::R(g.box.left, cy, g.box.left + btn, cy + btn);
    g.muteR = gfx::R(g.box.right - btn, cy, g.box.right, cy + btn);
    g.timeR = gfx::R(g.playR.right + 10.0f * s, cy, g.playR.right + 130.0f * s, cy + btn);
    g.trackR = gfx::R(g.timeR.right + 6.0f * s, cy, g.muteR.left - 12.0f * s, cy + btn);

    const float ay = cy + btn + 16.0f * s, ah = 40.0f * s, gap = 10.0f * s;
    const float copyW = gfx::TextWidth(g.fBtn.Get(), T(S::PvCopy)) + 58.0f * s;
    const float folderW = gfx::TextWidth(g.fBtn.Get(), T(S::PvOpenFolder)) + 56.0f * s;
    const float delW = gfx::TextWidth(g.fBtn.Get(), T(S::PvDelete)) + 32.0f * s;
    const float closeW = gfx::TextWidth(g.fBtn.Get(), T(S::PvClose)) + 32.0f * s;
    g.copyR = gfx::R(g.box.left, ay, g.box.left + copyW, ay + ah);
    g.folderR = gfx::R(g.copyR.right + gap, ay, g.copyR.right + gap + folderW, ay + ah);
    g.closeR = gfx::R(g.box.right - closeW, ay, g.box.right, ay + ah);
    g.deleteR = gfx::R(g.closeR.left - gap - delW, ay, g.closeR.left - gap, ay + ah);

    g.cw = static_cast<int>(std::ceil(g.box.right + pad * s));
    g.ch = static_cast<int>(std::ceil(ay + ah + pad * s));
}

void EnsureFonts() {
    if (g.fBtn) return;
    g.fBtn = gfx::Font(13.5f * g.s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g.fTime = gfx::Font(12.5f * g.s, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g.fMsg = gfx::Font(14.0f * g.s, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
}

int HitAt(POINT p) {
    const float x = static_cast<float>(p.x), y = static_cast<float>(p.y);
    if (gfx::Contains(g.playR, x, y)) return HPlay;
    if (gfx::Contains(g.muteR, x, y)) return HMute;
    if (gfx::Contains(g.trackR, x, y)) return HTimeline;
    if (gfx::Contains(g.copyR, x, y)) return HCopy;
    if (gfx::Contains(g.folderR, x, y)) return HFolder;
    if (gfx::Contains(g.deleteR, x, y)) return HDelete;
    if (gfx::Contains(g.closeR, x, y)) return HClose;
    return HNone;
}

void Invalidate() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- media

void ReleaseMedia() {
    if (g.hwnd) KillTimer(g.hwnd, kTimerFrame);
    if (g.notify) g.notify->Detach();
    if (g.engine) {
        g.engine->Shutdown();  // releases the file handle and every decoder resource
        g.engine.Reset();
    }
    if (g.notify) {
        g.notify->Release();
        g.notify = nullptr;
    }
    g.frame.Reset();
    g.tex.Reset();
    g.staging.Reset();
    g.texW = g.texH = 0;
    g.mgr.Reset();
    if (g.ctx) g.ctx->ClearState();
    g.ctx.Reset();
    g.dev.Reset();
    if (g.mf) {
        MFShutdown();
        g.mf = false;
    }
}

bool InitMedia() {
    if (FAILED(MFStartup(MF_VERSION))) return false;
    g.mf = true;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
    if (FAILED(hr)) return false;
    ComPtr<ID3D11Multithread> mt;
    if (SUCCEEDED(g.ctx.As(&mt))) mt->SetMultithreadProtected(TRUE);
    if (FAILED(MFCreateDXGIDeviceManager(&g.token, &g.mgr)) || FAILED(g.mgr->ResetDevice(g.dev.Get(), g.token))) return false;

    ComPtr<IMFMediaEngineClassFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return false;
    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 3))) return false;
    g.notify = new Notify(g.hwnd);
    attrs->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, g.mgr.Get());
    attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, g.notify);
    attrs->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
    if (FAILED(factory->CreateInstance(0, attrs.Get(), &g.engine))) return false;

    BSTR url = SysAllocString(g.path.c_str());
    if (!url) return false;
    g.engine->SetAutoPlay(TRUE);
    hr = g.engine->SetSource(url);
    SysFreeString(url);
    if (FAILED(hr)) return false;
    SetTimer(g.hwnd, kTimerFrame, kFrameMs, nullptr);
    return true;
}

bool EnsureFrameTargets() {
    const UINT w = static_cast<UINT>(g.video.right - g.video.left), h = static_cast<UINT>(g.video.bottom - g.video.top);
    if (g.tex && g.texW == w && g.texH == h) return true;
    if (!w || !h) return false;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.tex))) return false;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.staging))) return false;
    g.texW = w;
    g.texH = h;
    g.frame.Reset();
    return true;
}

// Pulls a new decoded frame (already scaled to the display size by the engine) into the D2D bitmap.
void PullFrame() {
    if (!g.engine || !g.rt) return;
    LONGLONG pts = 0;
    if (g.engine->OnVideoStreamTick(&pts) != S_OK) return;
    if (!EnsureFrameTargets()) return;
    const RECT dst{ 0, 0, static_cast<LONG>(g.texW), static_cast<LONG>(g.texH) };
    const MFARGB black{ 0, 0, 0, 255 };
    if (FAILED(g.engine->TransferVideoFrame(g.tex.Get(), nullptr, &dst, &black))) return;
    g.ctx->CopyResource(g.staging.Get(), g.tex.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(g.ctx->Map(g.staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return;
    if (!g.frame) {
        const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        g.rt->CreateBitmap(D2D1::SizeU(g.texW, g.texH), bp, &g.frame);
    }
    if (g.frame) g.frame->CopyFromMemory(nullptr, map.pData, map.RowPitch);
    g.ctx->Unmap(g.staging.Get(), 0);
    Invalidate();
}

double CurrentTime() {
    if (g.scrubbing) return g.scrubTime;
    return g.engine ? g.engine->GetCurrentTime() : 0.0;
}

void SeekTo(double t) {
    if (!g.engine || !(g.duration > 0.0)) return;
    t = std::clamp(t, 0.0, g.duration);
    g.scrubTime = t;
    g.engine->SetCurrentTime(t);
    Invalidate();
}

void SeekToX(float x) {
    const float f = std::clamp((x - g.trackR.left) / std::max(1.0f, g.trackR.right - g.trackR.left), 0.0f, 1.0f);
    SeekTo(static_cast<double>(f) * g.duration);
}

void TogglePlay() {
    if (!g.engine) return;
    if (g.engine->IsEnded()) g.engine->SetCurrentTime(0.0);
    if (g.engine->IsPaused()) g.engine->Play();
    else g.engine->Pause();
    Invalidate();
}

void ToggleMute() {
    if (!g.engine) return;
    g.engine->SetMuted(!g.engine->GetMuted());
    Invalidate();
}

// ---------------------------------------------------------------- actions

void CopyVideo() {
    const size_t chars = g.path.size() + 2;  // path + double NUL terminator
    const SIZE_T bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
    HGLOBAL drop = GlobalAlloc(GHND, bytes);
    if (!drop) return;
    if (auto* df = static_cast<DROPFILES*>(GlobalLock(drop))) {
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        std::memcpy(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES), g.path.c_str(), g.path.size() * sizeof(wchar_t));
        GlobalUnlock(drop);
    }
    HGLOBAL effect = GlobalAlloc(GHND, sizeof(DWORD));
    if (effect) {
        if (auto* e = static_cast<DWORD*>(GlobalLock(effect))) {
            *e = DROPEFFECT_COPY;
            GlobalUnlock(effect);
        }
    }
    bool ok = false;
    for (int i = 0; i < 10 && !ok; ++i) {
        ok = OpenClipboard(App_Host()) != FALSE;
        if (!ok) Sleep(15);
    }
    if (!ok) {
        GlobalFree(drop);
        if (effect) GlobalFree(effect);
        App_Toast(T(S::PvCopy), T(S::ToastClipboardFailed));
        return;
    }
    EmptyClipboard();
    ok = SetClipboardData(CF_HDROP, drop) != nullptr;
    if (!ok) GlobalFree(drop);
    if (effect) {
        const UINT fmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
        if (!fmt || !SetClipboardData(fmt, effect)) GlobalFree(effect);
    }
    CloseClipboard();
    if (ok) App_Toast(T(S::ToastCopiedTitle), T(S::PvCopiedText));
    else App_Toast(T(S::PvCopy), T(S::ToastClipboardFailed));
}

void OpenFolder() {
    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(g.path.c_str())) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
    }
}

void DeleteVideo() {
    ReleaseMedia();  // the engine holds the file open
    std::wstring from = g.path;
    from.push_back(L'\0');  // SHFileOperation wants a double-NUL list
    SHFILEOPSTRUCTW op{};
    op.hwnd = g.hwnd;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;  // to the Recycle Bin
    if (SHFileOperationW(&op) != 0 && !DeleteFileW(g.path.c_str())) App_Toast(T(S::PvDelete), T(S::PvDeleteFailed));
    DestroyWindow(g.hwnd);
}

void Run(int id) {
    switch (id) {
    case HPlay:   TogglePlay(); break;
    case HMute:   ToggleMute(); break;
    case HCopy:   CopyVideo(); break;
    case HFolder: OpenFolder(); break;
    case HDelete: DeleteVideo(); break;
    case HClose:  DestroyWindow(g.hwnd); break;
    default: break;
    }
}

// ---------------------------------------------------------------- drawing

void DrawButton(const D2D1_RECT_F& r, int id, const wchar_t* text, Icon icon, bool primary) {
    const float s = g.s;
    const bool hot = g.hover == id;
    if (primary) {
        gfx::FillRound(g.rt.Get(), r, 8.0f * s, B(theme::Mint, hot ? 0.88f : 1.0f));
    } else {
        gfx::FillRound(g.rt.Get(), r, 8.0f * s, B(hot ? kBtnHot : kBtn));
        gfx::StrokeRound(g.rt.Get(), gfx::Inflate(r, -0.5f), 7.5f * s, B(kEdge), 1.0f);
    }
    const uint32_t fg = primary ? 0x0B1F17 : (id == HDelete && hot ? kDanger : theme::IconFg);
    float textLeft = r.left;
    if (primary || id == HFolder) {
        const float is = 9.0f * s, ix = r.left + 14.0f * s, iy = (r.top + r.bottom) * 0.5f;
        DrawIcon(g.rt.Get(), icon, gfx::R(ix, iy - is, ix + is * 2.0f, iy + is), B(fg), 1.6f * s);
        textLeft = ix + is * 2.0f;
    }
    gfx::Text(g.rt.Get(), g.fBtn.Get(), text, gfx::R(textLeft, r.top, r.right - (textLeft > r.left ? 8.0f * s : 0.0f), r.bottom), B(fg));
}

void Paint() {
    if (!g.rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            gfx::kTargetType, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        if (FAILED(gfx::D2D()->CreateHwndRenderTarget(
                props, D2D1::HwndRenderTargetProperties(g.hwnd, D2D1::SizeU(static_cast<UINT32>(g.cw), static_cast<UINT32>(g.ch))), &g.rt)))
            return;
        g.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (FAILED(g.rt->CreateSolidColorBrush(gfx::C(kBg), &g.br))) {
            g.rt.Reset();
            return;
        }
        g.frame.Reset();
    }
    const float s = g.s;
    g.rt->BeginDraw();
    g.rt->Clear(gfx::C(kBg));

    gfx::FillRound(g.rt.Get(), g.box, 10.0f * s, B(0x000000));
    if (g.frame) {
        g.rt->DrawBitmap(g.frame.Get(), g.video, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    } else if (g.error) {
        gfx::Text(g.rt.Get(), g.fMsg.Get(), T(S::PvPlayError), g.box, B(theme::TextDim));
    }
    gfx::StrokeRound(g.rt.Get(), gfx::Inflate(g.box, -0.5f), 9.5f * s, B(kEdge), 1.0f);

    // Play / pause.
    const bool playing = g.engine && !g.engine->IsPaused() && !g.engine->IsEnded();
    {
        const bool hot = g.hover == HPlay;
        gfx::FillRound(g.rt.Get(), g.playR, 8.0f * s, B(hot ? kBtnHot : kBtn));
        const float cx = (g.playR.left + g.playR.right) * 0.5f, cy = (g.playR.top + g.playR.bottom) * 0.5f;
        if (playing) {
            const float bw = 3.5f * s, bh = 13.0f * s, gx = 2.5f * s;
            gfx::FillRound(g.rt.Get(), gfx::R(cx - gx - bw, cy - bh * 0.5f, cx - gx, cy + bh * 0.5f), 1.0f * s, B(theme::Text));
            gfx::FillRound(g.rt.Get(), gfx::R(cx + gx, cy - bh * 0.5f, cx + gx + bw, cy + bh * 0.5f), 1.0f * s, B(theme::Text));
        } else {
            ComPtr<ID2D1PathGeometry> tri;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(gfx::D2D()->CreatePathGeometry(&tri)) && SUCCEEDED(tri->Open(&sink))) {
                sink->BeginFigure(gfx::P(cx - 4.5f * s, cy - 7.0f * s), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(gfx::P(cx + 7.0f * s, cy));
                sink->AddLine(gfx::P(cx - 4.5f * s, cy + 7.0f * s));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                g.rt->FillGeometry(tri.Get(), B(theme::Text));
            }
        }
    }

    // MM:SS / MM:SS
    const double cur = CurrentTime();
    gfx::Text(g.rt.Get(), g.fTime.Get(), Clock(cur) + L" / " + Clock(g.duration), g.timeR, B(theme::TextDim));

    // Scrubber.
    {
        const float ty = (g.trackR.top + g.trackR.bottom) * 0.5f, th = 4.0f * s;
        const D2D1_RECT_F track = gfx::R(g.trackR.left, ty - th * 0.5f, g.trackR.right, ty + th * 0.5f);
        gfx::FillRound(g.rt.Get(), track, th * 0.5f, B(kEdge));
        const float f = g.duration > 0.0 ? static_cast<float>(std::clamp(cur / g.duration, 0.0, 1.0)) : 0.0f;
        const float x = track.left + (track.right - track.left) * f;
        if (x > track.left) gfx::FillRound(g.rt.Get(), gfx::R(track.left, track.top, x, track.bottom), th * 0.5f, B(theme::Accent));
        const float kr = (g.hover == HTimeline || g.scrubbing ? 7.0f : 6.0f) * s;
        g.rt->FillEllipse(D2D1::Ellipse(gfx::P(x, ty), kr, kr), B(theme::Text));
    }

    // Mute.
    {
        const bool hot = g.hover == HMute;
        const bool muted = g.engine && g.engine->GetMuted();
        gfx::FillRound(g.rt.Get(), g.muteR, 8.0f * s, B(hot ? kBtnHot : kBtn));
        const float is = 9.5f * s, mx = (g.muteR.left + g.muteR.right) * 0.5f, my = (g.muteR.top + g.muteR.bottom) * 0.5f;
        const uint32_t col = muted ? theme::Accent : (hot ? theme::AccentHi : theme::IconFg);
        DrawIcon(g.rt.Get(), Icon::Speaker, gfx::R(mx - is, my - is, mx + is, my + is), B(col), 1.5f * s);
        if (muted)
            g.rt->DrawLine(gfx::P(mx - is * 0.85f, my - is * 0.85f), gfx::P(mx + is * 0.85f, my + is * 0.85f), B(col), 1.6f * s,
                           gfx::RoundStroke());
    }

    // Action bar.
    DrawButton(g.copyR, HCopy, T(S::PvCopy), Icon::Clipboard, true);
    DrawButton(g.folderR, HFolder, T(S::PvOpenFolder), Icon::Folder, false);
    DrawButton(g.deleteR, HDelete, T(S::PvDelete), Icon::Close, false);
    DrawButton(g.closeR, HClose, T(S::PvClose), Icon::Close, false);

    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        g.frame.Reset();
        g.br.Reset();
        g.rt.Reset();
    }
}

// ---------------------------------------------------------------- window

void UpdateTitle() {
    if (!g.hwnd) return;
    const size_t slash = g.path.find_last_of(L"\\/");
    std::wstring title = std::wstring(T(S::PvTitle)) + L"  —  " + (slash == std::wstring::npos ? g.path : g.path.substr(slash + 1));
    SetWindowTextW(g.hwnd, title.c_str());
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PV_EVENT:
        switch (static_cast<DWORD>(wParam)) {
        case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
        case MF_MEDIA_ENGINE_EVENT_DURATIONCHANGE:
            if (g.engine) {
                const double d = g.engine->GetDuration();
                g.duration = std::isfinite(d) ? d : 0.0;
            }
            break;
        case MF_MEDIA_ENGINE_EVENT_ERROR:
            g.error = true;
            break;
        default:
            break;
        }
        Invalidate();
        return 0;

    case WM_TIMER:
        if (wParam == kTimerFrame) {
            PullFrame();
            if (g.engine && !g.engine->IsPaused()) Invalidate();  // keeps the clock and scrubber moving
        }
        return 0;

    case WM_MOUSEMOVE: {
        const POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (!g.tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            g.tracking = TrackMouseEvent(&tme) != FALSE;
        }
        if (g.scrubbing) SeekToX(static_cast<float>(p.x));
        const int h = HitAt(p);
        if (h != g.hover) {
            g.hover = h;
            Invalidate();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        if (g.hover != HNone) {
            g.hover = HNone;
            Invalidate();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        g.pressed = HitAt(p);
        SetCapture(hwnd);
        if (g.pressed == HTimeline && g.duration > 0.0) {
            g.scrubbing = true;
            SeekToX(static_cast<float>(p.x));
        } else if (gfx::Contains(g.box, static_cast<float>(p.x), static_cast<float>(p.y))) {
            TogglePlay();  // click the video to play / pause
            g.pressed = HNone;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (GetCapture() == hwnd) ReleaseCapture();
        if (g.scrubbing) {
            g.scrubbing = false;
            Invalidate();
        } else if (g.pressed != HNone && g.pressed == HitAt(p)) {
            const int id = g.pressed;
            g.pressed = HNone;
            Run(id);
            return 0;
        }
        g.pressed = HNone;
        return 0;
    }
    case WM_CAPTURECHANGED:
        g.scrubbing = false;
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            SetCursor(LoadCursorW(nullptr, HitAt(p) != HNone ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_KEYDOWN: {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        switch (wParam) {
        case VK_ESCAPE: DestroyWindow(hwnd); break;
        case VK_SPACE:  TogglePlay(); break;
        case VK_LEFT:   SeekTo(CurrentTime() - 5.0); break;
        case VK_RIGHT:  SeekTo(CurrentTime() + 5.0); break;
        case 'M':       ToggleMute(); break;
        case 'C':       if (ctrl) CopyVideo(); break;
        case VK_DELETE: DeleteVideo(); break;
        default: break;
        }
        return 0;
    }

    case WM_DPICHANGED:
        return 0;  // fixed layout for the monitor it opened on
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        ReleaseMedia();
        g.br.Reset();
        g.rt.Reset();
        g.fBtn.Reset();
        g.fTime.Reset();
        g.fMsg.Reset();
        g.hwnd = nullptr;
        g.path.clear();
        g.path.shrink_to_fit();
        g.duration = 0.0;
        g.error = g.scrubbing = g.tracking = false;
        g.hover = g.pressed = HNone;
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

void Preview_Show(const std::wstring& mp4Path, int videoW, int videoH) {
    Preview_Close();
    if (!RegisterOnce()) return;

    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    g.s = static_cast<float>(dx) / 96.0f;
    g.path = mp4Path;
    EnsureFonts();
    Layout(videoW, videoH);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr{ 0, 0, g.cw, g.ch };
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, dx);
    const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    const RECT& work = mi.rcWork;
    const int x = work.left + std::max(0L, ((work.right - work.left) - ww) / 2);
    const int y = work.top + std::max(0L, ((work.bottom - work.top) - wh) / 2);

    g.hwnd = CreateWindowExW(0, kClass, L"Owlshot", style, x, y, ww, wh, nullptr, nullptr, App_Instance(), nullptr);
    if (!g.hwnd) return;
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(g.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const COLORREF caption = RGB((kBg >> 16) & 0xFF, (kBg >> 8) & 0xFF, kBg & 0xFF);
    DwmSetWindowAttribute(g.hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    // Windows may have resized us for DPI during creation: restore the exact client size.
    SetWindowPos(g.hwnd, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    UpdateTitle();
    if (!InitMedia()) g.error = true;
    if (!App_Headless()) ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    App_ForceForeground(g.hwnd);
}

bool Preview_IsOpen() { return g.hwnd != nullptr; }

void Preview_Close() {
    if (g.hwnd) DestroyWindow(g.hwnd);
}

void Preview_Refresh() {
    if (!g.hwnd) return;
    UpdateTitle();
    Layout(static_cast<int>(g.video.right - g.video.left), static_cast<int>(g.video.bottom - g.video.top));  // button widths follow the language
    Invalidate();
}
