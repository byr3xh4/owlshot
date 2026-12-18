#include "app.h"
#include "config.h"
#include "gdiplus_inc.h"
#include "gfx.h"
#include "hotkeys.h"
#include "localization.h"
#include "logo.h"
#include "main_window.h"
#include "ocr_editor_window.h"
#include "ocr_engine.h"
#include "overlay_window.h"
#include "pin_window.h"
#include "recorder.h"
#include "recording_bar.h"
#include "recording_frame.h"
#include "video_preview_window.h"
#include "theme.h"
#include "toast_window.h"
#include "tray.h"
#include "image_utils.h"
#include "selftest.h"
#include "updater.h"

#include <windowsx.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <cwchar>

namespace {

constexpr wchar_t kMutexName[] = L"Global\\Owlshot_SingleInstance";
constexpr UINT_PTR kTimerDeferredCapture = 1;
constexpr UINT kCaptureDelayMs = 180;  // lets DWM finish hiding our own window before the freeze
constexpr UINT_PTR kTimerStartRecording = 2;
constexpr UINT kRecordDelayMs = 150;   // lets DWM drop the frozen overlay before the first video frame
constexpr UINT_PTR kTimerUpdateCheck = 3;
constexpr UINT kUpdateCheckDelayMs = 8000;  // silent startup check, after the app has settled

HINSTANCE g_inst = nullptr;
HWND g_host = nullptr;
HICON g_iconSmall = nullptr;
HICON g_iconLarge = nullptr;
OverlayMode g_pendingMode = OverlayMode::Capture;
bool g_restoreMain = false;
bool g_exiting = false;
bool g_headless = false;  // --selftest
RECT g_recordRect{};

void ReportHotkeyFailures(const std::wstring& failed) {
    if (failed.empty()) return;
    App_Toast(T(S::ToastHotkeyFailTitle), std::wstring(T(S::ToastHotkeyFailText)) + failed);
}

void BeginOverlay(OverlayMode mode) {
    if (Overlay_IsOpen()) return;
    if (MainWindow_IsVisible()) {
        g_restoreMain = true;
        g_pendingMode = mode;
        MainWindow_Hide(false);
        SetTimer(g_host, kTimerDeferredCapture, kCaptureDelayMs, nullptr);
        return;
    }
    g_restoreMain = false;
    if (!Overlay_Open(mode)) App_TrimMemory();
}

void SetLanguage(Lang lang) {
    Config& cfg = Cfg();
    cfg.language = lang;
    g_lang.store(lang);
    Config_Save();
    Tray_UpdateTip();
    MainWindow_Refresh();
    Overlay_Refresh();
    RecBar_Refresh();
    Preview_Refresh();
    OcrEditor_Refresh();
}

void HandleOcr(std::unique_ptr<OcrResult> r) {
    if (!r || g_exiting) return;
    if (!r->engineOk) {
        App_Toast(T(S::OcrQuick), T(S::OcrNoEngine));
    } else if (r->target == OcrTarget::Editor) {
        OcrEditor_Show(r->text);
    } else if (r->text.empty()) {
        App_Toast(T(S::OcrQuick), T(S::OcrNoText));
    } else if (Clipboard_SetText(g_host, r->text)) {
        wchar_t buf[96];
        swprintf_s(buf, T(S::OcrCopiedFmt), Ocr_CountChars(r->text));
        Toast_ShowText(buf, theme::Mint);
    } else {
        App_Toast(T(S::OcrQuick), T(S::ToastClipboardFailed));
    }
}

void ToggleRecording() {
    if (Recorder_IsActive()) {
        Recorder_Stop();
        RecBar_Hide();
        RecFrame_Hide();
        return;
    }
    BeginOverlay(OverlayMode::Video);
}

void Shutdown() {
    if (g_exiting) return;
    g_exiting = true;
    KillTimer(g_host, kTimerDeferredCapture);
    KillTimer(g_host, kTimerStartRecording);
    KillTimer(g_host, kTimerUpdateCheck);
    Overlay_Close();
    RecBar_Hide();
    RecFrame_Hide();
    Preview_Close();
    OcrEditor_Close();
    Ocr_Join();
    if (Recorder_IsActive()) Recorder_Join();  // finalizes the .mp4 before exiting
    Pin_CloseAll();
    Toast_Close();
    MainWindow_Destroy();
    Hotkeys_EndRecord();
    Hotkeys_Uninstall();
    Tray_Destroy();
    DestroyWindow(g_host);
}

void Execute(AppCmd cmd) {
    switch (cmd) {
    case AppCmd::Capture:     BeginOverlay(OverlayMode::Capture); break;
    case AppCmd::Pin:         BeginOverlay(OverlayMode::Pin); break;
    case AppCmd::ColorPicker: BeginOverlay(OverlayMode::ColorPicker); break;
    case AppCmd::Record:      ToggleRecording(); break;
    case AppCmd::OcrQuick:    BeginOverlay(OverlayMode::OcrQuick); break;
    case AppCmd::OcrEditor:   BeginOverlay(OverlayMode::OcrEditor); break;
    case AppCmd::ShowMain:    MainWindow_Show(); break;
    case AppCmd::ShowSettings: MainWindow_Show(static_cast<int>(Page::Settings)); break;
    case AppCmd::Exit:        Shutdown(); break;
    case AppCmd::LangEN:      SetLanguage(Lang::EN); break;
    case AppCmd::LangTR:      SetLanguage(Lang::TR); break;
    case AppCmd::CheckUpdates: Update_Check(true); break;
    case AppCmd::ToggleLang:  SetLanguage(g_lang.load() == Lang::TR ? Lang::EN : Lang::TR); break;
    case AppCmd::HotkeysChanged:
        ReportHotkeyFailures(Hotkeys_Install(g_host));
        Tray_UpdateTip();
        MainWindow_Refresh();
        break;
    }
}

LRESULT CALLBACK HostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == Tray_TaskbarCreatedMsg() && msg != 0) {
        Tray_Recreate();
        return 0;
    }
    switch (msg) {
    case WM_HOTKEY:
        switch (static_cast<int>(wParam) - 1) {
        case static_cast<int>(HotkeyId::Capture):     Execute(AppCmd::Capture); break;
        case static_cast<int>(HotkeyId::Record):      Execute(AppCmd::Record); break;
        case static_cast<int>(HotkeyId::Pin):         Execute(AppCmd::Pin); break;
        case static_cast<int>(HotkeyId::ColorPicker): Execute(AppCmd::ColorPicker); break;
        case static_cast<int>(HotkeyId::OcrQuick):    Execute(AppCmd::OcrQuick); break;
        case static_cast<int>(HotkeyId::OcrEditor):   Execute(AppCmd::OcrEditor); break;
        default: break;
        }
        return 0;

    case WM_APP_TRAY: {
        const UINT event = LOWORD(lParam);
        if (event == WM_CONTEXTMENU) {
            POINT pt{ GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam) };
            Tray_ShowMenu(hwnd, pt);
        } else if (event == NIN_SELECT || event == NIN_KEYSELECT) {
            MainWindow_Show();
        } else if (event == NIN_BALLOONUSERCLICK) {
            Update_OnBalloonClick();
        }
        return 0;
    }

    case WM_APP_SHOWMAIN:
        MainWindow_Show();
        return 0;

    case WM_APP_COMMAND:
        Execute(static_cast<AppCmd>(wParam));
        return 0;

    case WM_APP_OVERLAY_DONE:
        if (wParam) g_restoreMain = false;  // cancelled (Esc / right-click): stay in the tray, keep the user's app in front
        if (g_restoreMain && !g_exiting) {
            g_restoreMain = false;
            MainWindow_Show();
        }
        App_TrimMemory();
        return 0;

    case WM_APP_UPDATE:
        if (!g_exiting) Update_OnMessage(wParam, lParam);
        return 0;

    case WM_APP_OCR:
        HandleOcr(Ocr_Take(lParam));
        App_TrimMemory();
        return 0;

    case WM_APP_RECORDER:
        switch (static_cast<RecEvent>(wParam)) {
        case RecEvent::Started:
            if (Recorder_IsActive()) {
                RecFrame_Show(Recorder_Region());
                RecBar_Show(Recorder_Region());
            }
            MainWindow_Refresh();
            break;
        case RecEvent::Finished:
        case RecEvent::Failed:
            RecBar_Hide();
            RecFrame_Hide();
            Recorder_Join();
            if (Recorder_Succeeded()) {
                const RECT rr = Recorder_Region();
                Preview_Show(Recorder_Path(), rr.right - rr.left, rr.bottom - rr.top);
            } else App_Toast(T(S::ToastRecordingTitle), T(S::ToastRecordingText));
            MainWindow_Refresh();
            App_TrimMemory();
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == kTimerUpdateCheck) {
            KillTimer(hwnd, kTimerUpdateCheck);
            if (Cfg().checkUpdates) Update_Check(false);
            return 0;
        }
        if (wParam == kTimerStartRecording) {
            KillTimer(hwnd, kTimerStartRecording);
            if (!Recorder_IsActive() && !Recorder_Start(g_recordRect))
                App_Toast(T(S::ToastRecordingTitle), T(S::ToastRecordingText));
            return 0;
        }
        if (wParam == kTimerDeferredCapture) {
            KillTimer(hwnd, kTimerDeferredCapture);
            if (!Overlay_Open(g_pendingMode) && g_restoreMain) {
                g_restoreMain = false;
                MainWindow_Show();
            }
        }
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam) {
            Config_Save();
            Tray_Destroy();
        }
        return 0;

    case WM_CLOSE:
        Shutdown();
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool HasArg(const wchar_t* arg) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc; ++i)
        if (_wcsicmp(argv[i], arg) == 0) found = true;
    LocalFree(argv);
    return found;
}

} // namespace

HINSTANCE App_Instance() { return g_inst; }
HWND App_Host() { return g_host; }

void App_Post(AppCmd cmd) {
    if (g_host) PostMessageW(g_host, WM_APP_COMMAND, static_cast<WPARAM>(cmd), 0);
}

void App_Toast(const wchar_t* title, const std::wstring& text) {
    Update_ForgetBalloon();
    Tray_Balloon(title, text.c_str());
}

void App_ReleaseGraphicsIfIdle() {
    // With no Direct2D window alive, drop the shared D2D/DWrite factories too (font + rasterizer caches).
    if (!Overlay_IsOpen() && !MainWindow_HasDevice() && !Toast_IsOpen() && !RecBar_IsOpen() && !Preview_IsOpen() &&
        !OcrEditor_IsOpen()) {
        gfx::Shutdown();
        HeapCompact(GetProcessHeap(), 0);
    }
}

void App_TrimMemory() {
    App_ReleaseGraphicsIfIdle();
    if (!Recorder_IsActive() && !Preview_IsOpen()) CoFreeUnusedLibrariesEx(0, 0);  // in-proc COM servers (MF, media engine)
    HeapCompact(GetProcessHeap(), 0);
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

HICON App_Icon(bool large) { return large ? g_iconLarge : g_iconSmall; }

bool App_Headless() { return g_headless; }

void App_BeginRecording(RECT screenRect) {
    g_restoreMain = false;  // keep our own window out of the video
    g_recordRect = screenRect;
    SetTimer(g_host, kTimerStartRecording, kRecordDelayMs, nullptr);
}

void App_ForceForeground(HWND hwnd) {
    if (App_Headless()) return;
    HWND fg = GetForegroundWindow();
    const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD me = GetCurrentThreadId();
    const bool attach = fgThread != 0 && fgThread != me && AttachThreadInput(fgThread, me, TRUE);
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
    SetFocus(hwnd);
    if (attach) AttachThreadInput(fgThread, me, FALSE);
    if (GetForegroundWindow() != hwnd) {
        // Hotkeys caught by the low-level hook (PrtSc) grant no foreground right. A synthetic Alt tap makes this
        // process the last input receiver, which lifts the foreground lock, so the first click is not eaten.
        INPUT in[2]{};
        in[0].type = INPUT_KEYBOARD;
        in[0].ki.wVk = VK_MENU;
        in[1] = in[0];
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        SetFocus(hwnd);
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    std::wstring selftest;  // --selftest <module>: headless checks, no single-instance mutex, no tray / hotkeys
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv && argc >= 4 && _wcsicmp(argv[1], L"--ocr-worker") == 0) {  // OCR child process (ocr_engine.cpp)
            const int rc = Ocr_WorkerMain(argv[2], argv[3]);
            LocalFree(argv);
            return rc;
        }
        if (argv && argc >= 2 && _wcsicmp(argv[1], L"--selftest") == 0) selftest = argc >= 3 ? argv[2] : L"?";
        LocalFree(argv);
    }
    g_headless = !selftest.empty();
    bool otherInstance = false;
    HANDLE mutex = nullptr;
    if (g_headless) {
        if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kMutexName)) {
            otherInstance = true;
            CloseHandle(m);
        }
    } else {
        mutex = CreateMutexW(nullptr, TRUE, kMutexName);
        if (!mutex) return 1;
    }
    if (!g_headless && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kHostClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, WM_APP_SHOWMAIN, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // no-op when the manifest applied it
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        return 1;
    }

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gdipInput;
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    Config_Load();
    if (!g_headless) {  // a selftest (maybe from build\Release) must not repoint the shortcut / Run key
        Config_RegisterShellIdentity();  // before any window / tray icon: they inherit the AUMID
        if (Cfg().startWithWindows) Config_ApplyStartup(true);
    }
    Tray_EnableDarkMenus();

    const UINT dpi = GetDpiForSystem();
    g_iconSmall = CreateOwlIcon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
    g_iconLarge = CreateOwlIcon(GetSystemMetricsForDpi(SM_CXICON, dpi) * 2);

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = HostProc;
    wc.hInstance = inst;
    wc.lpszClassName = kHostClass;
    wc.hIcon = g_iconLarge;
    wc.hIconSm = g_iconSmall;
    RegisterClassExW(&wc);

    g_host = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"Owlshot", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    int exitCode = 0;
    if (g_host && g_headless) {
        exitCode = SelfTest_Run(selftest.c_str(), otherInstance);
        Ocr_Join();
        DestroyWindow(g_host);
    } else if (g_host) {
        Tray_Create(g_host);
        ReportHotkeyFailures(Hotkeys_Install(g_host));
        if (Cfg().checkUpdates) SetTimer(g_host, kTimerUpdateCheck, kUpdateCheckDelayMs, nullptr);

        if (HasArg(L"--tray")) App_TrimMemory();
        else MainWindow_Show(static_cast<int>(Page::Capture));

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        exitCode = static_cast<int>(msg.wParam);
    } else {
        exitCode = 1;
    }

    gfx::Shutdown();
    if (g_iconSmall) DestroyIcon(g_iconSmall);
    if (g_iconLarge) DestroyIcon(g_iconLarge);
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return exitCode;
}
