#include "logo.h"
#include <commctrl.h>
#include <cstring>

HICON CreateOwlIcon(int size) {
    if (size < 16) size = 16;
    HICON icon = nullptr;
    if (FAILED(LoadIconWithScaleDown(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), size, size, &icon))) icon = nullptr;
    return icon;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> CreateOwlBitmap(ID2D1RenderTarget* rt, int size) {
    Microsoft::WRL::ComPtr<ID2D1Bitmap> out;
    HICON icon = CreateOwlIcon(size);
    if (!icon) return out;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP dib = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (dib) {
        HGDIOBJ old = SelectObject(dc, dib);
        std::memset(bits, 0, static_cast<size_t>(size) * size * 4);
        DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);  // alpha-blends onto 0 -> premultiplied BGRA
        GdiFlush();
        const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(size), static_cast<UINT32>(size)), bits,
                         static_cast<UINT32>(size) * 4, bp, &out);
        SelectObject(dc, old);
        DeleteObject(dib);
    }
    if (dc) DeleteDC(dc);
    DestroyIcon(icon);
    return out;
}
