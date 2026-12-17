#include "config.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <propsys.h>
#include <shobjidl.h>
#include <cwchar>
#include <cwctype>
#include <vector>

namespace {

constexpr wchar_t kSection[] = L"Owlshot";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"Owlshot";

constexpr const wchar_t* kHotkeyIniNames[kHotkeyCount] = {
    L"CaptureHotkey", L"RecordHotkey", L"PinHotkey", L"ColorPickerHotkey", L"OcrQuickHotkey", L"OcrEditorHotkey"
};

Config g_cfg;
std::wstring g_path;

std::wstring ExeDir() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return L".";
        if (n < buf.size()) break;
        buf.resize(buf.size() * 2);
    }
    PathRemoveFileSpecW(buf.data());
    return buf.data();
}

std::wstring ExePath() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return L"";
        if (n < buf.size()) return buf.data();
        buf.resize(buf.size() * 2);
    }
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p) out = p;
    CoTaskMemFree(p);
    return out;
}

void ResolvePath() {
    // Portable mode: a config.ini next to Owlshot.exe takes priority.
    std::wstring local = ExeDir() + L"\\config.ini";
    if (PathFileExistsW(local.c_str())) {
        g_path = local;
        return;
    }
    std::wstring appData = KnownFolder(FOLDERID_RoamingAppData);
    if (appData.empty()) {
        g_path = local;
        return;
    }
    std::wstring dir = appData + L"\\Owlshot";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    g_path = dir + L"\\config.ini";
}

// WritePrivateProfileStringW only writes Unicode when the file already starts with a UTF-16 LE BOM.
void EnsureUnicodeIni() {
    if (PathFileExistsW(g_path.c_str())) return;
    HANDLE h = CreateFileW(g_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const BYTE bom[2] = { 0xFF, 0xFE };
    DWORD written = 0;
    WriteFile(h, bom, sizeof(bom), &written, nullptr);
    CloseHandle(h);
}

std::wstring ReadStr(const wchar_t* key, const wchar_t* def) {
    std::vector<wchar_t> buf(1024);
    for (;;) {
        DWORD n = GetPrivateProfileStringW(kSection, key, def, buf.data(), static_cast<DWORD>(buf.size()), g_path.c_str());
        if (n < buf.size() - 1) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

bool ReadBool(const wchar_t* key, bool def) {
    std::wstring v = ReadStr(key, def ? L"1" : L"0");
    if (v.empty()) return def;
    if (_wcsicmp(v.c_str(), L"true") == 0 || _wcsicmp(v.c_str(), L"yes") == 0 || v == L"1") return true;
    if (_wcsicmp(v.c_str(), L"false") == 0 || _wcsicmp(v.c_str(), L"no") == 0 || v == L"0") return false;
    return def;
}

bool WriteStr(const wchar_t* key, const std::wstring& v) {
    return WritePrivateProfileStringW(kSection, key, v.c_str(), g_path.c_str()) != FALSE;
}

std::wstring Trim(std::wstring_view s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return std::wstring(s.substr(a, b - a));
}

struct NamedKey { UINT vk; const wchar_t* name; };
constexpr NamedKey kNamedKeys[] = {
    { VK_SNAPSHOT, L"PrntScr" }, { VK_SPACE, L"Space" }, { VK_INSERT, L"Insert" }, { VK_DELETE, L"Delete" },
    { VK_HOME, L"Home" }, { VK_END, L"End" }, { VK_PRIOR, L"PgUp" }, { VK_NEXT, L"PgDn" },
    { VK_LEFT, L"Left" }, { VK_RIGHT, L"Right" }, { VK_UP, L"Up" }, { VK_DOWN, L"Down" },
    { VK_PAUSE, L"Pause" }, { VK_TAB, L"Tab" }, { VK_BACK, L"Backspace" }, { VK_RETURN, L"Enter" },
    { VK_SCROLL, L"ScrollLock" }, { VK_OEM_3, L"`" }, { VK_OEM_MINUS, L"-" }, { VK_OEM_PLUS, L"=" },
    { VK_OEM_4, L"[" }, { VK_OEM_6, L"]" }, { VK_OEM_5, L"\\" }, { VK_OEM_1, L";" }, { VK_OEM_7, L"'" },
    { VK_OEM_COMMA, L"," }, { VK_OEM_PERIOD, L"." }, { VK_OEM_2, L"/" },
    { VK_MULTIPLY, L"Num*" }, { VK_ADD, L"NumPlus" }, { VK_SUBTRACT, L"NumMinus" }, { VK_DIVIDE, L"Num/" },
    { VK_DECIMAL, L"Num." },
};

UINT ParseKeyName(const std::wstring& name) {
    if (name.empty()) return 0;
    for (const auto& k : kNamedKeys)
        if (_wcsicmp(k.name, name.c_str()) == 0) return k.vk;
    if (_wcsicmp(name.c_str(), L"PrintScreen") == 0 || _wcsicmp(name.c_str(), L"PrtSc") == 0 ||
        _wcsicmp(name.c_str(), L"PrintScr") == 0 || _wcsicmp(name.c_str(), L"PrtScn") == 0)
        return VK_SNAPSHOT;
    if (name.size() == 1) {
        wchar_t c = static_cast<wchar_t>(towupper(name[0]));
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return c;
    }
    if ((name[0] == L'F' || name[0] == L'f') && name.size() <= 3) {
        int n = _wtoi(name.c_str() + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    if (name.size() == 4 && _wcsnicmp(name.c_str(), L"Num", 3) == 0 && iswdigit(name[3]))
        return VK_NUMPAD0 + (name[3] - L'0');
    if (name.size() > 2 && name[0] == L'0' && (name[1] == L'x' || name[1] == L'X')) {
        UINT v = static_cast<UINT>(wcstoul(name.c_str() + 2, nullptr, 16));
        if (v > 0 && v < 0xFF) return v;
    }
    return 0;
}

} // namespace

Config& Cfg() { return g_cfg; }

const std::wstring& Config_Path() {
    if (g_path.empty()) ResolvePath();
    return g_path;
}

std::wstring Config_DefaultSavePath() {
    std::wstring pics = KnownFolder(FOLDERID_Pictures);
    if (pics.empty()) pics = ExeDir();
    return pics + L"\\Owlshot";
}

Hotkey Config_DefaultHotkey(HotkeyId id) {
    switch (id) {
    case HotkeyId::Capture:     return { 0, VK_SNAPSHOT };
    case HotkeyId::Record:      return { MOD_CONTROL, VK_SNAPSHOT };
    case HotkeyId::Pin:         return { MOD_CONTROL | MOD_SHIFT, 'P' };
    case HotkeyId::ColorPicker: return { MOD_CONTROL | MOD_SHIFT, 'C' };
    case HotkeyId::OcrQuick:    return { MOD_CONTROL | MOD_SHIFT, 'T' };
    case HotkeyId::OcrEditor:   return { MOD_CONTROL | MOD_SHIFT, 'E' };
    default:                    return {};
    }
}

void Config_ResetHotkeys() {
    for (int i = 0; i < kHotkeyCount; ++i) g_cfg.hotkeys[i] = Config_DefaultHotkey(static_cast<HotkeyId>(i));
}

std::wstring Key_Name(UINT vk) {
    for (const auto& k : kNamedKeys)
        if (k.vk == vk) return k.name;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Num" + std::to_wstring(vk - VK_NUMPAD0);
    wchar_t buf[8];
    swprintf_s(buf, L"0x%02X", vk);
    return buf;
}

static std::wstring HotkeyJoin(const Hotkey& hk, const wchar_t* sep) {
    if (!hk.Valid()) return T(S::KeyNone);
    std::wstring s;
    auto add = [&](const wchar_t* part) {
        if (!s.empty()) s += sep;
        s += part;
    };
    if (hk.mods & MOD_CONTROL) add(L"Ctrl");
    if (hk.mods & MOD_SHIFT) add(L"Shift");
    if (hk.mods & MOD_ALT) add(L"Alt");
    if (hk.mods & MOD_WIN) add(L"Win");
    add(Key_Name(hk.vk).c_str());
    return s;
}

std::wstring Hotkey_ToString(const Hotkey& hk) { return HotkeyJoin(hk, L" + "); }

std::wstring Hotkey_ToIni(const Hotkey& hk) {
    if (!hk.Valid()) return L"None";
    return HotkeyJoin(hk, L"+");
}

bool Hotkey_Parse(std::wstring_view text, Hotkey& out) {
    std::wstring t = Trim(text);
    if (t.empty() || _wcsicmp(t.c_str(), L"None") == 0) {
        out = {};
        return true;
    }
    Hotkey hk;
    size_t start = 0;
    while (start <= t.size()) {
        size_t plus = t.find(L'+', start);
        std::wstring part = Trim(std::wstring_view(t).substr(start, plus == std::wstring::npos ? std::wstring::npos : plus - start));
        if (_wcsicmp(part.c_str(), L"Ctrl") == 0 || _wcsicmp(part.c_str(), L"Control") == 0) hk.mods |= MOD_CONTROL;
        else if (_wcsicmp(part.c_str(), L"Shift") == 0) hk.mods |= MOD_SHIFT;
        else if (_wcsicmp(part.c_str(), L"Alt") == 0) hk.mods |= MOD_ALT;
        else if (_wcsicmp(part.c_str(), L"Win") == 0) hk.mods |= MOD_WIN;
        else {
            if (hk.vk != 0) return false;
            hk.vk = ParseKeyName(part);
            if (hk.vk == 0) return false;
        }
        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }
    if (hk.vk == 0) return false;
    out = hk;
    return true;
}

void Config_Load() {
    Config_Path();

    Lang def = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_TURKISH) ? Lang::TR : Lang::EN;
    std::wstring lang = ReadStr(L"Language", def == Lang::TR ? L"TR" : L"EN");
    g_cfg.language = (_wcsicmp(lang.c_str(), L"TR") == 0) ? Lang::TR : Lang::EN;

    for (int i = 0; i < kHotkeyCount; ++i) {
        Hotkey def_hk = Config_DefaultHotkey(static_cast<HotkeyId>(i));
        std::wstring v = ReadStr(kHotkeyIniNames[i], Hotkey_ToIni(def_hk).c_str());
        Hotkey hk;
        g_cfg.hotkeys[i] = Hotkey_Parse(v, hk) ? hk : def_hk;
    }

    g_cfg.savePath = ReadStr(L"SavePath", L"");
    if (g_cfg.savePath.empty()) g_cfg.savePath = Config_DefaultSavePath();

    g_cfg.autoCopy = ReadBool(L"AutoCopy", true);
    g_cfg.includeMic = ReadBool(L"IncludeMic", true);
    g_cfg.systemAudio = ReadBool(L"SystemAudio", true);
    g_cfg.startWithWindows = ReadBool(L"StartWithWindows", false);
    g_cfg.checkUpdates = ReadBool(L"CheckUpdates", true);

    g_lang.store(g_cfg.language);

    if (!PathFileExistsW(g_path.c_str())) Config_Save();
}

bool Config_Save() {
    Config_Path();
    EnsureUnicodeIni();
    bool ok = true;
    ok &= WriteStr(L"Language", g_cfg.language == Lang::TR ? L"TR" : L"EN");
    for (int i = 0; i < kHotkeyCount; ++i) ok &= WriteStr(kHotkeyIniNames[i], Hotkey_ToIni(g_cfg.hotkeys[i]));
    ok &= WriteStr(L"SavePath", g_cfg.savePath);
    ok &= WriteStr(L"AutoCopy", g_cfg.autoCopy ? L"1" : L"0");
    ok &= WriteStr(L"IncludeMic", g_cfg.includeMic ? L"1" : L"0");
    ok &= WriteStr(L"SystemAudio", g_cfg.systemAudio ? L"1" : L"0");
    ok &= WriteStr(L"StartWithWindows", g_cfg.startWithWindows ? L"1" : L"0");
    ok &= WriteStr(L"CheckUpdates", g_cfg.checkUpdates ? L"1" : L"0");
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, g_path.c_str());  // flush cache
    return ok;
}

// PKEY_AppUserModel_ID (propkey.h), spelled out so no propsys.lib / INITGUID is needed.
static const PROPERTYKEY kPkeyAumid = { { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 5 };

void Config_RegisterShellIdentity() {
    SetCurrentProcessExplicitAppUserModelID(kAppUserModelId);

    PWSTR programs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs))) return;
    const std::wstring lnk = std::wstring(programs) + L"\\Owlshot.lnk";
    CoTaskMemFree(programs);
    const std::wstring exe = ExePath();

    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return;
    IPersistFile* file = nullptr;
    IPropertyStore* store = nullptr;
    bool current = false;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))) && SUCCEEDED(file->Load(lnk.c_str(), STGM_READ))) {
        wchar_t target[MAX_PATH] = {};
        PROPVARIANT id;
        PropVariantInit(&id);
        current = SUCCEEDED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)) && _wcsicmp(target, exe.c_str()) == 0 &&
                  SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store))) && SUCCEEDED(store->GetValue(kPkeyAumid, &id)) &&
                  id.vt == VT_LPWSTR && wcscmp(id.pwszVal, kAppUserModelId) == 0;
        PropVariantClear(&id);
        if (store) { store->Release(); store = nullptr; }
    }
    if (!current && file) {
        link->SetPath(exe.c_str());
        link->SetIconLocation(exe.c_str(), 0);
        link->SetDescription(L"Owlshot - Screenshot & Screen Recorder");
        const size_t slash = exe.find_last_of(L'\\');
        if (slash != std::wstring::npos) link->SetWorkingDirectory(exe.substr(0, slash).c_str());
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
            PROPVARIANT id;
            id.vt = VT_LPWSTR;
            id.pwszVal = const_cast<PWSTR>(kAppUserModelId);
            if (SUCCEEDED(store->SetValue(kPkeyAumid, id))) store->Commit();  // id not owned: no PropVariantClear
            store->Release();
        }
        if (SUCCEEDED(file->Save(lnk.c_str(), TRUE)))
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, lnk.c_str(), nullptr);
    }
    if (file) file->Release();
    link->Release();
    CoFreeUnusedLibrariesEx(0, 0);
}

void Config_UsePath(const std::wstring& path) { g_path = path; }

bool Config_ReadShortcut(std::wstring& aumid, std::wstring& target) {
    aumid.clear();
    target.clear();
    PWSTR programs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs))) return false;
    const std::wstring lnk = std::wstring(programs) + L"\\Owlshot.lnk";
    CoTaskMemFree(programs);
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    bool ok = false;
    IPersistFile* file = nullptr;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))) && SUCCEEDED(file->Load(lnk.c_str(), STGM_READ))) {
        wchar_t path[MAX_PATH] = {};
        if (SUCCEEDED(link->GetPath(path, MAX_PATH, nullptr, SLGP_RAWPATH))) target = path;
        PROPVARIANT id;
        PropVariantInit(&id);
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store))) && SUCCEEDED(store->GetValue(kPkeyAumid, &id)) &&
            id.vt == VT_LPWSTR && id.pwszVal)
            aumid = id.pwszVal;
        PropVariantClear(&id);
        ok = true;
    }
    if (store) store->Release();
    if (file) file->Release();
    link->Release();
    return ok;
}

bool Config_ApplyStartup(bool enable) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return false;
    LSTATUS st;
    if (enable) {
        std::wstring cmd = L"\"" + ExePath() + L"\" --tray";
        st = RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        st = RegDeleteValueW(key, kRunValue);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}
