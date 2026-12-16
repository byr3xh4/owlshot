#pragma once
#include <windows.h>
#include <d2d1.h>
#include <wrl/client.h>

// Brand icon = resource 1 (src/owlshot.ico, built from the logo by tools/make_icon.ps1).

// Alpha icon at an exact pixel size, high-quality downscaled from the nearest frame (tray, taskbar, Alt+Tab).
HICON CreateOwlIcon(int sizePx);

// Device bitmap of the icon at sizePx for a D2D render target (premultiplied); owned by the caller's RT.
Microsoft::WRL::ComPtr<ID2D1Bitmap> CreateOwlBitmap(ID2D1RenderTarget* rt, int sizePx);
