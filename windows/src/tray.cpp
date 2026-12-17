#include "recorder.h"
#include "tray.h"
#include "app.h"
#include "config.h"
#include "localization.h"

#include <shellapi.h>
#include <cwchar>
#include <string>

namespace {

constexpr UINT kTrayId = 1;

enum MenuId : UINT {
    IdCapture = 100,
    IdRecord,
    IdOcrQuick,
    IdOcrEditor,
    IdLangEN,
    IdLangTR,
    IdSettings,
    IdUpdates,
    IdExit,
};

HWND g_owner = nullptr;
bool g_added = false;

void FillTip(NOTIFYICONDATAW& nid) {
    wcscpy_s(nid.szTip, L"Owlshot");
}

NOTIFYICONDATAW Base() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_owner;
    nid.uID = kTrayId;
    return nid;
}

std::wstring MenuLabel(S text, HotkeyId id) {
    std::wstring s = T(text);
    const Hotkey& hk = Cfg().hotkeys[static_cast<int>(id)];
    if (hk.Valid()) {
        s += L"\t";
        s += Hotkey_ToString(hk);
    }
    return s;
}

} // namespace

UINT Tray_TaskbarCreatedMsg() {
    static const UINT msg = RegisterWindowMessageW(L"TaskbarCreated");
    return msg;
}

bool Tray_Create(HWND owner) {
    g_owner = owner;
    NOTIFYICONDATAW nid = Base();
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = App_Icon(false);
    FillTip(nid);
    g_added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    if (g_added) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
    return g_added;
}

void Tray_Recreate() {
    if (!g_owner) return;
    g_added = false;
    Tray_Create(g_owner);
}

void Tray_Destroy() {
    if (!g_added) return;
    NOTIFYICONDATAW nid = Base();
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_added = false;
}

void Tray_UpdateTip() {
    if (!g_added) return;
    NOTIFYICONDATAW nid = Base();
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    FillTip(nid);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Tray_Balloon(const wchar_t* title, const wchar_t* text) {
    if (!g_added) return;
    NOTIFYICONDATAW nid = Base();
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
    nid.hBalloonIcon = App_Icon(true);
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(nid.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Tray_ShowMenu(HWND owner, POINT pt) {
    HMENU menu = CreatePopupMenu();
    HMENU lang = CreatePopupMenu();
    if (!menu || !lang) {
        if (menu) DestroyMenu(menu);
        if (lang) DestroyMenu(lang);
        return;
    }
    const bool tr = g_lang.load() == Lang::TR;
    AppendMenuW(lang, MF_STRING | (tr ? 0 : MF_CHECKED), IdLangEN, T(S::LangEnglish));
    AppendMenuW(lang, MF_STRING | (tr ? MF_CHECKED : 0), IdLangTR, T(S::LangTurkish));
    MENUITEMINFOW mii{ sizeof(mii) };
    mii.fMask = MIIM_FTYPE;
    mii.fType = MFT_RADIOCHECK;
    SetMenuItemInfoW(lang, IdLangEN, FALSE, &mii);
    SetMenuItemInfoW(lang, IdLangTR, FALSE, &mii);

    std::wstring capture = MenuLabel(S::TrayCapture, HotkeyId::Capture);
    std::wstring record = MenuLabel(Recorder_IsActive() ? S::TrayStopRecord : S::TrayRecord, HotkeyId::Record);
    std::wstring ocrQuick = MenuLabel(S::OcrQuick, HotkeyId::OcrQuick);
    std::wstring ocrEditor = MenuLabel(S::OcrEditor, HotkeyId::OcrEditor);
    std::wstring langLabel = std::wstring(T(S::TrayLanguage)) + (tr ? L"\tTR" : L"\tEN");

    AppendMenuW(menu, MF_STRING, IdCapture, capture.c_str());
    AppendMenuW(menu, MF_STRING, IdRecord, record.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IdOcrQuick, ocrQuick.c_str());
    AppendMenuW(menu, MF_STRING, IdOcrEditor, ocrEditor.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(lang), langLabel.c_str());
    AppendMenuW(menu, MF_STRING, IdSettings, T(S::TraySettings));
    AppendMenuW(menu, MF_STRING, IdUpdates, T(S::UpdCheck));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IdExit, T(S::TrayExit));
    SetMenuDefaultItem(menu, IdCapture, FALSE);

    SetForegroundWindow(owner);
    UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON |
                 (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN) | TPM_BOTTOMALIGN;
    UINT cmd = static_cast<UINT>(TrackPopupMenuEx(menu, flags, pt.x, pt.y, owner, nullptr));
    PostMessageW(owner, WM_NULL, 0, 0);
    DestroyMenu(menu);  // also destroys the language submenu

    switch (cmd) {
    case IdCapture:  App_Post(AppCmd::Capture); break;
    case IdRecord:   App_Post(AppCmd::Record); break;
    case IdOcrQuick:  App_Post(AppCmd::OcrQuick); break;
    case IdOcrEditor: App_Post(AppCmd::OcrEditor); break;
    case IdLangEN:   App_Post(AppCmd::LangEN); break;
    case IdLangTR:   App_Post(AppCmd::LangTR); break;
    case IdSettings: App_Post(AppCmd::ShowSettings); break;
    case IdUpdates:  App_Post(AppCmd::CheckUpdates); break;
    case IdExit:     App_Post(AppCmd::Exit); break;
    default: break;
    }
}

void Tray_EnableDarkMenus() {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    auto flush = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
    if (setMode) setMode(2 /* ForceDark */);
    if (flush) flush();
    // uxtheme stays loaded for the lifetime of the process (user32 depends on it anyway).
}
