#pragma once
#include <windows.h>
#include <string>

inline constexpr UINT WM_APP_TRAY            = WM_APP + 1;  // tray icon callback
inline constexpr UINT WM_APP_SHOWMAIN        = WM_APP + 2;  // second instance asks us to show the window
inline constexpr UINT WM_APP_COMMAND         = WM_APP + 3;  // wParam = AppCmd
inline constexpr UINT WM_APP_OVERLAY_DONE    = WM_APP + 4;  // overlay closed
inline constexpr UINT WM_APP_HOTKEY_CAPTURED = WM_APP + 5;  // wParam = vk, lParam = mods (0 vk = cancelled)
inline constexpr UINT WM_APP_HOTKEY_PREVIEW  = WM_APP + 6;  // lParam = currently held mods
inline constexpr UINT WM_APP_RECORDER        = WM_APP + 7;  // wParam = RecEvent (recorder.h)
inline constexpr UINT WM_APP_OCR             = WM_APP + 8;  // lParam = OcrResult* (ocr_engine.h)
inline constexpr UINT WM_APP_UPDATE          = WM_APP + 9;  // updater.cpp (wParam = kind, lParam = result)

inline constexpr wchar_t kHostClass[] = L"Owlshot.Host";

enum class AppCmd : WPARAM {
    Capture = 1,
    Record,
    Pin,
    ColorPicker,
    ShowMain,
    ShowSettings,
    Exit,
    LangEN,
    LangTR,
    ToggleLang,
    HotkeysChanged,
    OcrQuick,
    OcrEditor,
    CheckUpdates,
};

HINSTANCE App_Instance();
HWND App_Host();
void App_Post(AppCmd cmd);
void App_Toast(const wchar_t* title, const std::wstring& text);
void App_TrimMemory();
void App_ReleaseGraphicsIfIdle();  // drops the D2D/DWrite factories when no window holds a render target
HICON App_Icon(bool large);

// --selftest mode: windows are created and painted but never shown, activated or given focus.
bool App_Headless();
void App_ForceForeground(HWND hwnd);
// Called by the overlay in Video mode with the chosen area (physical screen pixels).
void App_BeginRecording(RECT screenRect);
