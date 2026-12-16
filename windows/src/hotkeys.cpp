#include "hotkeys.h"
#include "app.h"
#include "config.h"

namespace {

HWND g_target = nullptr;
HWND g_recordTarget = nullptr;
HHOOK g_hook = nullptr;
bool g_registered[kHotkeyCount] = {};
bool g_viaHook[kHotkeyCount] = {};
bool g_down[kHotkeyCount] = {};
UINT g_mods = 0;
UINT g_swallowedVk = 0;

UINT ModBit(UINT vk) {
    switch (vk) {
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return MOD_CONTROL;
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return MOD_SHIFT;
    case VK_MENU: case VK_LMENU: case VK_RMENU: return MOD_ALT;
    case VK_LWIN: case VK_RWIN: return MOD_WIN;
    default: return 0;
    }
}

UINT ReadMods() {
    UINT m = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) m |= MOD_CONTROL;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) m |= MOD_SHIFT;
    if (GetAsyncKeyState(VK_MENU) & 0x8000) m |= MOD_ALT;
    if ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) m |= MOD_WIN;
    return m;
}

bool AnyHookHotkey() {
    for (bool b : g_viaHook)
        if (b) return true;
    return false;
}

LRESULT CALLBACK LowLevelKeyboard(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wParam, lParam);

    const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
    const UINT vk = kb->vkCode;

    if (UINT bit = ModBit(vk)) {
        if (down) g_mods |= bit;
        if (up) g_mods &= ~bit;
        if (g_recordTarget) PostMessageW(g_recordTarget, WM_APP_HOTKEY_PREVIEW, 0, static_cast<LPARAM>(g_mods));
        return CallNextHookEx(g_hook, code, wParam, lParam);
    }

    if (g_recordTarget) {
        if (down) {
            if (vk == VK_ESCAPE) PostMessageW(g_recordTarget, WM_APP_HOTKEY_CAPTURED, 0, 0);
            else PostMessageW(g_recordTarget, WM_APP_HOTKEY_CAPTURED, vk, static_cast<LPARAM>(g_mods));
            g_swallowedVk = vk;
            return 1;
        }
        if (up) {
            // PrintScreen may arrive as key-up only on some keyboards.
            if (vk == VK_SNAPSHOT && g_swallowedVk != VK_SNAPSHOT)
                PostMessageW(g_recordTarget, WM_APP_HOTKEY_CAPTURED, vk, static_cast<LPARAM>(g_mods));
            if (g_swallowedVk == vk) g_swallowedVk = 0;
            return 1;
        }
        return CallNextHookEx(g_hook, code, wParam, lParam);
    }

    if (g_target && (down || up)) {
        const Config& cfg = Cfg();
        for (int i = 0; i < kHotkeyCount; ++i) {
            if (!g_viaHook[i]) continue;
            const Hotkey& hk = cfg.hotkeys[i];
            if (hk.vk != vk) continue;
            if (down) {
                if (hk.mods != g_mods) continue;
                if (!g_down[i]) {
                    g_down[i] = true;
                    PostMessageW(g_target, WM_HOTKEY, static_cast<WPARAM>(i + 1), 0);
                }
                g_swallowedVk = vk;
                return 1;
            }
            // Key-up: fire if the matching key-down never reached us (PrintScreen quirk).
            if (!g_down[i] && hk.mods == g_mods && g_swallowedVk != vk) {
                PostMessageW(g_target, WM_HOTKEY, static_cast<WPARAM>(i + 1), 0);
                g_down[i] = false;
                return 1;
            }
            if (g_down[i]) {
                g_down[i] = false;
                if (g_swallowedVk == vk) g_swallowedVk = 0;
                return 1;
            }
        }
    }
    return CallNextHookEx(g_hook, code, wParam, lParam);
}

void EnsureHook(bool needed) {
    if (needed && !g_hook) {
        g_mods = ReadMods();
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboard, GetModuleHandleW(nullptr), 0);
    } else if (!needed && g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    }
}

} // namespace

std::wstring Hotkeys_Install(HWND target) {
    Hotkeys_Uninstall();
    g_target = target;
    const Config& cfg = Cfg();
    for (int i = 0; i < kHotkeyCount; ++i) {
        const Hotkey& hk = cfg.hotkeys[i];
        g_down[i] = false;
        if (!hk.Valid()) continue;
        if (hk.vk == VK_SNAPSHOT) {
            g_viaHook[i] = true;  // Windows 11 routes PrintScreen to Snipping Tool; only a LL hook is reliable.
            continue;
        }
        if (RegisterHotKey(target, i + 1, hk.mods | MOD_NOREPEAT, hk.vk)) g_registered[i] = true;
        else g_viaHook[i] = true;
    }
    EnsureHook(AnyHookHotkey() || g_recordTarget != nullptr);

    std::wstring failed;
    if (!g_hook) {
        for (int i = 0; i < kHotkeyCount; ++i) {
            if (!g_viaHook[i]) continue;
            g_viaHook[i] = false;
            if (!failed.empty()) failed += L", ";
            failed += Hotkey_ToString(cfg.hotkeys[i]);
        }
    }
    return failed;
}

void Hotkeys_Uninstall() {
    for (int i = 0; i < kHotkeyCount; ++i) {
        if (g_registered[i] && g_target) UnregisterHotKey(g_target, i + 1);
        g_registered[i] = false;
        g_viaHook[i] = false;
        g_down[i] = false;
    }
    EnsureHook(g_recordTarget != nullptr);
}

void Hotkeys_BeginRecord(HWND notify) {
    g_recordTarget = notify;
    g_swallowedVk = 0;
    EnsureHook(true);
}

void Hotkeys_EndRecord() {
    g_recordTarget = nullptr;
    g_swallowedVk = 0;
    EnsureHook(AnyHookHotkey());
}

bool Hotkeys_IsRecording() { return g_recordTarget != nullptr; }
