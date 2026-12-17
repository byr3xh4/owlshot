#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include "localization.h"

struct Hotkey {
    UINT mods = 0;   // MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_WIN
    UINT vk = 0;
    bool operator==(const Hotkey&) const = default;
    bool Valid() const { return vk != 0; }
};

enum class HotkeyId : int { Capture = 0, Record = 1, Pin = 2, ColorPicker = 3, OcrQuick = 4, OcrEditor = 5, Count = 6 };
inline constexpr int kHotkeyCount = static_cast<int>(HotkeyId::Count);

struct Config {
    Lang language = Lang::EN;
    Hotkey hotkeys[kHotkeyCount];
    std::wstring savePath;
    bool autoCopy = true;
    bool includeMic = true;
    bool systemAudio = true;
    bool startWithWindows = false;
    bool checkUpdates = true;   // one silent GitHub Releases check per launch
};

Config& Cfg();
void Config_Load();
bool Config_Save();
const std::wstring& Config_Path();

Hotkey Config_DefaultHotkey(HotkeyId id);
void Config_ResetHotkeys();

std::wstring Hotkey_ToString(const Hotkey& hk);      // "Ctrl + Shift + P" (display)
std::wstring Hotkey_ToIni(const Hotkey& hk);         // "Ctrl+Shift+P"
bool Hotkey_Parse(std::wstring_view text, Hotkey& out);
std::wstring Key_Name(UINT vk);

bool Config_ApplyStartup(bool enable);

// Shell identity: process AppUserModelID + Start Menu shortcut (same AUMID, icon = exe,0). Notifications and
// the taskbar take their app icon from that shortcut; rewritten when missing or pointing at another exe.
inline constexpr wchar_t kAppUserModelId[] = L"Owlshot.ScreenshotRecorder";
void Config_RegisterShellIdentity();

// --selftest: redirect config.ini (round-trip tests never touch the user's file) and read the shortcut back.
void Config_UsePath(const std::wstring& path);
// Fills `aumid` / `target` from the Start Menu shortcut; false when it is missing or unreadable.
bool Config_ReadShortcut(std::wstring& aumid, std::wstring& target);
std::wstring Config_DefaultSavePath();
