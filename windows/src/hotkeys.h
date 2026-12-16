#pragma once
#include <windows.h>
#include <string>

// Registers every configured shortcut on `target` (delivered as WM_HOTKEY, id = HotkeyId + 1).
// PrintScreen combos, and any combo RegisterHotKey refuses, fall back to a WH_KEYBOARD_LL hook
// that posts the same WM_HOTKEY and swallows the key so Snipping Tool / other apps cannot steal it.
// Returns display names of shortcuts that could not be bound at all (empty when everything works).
std::wstring Hotkeys_Install(HWND target);
void Hotkeys_Uninstall();

// Shortcut recording: every non-modifier key press is swallowed and reported to `notify` as
// WM_APP_HOTKEY_CAPTURED(vk, mods); Esc reports vk = 0. Modifier changes arrive as WM_APP_HOTKEY_PREVIEW.
void Hotkeys_BeginRecord(HWND notify);
void Hotkeys_EndRecord();
bool Hotkeys_IsRecording();
