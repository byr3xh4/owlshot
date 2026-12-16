#include "image_utils.h"
#include "gdiplus_inc.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <cstring>
#include <cwchar>
#include <memory>

namespace {

bool PngClsid(CLSID& out) {
    UINT num = 0, size = 0;
    if (Gdiplus::GetImageEncodersSize(&num, &size) != Gdiplus::Ok || size == 0) return false;
    std::unique_ptr<BYTE[]> buf(new BYTE[size]);
    auto* enc = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.get());
    if (Gdiplus::GetImageEncoders(num, size, enc) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(enc[i].MimeType, L"image/png") == 0) {
            out = enc[i].Clsid;
            return true;
        }
    }
    return false;
}

HGLOBAL MakeDib(const Image& img) {
    const SIZE_T rowBytes = static_cast<SIZE_T>(img.w) * 4;
    const SIZE_T total = sizeof(BITMAPINFOHEADER) + rowBytes * static_cast<SIZE_T>(img.h);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, total);
    if (!mem) return nullptr;
    auto* p = static_cast<BYTE*>(GlobalLock(mem));
    if (!p) {
        GlobalFree(mem);
        return nullptr;
    }
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih);
    bih.biWidth = img.w;
    bih.biHeight = img.h;  // bottom-up, the most compatible CF_DIB layout
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = static_cast<DWORD>(rowBytes * img.h);
    std::memcpy(p, &bih, sizeof(bih));
    BYTE* bits = p + sizeof(bih);
    for (int y = 0; y < img.h; ++y)
        std::memcpy(bits + rowBytes * (img.h - 1 - y), img.px.data() + static_cast<size_t>(y) * img.w, rowBytes);
    GlobalUnlock(mem);
    return mem;
}

HGLOBAL MakePng(const Image& img) {
    CLSID clsid;
    if (!PngClsid(clsid)) return nullptr;
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return nullptr;
    HGLOBAL out = nullptr;
    {
        Gdiplus::Bitmap bmp(img.w, img.h, img.w * 4, PixelFormat32bppARGB,
                            reinterpret_cast<BYTE*>(const_cast<uint32_t*>(img.px.data())));
        if (bmp.Save(stream, &clsid, nullptr) == Gdiplus::Ok) {
            STATSTG st{};
            HGLOBAL src = nullptr;
            if (SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)) && SUCCEEDED(GetHGlobalFromStream(stream, &src))) {
                SIZE_T n = static_cast<SIZE_T>(st.cbSize.QuadPart);
                out = GlobalAlloc(GMEM_MOVEABLE, n);
                if (out) {
                    void* d = GlobalLock(out);
                    void* s = GlobalLock(src);
                    if (d && s) std::memcpy(d, s, n);
                    if (s) GlobalUnlock(src);
                    if (d) GlobalUnlock(out);
                    if (!d || !s) {
                        GlobalFree(out);
                        out = nullptr;
                    }
                }
            }
        }
    }
    stream->Release();
    return out;
}

bool OpenClipboardRetry(HWND owner) {
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(owner)) return true;
        Sleep(15);
    }
    return false;
}

} // namespace

Image Image_Crop(const uint32_t* src, int srcW, int srcH, RECT r) {
    Image img;
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    if (r.right > srcW) r.right = srcW;
    if (r.bottom > srcH) r.bottom = srcH;
    if (!src || r.right <= r.left || r.bottom <= r.top) return img;
    img.w = r.right - r.left;
    img.h = r.bottom - r.top;
    img.px.resize(static_cast<size_t>(img.w) * img.h);
    for (int y = 0; y < img.h; ++y) {
        const uint32_t* s = src + static_cast<size_t>(r.top + y) * srcW + r.left;
        uint32_t* d = img.px.data() + static_cast<size_t>(y) * img.w;
        for (int x = 0; x < img.w; ++x) d[x] = s[x] | 0xFF000000u;
    }
    return img;
}

bool Clipboard_SetImage(HWND owner, const Image& img) {
    if (img.Empty()) return false;
    HGLOBAL dib = MakeDib(img);
    if (!dib) return false;
    HGLOBAL png = MakePng(img);
    if (!OpenClipboardRetry(owner)) {
        GlobalFree(dib);
        if (png) GlobalFree(png);
        return false;
    }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_DIB, dib) != nullptr;
    if (!ok) GlobalFree(dib);
    if (png) {
        UINT fmt = RegisterClipboardFormatW(L"PNG");
        if (!fmt || !SetClipboardData(fmt, png)) GlobalFree(png);
    }
    CloseClipboard();
    return ok;
}

bool Clipboard_SetText(HWND owner, const std::wstring& text) {
    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    void* p = GlobalLock(mem);
    if (!p) {
        GlobalFree(mem);
        return false;
    }
    std::memcpy(p, text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!OpenClipboardRetry(owner)) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    if (!ok) GlobalFree(mem);
    CloseClipboard();
    return ok;
}

bool Image_SavePng(const Image& img, const std::wstring& path) {
    if (img.Empty()) return false;
    CLSID clsid;
    if (!PngClsid(clsid)) return false;
    Gdiplus::Bitmap bmp(img.w, img.h, img.w * 4, PixelFormat32bppARGB,
                        reinterpret_cast<BYTE*>(const_cast<uint32_t*>(img.px.data())));
    return bmp.Save(path.c_str(), &clsid, nullptr) == Gdiplus::Ok;
}

std::wstring Image_NewCapturePath(const std::wstring& folder, const wchar_t* ext) {
    SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf_s(name, L"Owlshot_%04u-%02u-%02u_%02u-%02u-%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring base = folder;
    if (!base.empty() && base.back() != L'\\') base += L'\\';
    base += name;
    std::wstring path = base + ext;
    for (int i = 2; PathFileExistsW(path.c_str()) && i < 1000; ++i) path = base + L" (" + std::to_wstring(i) + L")" + ext;
    return path;
}
