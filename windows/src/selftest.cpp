#include "selftest.h"
#include "app.h"
#include "config.h"
#include "gfx.h"
#include "hotkeys.h"
#include "image_utils.h"
#include "localization.h"
#include "main_window.h"
#include "ocr_editor_window.h"
#include "ocr_engine.h"
#include "emoji_catalog.h"
#include "overlay_window.h"
#include "pin_window.h"
#include "recorder.h"
#include "recording_bar.h"
#include "recording_frame.h"
#include "tray.h"
#include "video_preview_window.h"
#include "updater.h"
#include "version.h"

#include <psapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <string>

namespace {

std::wstring g_log;
bool g_ok = true;

void Check(bool pass, const std::wstring& text, bool required = true) {
    g_log += pass ? L"  ok   " : (required ? L"  FAIL " : L"  warn ");
    g_log += text;
    g_log += L"\n";
    if (!pass && required) g_ok = false;
}

double PrivateMB() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
    return static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
}

// Runs this thread's queue for `ms`. WM_APP_OCR is taken here (the host would copy / toast it).
std::unique_ptr<OcrResult> g_ocr;
void Pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_APP_OCR) {
                g_ocr = Ocr_Take(msg.lParam);
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (GetTickCount64() >= end) return;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}

HWND FindOwn(const wchar_t* cls) {
    struct Ctx { const wchar_t* cls; HWND found; } ctx{ cls, nullptr };
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM p) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(p);
        wchar_t name[64];
        if (GetClassNameW(h, name, 64) && wcscmp(name, c->cls) == 0) {
            c->found = h;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

// Paints a hidden window of ours in EN and TR with the text audit on; `refresh` re-lays it out for the language.
bool PaintBothLanguages(const wchar_t* cls, void (*refresh)(), std::wstring& overflowLog) {
    HWND h = FindOwn(cls);
    if (!h) return false;
    int overflow = 0;
    gfx::SetTextAudit(&overflow, &overflowLog);
    const Lang saved = g_lang.load();
    for (Lang l : { Lang::EN, Lang::TR }) {
        g_lang.store(l);
        if (refresh) refresh();
        SendMessageW(h, WM_PAINT, 0, 0);
    }
    g_lang.store(saved);
    if (refresh) refresh();
    gfx::SetTextAudit(nullptr, nullptr);
    return overflow == 0;
}

// After a module closes: graphics factories must be gone; private memory is polled until it is back under
// `limitMB` (the CPU rasterizer frees its caches shortly after the last frame). limitMB <= 0: report only.
void Released(const wchar_t* what, double limitMB = 0.0) {
    App_TrimMemory();
    const ULONGLONG t0 = GetTickCount64();
    double mb = PrivateMB();
    while (limitMB > 0.0 && mb >= limitMB && GetTickCount64() - t0 < 4000) {
        Pump(25);
        App_TrimMemory();
        mb = PrivateMB();
    }
    wchar_t buf[200];
    swprintf_s(buf, L"%s released: graphics factories %s, private %.1f MB after %llu ms", what,
               gfx::Alive() ? L"ALIVE" : L"dropped", mb, GetTickCount64() - t0);
    Check(!gfx::Alive(), buf);
    if (limitMB > 0.0) {
        swprintf_s(buf, L"private memory back under %.0f MB", limitMB);
        Check(mb < limitMB, buf);
    }
}

// ---------------------------------------------------------------- core

void TestCore(bool otherInstance) {
    // config.ini round-trip in a temp file (the user's config is never written).
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t ini[MAX_PATH];
    swprintf_s(ini, L"%sowlshot-selftest-%lu.ini", tmp, GetCurrentProcessId());
    const Config saved = Cfg();
    const Lang savedLang = g_lang.load();
    Config want = saved;
    want.language = Lang::TR;
    want.savePath = L"C:\\Owlshot Selftest\\Çıktı ğüşöİ";
    want.autoCopy = !saved.autoCopy;
    want.includeMic = !saved.includeMic;
    want.systemAudio = !saved.systemAudio;
    want.startWithWindows = !saved.startWithWindows;
    want.checkUpdates = !saved.checkUpdates;
    want.hotkeys[0] = Hotkey{ MOD_CONTROL | MOD_ALT, VK_F9 };
    Config_UsePath(ini);
    Cfg() = want;
    const bool saveOk = Config_Save();
    Cfg() = Config{};
    Config_Load();
    const Config& got = Cfg();
    bool same = got.language == want.language && got.savePath == want.savePath && got.autoCopy == want.autoCopy &&
                got.includeMic == want.includeMic && got.systemAudio == want.systemAudio &&
                got.startWithWindows == want.startWithWindows && got.checkUpdates == want.checkUpdates;
    for (int i = 0; i < kHotkeyCount; ++i) same &= got.hotkeys[i] == want.hotkeys[i];
    Check(saveOk && same, L"config.ini write + read round-trip (Unicode path, all fields, temp file)");
    DeleteFileW(ini);
    Config_UsePath(L"");
    Cfg() = saved;
    g_lang.store(savedLang);

    // Hotkeys: the configured set is valid, unique and survives the ini text form.
    bool valid = true, unique = true, text = true;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const Hotkey& hk = saved.hotkeys[i];
        if (!hk.Valid()) { valid = false; continue; }
        Hotkey back;
        text &= Hotkey_Parse(Hotkey_ToIni(hk), back) && back == hk;
        for (int j = i + 1; j < kHotkeyCount; ++j) unique &= !(saved.hotkeys[j] == hk);
    }
    Check(valid && unique && text, L"configured hotkeys valid, unique, ini text round-trip");
    const bool reg = RegisterHotKey(App_Host(), 0xBFF0, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F24) != FALSE;
    if (reg) UnregisterHotKey(App_Host(), 0xBFF0);
    Check(reg, L"RegisterHotKey / UnregisterHotKey");
    if (otherInstance) {
        Check(true, L"full hotkey install skipped: a running Owlshot owns the shortcuts");
    } else {
        const std::wstring failed = Hotkeys_Install(App_Host());
        Hotkeys_Uninstall();
        Check(failed.empty(), L"Hotkeys_Install binds every configured shortcut" + (failed.empty() ? L"" : L" (failed: " + failed + L")"));
    }

    // Shell identity: process AUMID + Start Menu shortcut written by the normal app start.
    SetCurrentProcessExplicitAppUserModelID(kAppUserModelId);
    PWSTR id = nullptr;
    const bool aumidOk = SUCCEEDED(GetCurrentProcessExplicitAppUserModelID(&id)) && id && wcscmp(id, kAppUserModelId) == 0;
    CoTaskMemFree(id);
    Check(aumidOk, std::wstring(L"process AppUserModelID = ") + kAppUserModelId);
    std::wstring lnkId, lnkTarget;
    if (!Config_ReadShortcut(lnkId, lnkTarget)) {
        Check(false, L"Start Menu shortcut missing (created on the first normal start)", false);
    } else {
        Check(lnkId == kAppUserModelId, L"Start Menu shortcut AUMID = " + (lnkId.empty() ? std::wstring(L"<none>") : lnkId));
        Check(PathFileExistsW(lnkTarget.c_str()) != FALSE, L"Start Menu shortcut target exists: " + lnkTarget);
    }

    // Tray: icons from the embedded resource, add + remove the notification icon.
    Check(App_Icon(false) && App_Icon(true), L"tray / window icons loaded from resource 1");
    const bool tray = Tray_Create(App_Host());
    Tray_Destroy();
    Check(tray, L"tray icon add + remove (Shell_NotifyIcon)");
}

// ---------------------------------------------------------------- ui

void TestUi() {
    std::wstring log;
    const ULONGLONG t0 = GetTickCount64();
    const bool ok = MainWindow_SelfTest(log);
    g_log += log;
    if (!ok) g_ok = false;
    wchar_t buf[64];
    swprintf_s(buf, L"layout pass took %llu ms", GetTickCount64() - t0);
    Check(true, buf);
    Released(L"main window", 10.0);
}

// ---------------------------------------------------------------- overlay

void TestOverlay() {
    std::wstring log;
    if (!EmojiCatalog_SelfTest(log)) g_ok = false;
    Image shot;
    const bool ok = Overlay_SelfTest(log, shot);
    g_log += log;
    if (!ok) g_ok = false;
    Pump(50);  // WM_APP_OVERLAY_DONE

    if (shot.Empty()) {
        Check(false, L"pin-to-screen skipped: no annotated export");
    } else {
        const bool created = Pin_Create(shot, -32000, -32000);
        HWND pin = FindOwn(L"Owlshot.Pin");
        Check(created && pin && !IsWindowVisible(pin), L"pin window created hidden from the annotated export");
        Pin_CloseAll();
        Pump(20);
        Check(FindOwn(L"Owlshot.Pin") == nullptr, L"pin closed and freed");
    }
    Released(L"overlay + pin");
}

// ---------------------------------------------------------------- ocr

Image RenderText(const wchar_t* text) {
    Image img;
    img.w = 720;
    img.h = 140;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = img.w;
    bi.bmiHeader.biHeight = -img.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(dc);
        return Image{};
    }
    HGDIOBJ oldBmp = SelectObject(dc, dib);
    RECT r{ 0, 0, img.w, img.h };
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    HFONT font = CreateFontW(-64, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0, 0, 0));
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    GdiFlush();
    img.px.assign(static_cast<const uint32_t*>(bits), static_cast<const uint32_t*>(bits) + static_cast<size_t>(img.w) * img.h);
    for (uint32_t& p : img.px) p |= 0xFF000000u;
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(font);
    DeleteObject(dib);
    DeleteDC(dc);
    return img;
}

void TestOcr() {
    g_ocr.reset();
    const bool started = Ocr_Start(RenderText(L"OWLSHOT 2026"), OcrTarget::Editor);
    Check(started, L"OCR worker process started");
    const ULONGLONG end = GetTickCount64() + 10000;
    while (started && !g_ocr && GetTickCount64() < end) Pump(20);
    std::wstring text = g_ocr ? g_ocr->text : L"";
    std::wstring upper = text;
    for (wchar_t& c : upper) c = static_cast<wchar_t>(std::towupper(c));
    Check(g_ocr && g_ocr->engineOk, L"Windows.Media.Ocr recognizer available");
    Check(upper.find(L"OWLSHOT") != std::wstring::npos, L"recognized \"OWLSHOT 2026\" -> \"" + text + L"\"");
    g_ocr.reset();
    Ocr_Join();

    // Editor text utilities (macOS: same samples).
    Check(OcrEditor_CleanSpaces(L"  a   b \n\n\n c\t\td  ") == L"a b\nc d", L"Clean Spaces: collapse + trim + drop blank lines");
    Check(OcrEditor_CleanSpaces(L"  Total:\t\t 1\u00A0" L"250  TL \r\n\r\n   \r\nDate:   18.12.2026\rNo:\u00A0\u00A0" L"42\n\n\t\n") ==
              L"Total: 1 250 TL\nDate: 18.12.2026\nNo: 42",
          L"Clean Spaces: tabs, NBSP, CRLF / CR, blank lines");
    Check(OcrEditor_Normalize(L"a\u00A0" L"b\r\nc\rd") == L"a b\nc\nd", L"OCR editor normalizes text on load (CRLF / CR / NBSP)");

    OcrEditor_Show(text.empty() ? L"Owlshot" : text);
    Check(OcrEditor_IsOpen() && FindOwn(L"Owlshot.OcrEditor") && !IsWindowVisible(FindOwn(L"Owlshot.OcrEditor")),
          L"OCR editor created hidden");
    std::wstring overflow;
    Check(PaintBothLanguages(L"Owlshot.OcrEditor", &OcrEditor_Refresh, overflow), L"OCR editor painted EN + TR, all text fits");
    g_log += overflow;
    OcrEditor_Close();
    Pump(20);
    Check(!OcrEditor_IsOpen(), L"OCR editor closed");
    Released(L"OCR");
}

// ---------------------------------------------------------------- video

void TestVideo() {
    std::wstring log;
    const bool ok = Recorder_SelfTest(log);
    g_log += log;
    if (!ok) g_ok = false;

    const int cx = GetSystemMetrics(SM_CXSCREEN) / 2, cy = GetSystemMetrics(SM_CYSCREEN) / 2;
    const RECT region{ cx - 320, cy - 180, cx + 320, cy + 180 };
    RecFrame_Show(region);
    HWND strip = FindOwn(L"Owlshot.RecFrame");
    Check(strip && !IsWindowVisible(strip), L"recording frame strips created hidden");
    RecFrame_Hide();
    Check(FindOwn(L"Owlshot.RecFrame") == nullptr, L"recording frame freed");

    RecBar_Show(region);
    Check(RecBar_IsOpen() && FindOwn(L"Owlshot.RecBar") && !IsWindowVisible(FindOwn(L"Owlshot.RecBar")),
          L"recording pill created hidden");
    {
        int overflow = 0;
        std::wstring olog;
        gfx::SetTextAudit(&overflow, &olog);
        const Lang saved = g_lang.load();
        for (Lang l : { Lang::EN, Lang::TR }) {
            g_lang.store(l);
            RecBar_Refresh();
        }
        g_lang.store(saved);
        gfx::SetTextAudit(nullptr, nullptr);
        Check(overflow == 0, L"recording pill rendered EN + TR, all text fits");
        g_log += olog;
    }
    RecBar_Hide();
    Check(!RecBar_IsOpen(), L"recording pill closed");

    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring mp4 = std::wstring(tmp) + L"owlshot-selftest-missing.mp4";
    Preview_Show(mp4, 1280, 720);
    HWND pv = FindOwn(L"Owlshot.VideoPreview");
    Check(Preview_IsOpen() && pv && !IsWindowVisible(pv), L"video preview created hidden (Media Engine, missing file -> error state)");
    std::wstring overflow;
    Check(PaintBothLanguages(L"Owlshot.VideoPreview", &Preview_Refresh, overflow), L"video preview painted EN + TR, all text fits");
    g_log += overflow;
    Preview_Close();
    Pump(20);
    Check(!Preview_IsOpen(), L"video preview closed");
    Released(L"video");  // D3D11 hardware device + MF keep driver memory (documented ~12 MB in the app)
}

// ---------------------------------------------------------------- update

std::string ReadAll(const std::wstring& path) {
    std::string out;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    char buf[256];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got) out.append(buf, got);
    CloseHandle(h);
    return out;
}

bool WriteAll(const std::wstring& path, const std::string& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size();
    CloseHandle(h);
    return ok;
}

void TestUpdate() {
    // Version comparison.
    struct Cmp { const wchar_t* a; const wchar_t* b; int want; };
    static const Cmp cases[] = {
        { L"1.0.0", L"1.0.0", 0 }, { L"v1.0.0", L"1.0", 0 }, { L"v1.2.0", L"1.10.0", -1 }, { L"1.0.10", L"1.0.9", 1 },
        { L"v2", L"1.9.9", 1 }, { L"V1.0.1-beta", L"1.0.0", 1 }, { L"1.0.0.1", L"1.0.0", 1 }, { L"0.9", L"1.0.0", -1 },
    };
    bool cmpOk = true;
    for (const Cmp& c : cases) {
        const int r = Update_CompareVersions(c.a, c.b);
        const int sign = r < 0 ? -1 : r > 0 ? 1 : 0;
        if (sign != c.want) {
            cmpOk = false;
            g_log += std::wstring(L"         compare ") + c.a + L" vs " + c.b + L" wrong\n";
        }
    }
    int v[4];
    Check(cmpOk, L"version comparison (v prefix, 2-4 parts, 1.10 > 1.2, suffixes)");
    Check(Update_ParseVersion(OWLSHOT_VERSION_WSTR, v) && !Update_ParseVersion(L"latest", v) && !Update_ParseVersion(L"", v),
          std::wstring(L"current version ") + OWLSHOT_VERSION_WSTR + L" parses, non-versions rejected");

    // GitHub release JSON (pretty-printed like api.github.com, nested objects, escapes, two assets).
    const std::string json =
        "{\n  \"url\": \"https://api.github.com/repos/byr3xh4/owlshot/releases/1\",\n"
        "  \"author\": { \"login\": \"byr3xh4\", \"id\": 1 },\n"
        "  \"tag_name\": \"v9.8.7\",\n  \"name\": \"Owlshot v9.8.7\",\n  \"draft\": false,\n"
        "  \"assets\": [\n"
        "    { \"url\": \"https://api.github.com/a/1\", \"name\": \"Owlshot-macOS.zip\", \"uploader\": { \"login\": \"x\" },\n"
        "      \"size\": 111, \"browser_download_url\": \"https://github.com/byr3xh4/owlshot/releases/download/v9.8.7/Owlshot-macOS.zip\" },\n"
        "    { \"url\": \"https://api.github.com/a/2\", \"name\" : \"Owlshot.exe\", \"label\": null, \"uploader\": { \"login\": \"x\", \"name\": null },\n"
        "      \"content_type\": \"application/x-msdownload\", \"size\": 523776,\n"
        "      \"digest\": \"sha256:BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD\",\n"
        "      \"browser_download_url\": \"https://github.com/byr3xh4/owlshot/releases/download/v9.8.7/Owlshot.exe\" }\n"
        "  ],\n"
        "  \"body\": \"## What\\u2019s new\\r\\n- \\\"Quoted\\\" \\u00c7\\u0131kt\\u0131 \\ud83e\\udd89\\r\\n- path C:\\\\x\\r\\n\"\n}\n";
    UpdateRelease rel;
    const bool parsed = Update_ParseRelease(json, rel);
    Check(parsed && rel.tag == L"v9.8.7" && rel.version == L"9.8.7", L"release JSON: tag_name -> version");
    Check(parsed && rel.assetUrl == L"https://github.com/byr3xh4/owlshot/releases/download/v9.8.7/Owlshot.exe" &&
          rel.assetSize == 523776, L"release JSON: Owlshot.exe asset url + size picked among assets");
    Check(parsed && rel.sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          L"release JSON: asset SHA-256 digest read (normalized to lowercase hex)");
    Check(Update_Sha256(L"", "abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
          Update_Sha256(L"", "") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          L"SHA-256 (BCrypt) matches the FIPS 180-2 test vectors");
    {
        // Untrusted assets: no digest, a malformed digest, another asset's digest, or a non-GitHub url -> no download.
        const char* bad[] = {
            "{\"tag_name\":\"v9.9.9\",\"assets\":[{\"name\":\"Owlshot.exe\",\"size\":5,"
            "\"browser_download_url\":\"https://github.com/byr3xh4/owlshot/releases/download/v9.9.9/Owlshot.exe\"}]}",
            "{\"tag_name\":\"v9.9.9\",\"assets\":[{\"name\":\"Owlshot.exe\",\"size\":5,\"digest\":\"sha256:1234\","
            "\"browser_download_url\":\"https://github.com/byr3xh4/owlshot/releases/download/v9.9.9/Owlshot.exe\"}]}",
            "{\"tag_name\":\"v9.9.9\",\"assets\":[{\"name\":\"Owlshot.exe\",\"size\":5,"
            "\"browser_download_url\":\"https://github.com/byr3xh4/owlshot/releases/download/v9.9.9/Owlshot.exe\"},"
            "{\"name\":\"Owlshot-macOS.zip\",\"digest\":\"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\","
            "\"browser_download_url\":\"https://github.com/byr3xh4/owlshot/releases/download/v9.9.9/Owlshot-macOS.zip\"}]}",
            "{\"tag_name\":\"v9.9.9\",\"assets\":[{\"name\":\"Owlshot.exe\",\"size\":5,"
            "\"digest\":\"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\","
            "\"browser_download_url\":\"https://evil.example/Owlshot.exe\"}]}",
        };
        bool refused = true;
        for (const char* j : bad) {
            UpdateRelease u;
            refused = refused && Update_ParseRelease(j, u) && u.assetUrl.empty() && u.sha256.empty();
        }
        Check(refused, L"release JSON: asset without a valid own SHA-256 digest or off GitHub refused");
    }
    Check(std::wstring_view(kUpdateApiUrl).find(L"/repositories/") != std::wstring_view::npos,
          L"update API pinned by repository id (rename / name-squatting safe)");
    Check(parsed && rel.notes == L"## What\u2019s new\n- \"Quoted\" \u00C7\u0131kt\u0131 \U0001F989\n- path C:\\x",
          L"release JSON: notes unescaped (quotes, \\uXXXX, surrogate pair, CR removed)");
    UpdateRelease none;
    Check(Update_ParseRelease("{\"tag_name\":\"v1.0.1\",\"assets\":[],\"body\":null}", none) && none.assetUrl.empty() &&
          none.notes.empty() && Update_CompareVersions(none.version, OWLSHOT_VERSION_WSTR) >= 0,
          L"release without a Windows asset: parsed, no download offered");
    Check(!Update_ParseRelease("{\"message\":\"Not Found\"}", none) && !Update_ParseRelease("garbage", none),
          L"API error / garbage JSON rejected");

    // Helper script: real run against temp files (the running dev binary is never a target, no relaunch).
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t buf[MAX_PATH];
    swprintf_s(buf, L"%sowlshot-selftest-app-%lu %%PATH%% ç", tmp, GetCurrentProcessId());
    const std::wstring appDir = buf;
    swprintf_s(buf, L"%sowlshot-selftest-update-%lu", tmp, GetCurrentProcessId());
    const std::wstring updDir = buf;
    const std::wstring target = appDir + L"\\Owlshot.exe";
    const std::wstring fresh = updDir + L"\\Owlshot.exe";
    const std::wstring bat = updDir + L"\\update.bat";
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    CreateDirectoryW(appDir.c_str(), nullptr);
    CreateDirectoryW(updDir.c_str(), nullptr);
    const bool staged = WriteAll(target, "OLD BUILD") && WriteAll(fresh, "MZ NEW BUILD");
    // Downloaded-file check: the hash of the file on disk equals the in-memory hash; a one-byte change differs.
    Check(staged && Update_Sha256(fresh) == Update_Sha256(L"", "MZ NEW BUILD") &&
          Update_Sha256(target) != Update_Sha256(fresh) && Update_Sha256(fresh + L".missing").empty(),
          L"SHA-256 of a file on disk: matches, detects a different file, missing file -> no hash");

    // A process that has already exited stands in for "this app".
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring exitCmd = std::wstring(L"\"") + sys + L"\\cmd.exe\" /d /c exit 0";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    DWORD deadPid = 0;
    if (CreateProcessW(nullptr, exitCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        deadPid = pi.dwProcessId;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    const std::string script = Update_HelperScript(deadPid, fresh, target, updDir, false);
    const std::string withLaunch = Update_HelperScript(deadPid, fresh, target, updDir, true);
    Check(script.find("start \"\"") == std::string::npos && withLaunch.find("start \"\"") != std::string::npos &&
          script.find("%%PATH%%") != std::string::npos && _wcsicmp(self, target.c_str()) != 0,
          L"helper script: relaunch optional, %% escaped in paths, target is not the running exe");
    HANDLE proc = nullptr;
    const bool ran = staged && deadPid && WriteAll(bat, script) && Update_RunScript(bat, &proc);
    bool finished = false;
    if (proc) {
        finished = WaitForSingleObject(proc, 20000) == WAIT_OBJECT_0;
        CloseHandle(proc);
    }
    Check(ran && finished, L"helper script ran hidden (cmd.exe /d /c) and exited");
    Check(ReadAll(target) == "MZ NEW BUILD", L"helper waited for the process, replaced the exe in place (Unicode + % path)");
    Check(GetFileAttributesW(updDir.c_str()) == INVALID_FILE_ATTRIBUTES, L"helper removed its temp folder and itself");
    DeleteFileW(target.c_str());
    RemoveDirectoryW(appDir.c_str());
    DeleteFileW(fresh.c_str());
    DeleteFileW(bat.c_str());
    RemoveDirectoryW(updDir.c_str());

    // Strings used by the dialogs exist and the format strings take the version.
    bool strings = true;
    for (Lang l : { Lang::EN, Lang::TR }) {
        const Lang saved = g_lang.load();
        g_lang.store(l);
        for (S id : { S::UpdAvailableFmt, S::UpdCurrentFmt, S::UpdUpToDateFmt })
            strings &= wcsstr(T(id), L"%ls") != nullptr;
        g_lang.store(saved);
    }
    Check(strings, L"EN + TR update strings carry the version placeholder");
}

void Write(const std::wstring& text) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const DWORD type = out && out != INVALID_HANDLE_VALUE ? GetFileType(out) : FILE_TYPE_UNKNOWN;
    if (type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        std::string utf8(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), n, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(out, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        HANDLE con = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (con != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteConsoleW(con, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr);
            CloseHandle(con);
        }
        FreeConsole();
    }
}

} // namespace

int SelfTest_Run(const wchar_t* module, bool otherInstance) {
    struct Mod { const wchar_t* name; void (*run)(bool); };
    static const Mod kMods[] = {
        { L"core",    [](bool other) { TestCore(other); } },
        { L"ui",      [](bool) { TestUi(); } },
        { L"overlay", [](bool) { TestOverlay(); } },
        { L"ocr",     [](bool) { TestOcr(); } },
        { L"video",   [](bool) { TestVideo(); } },
        { L"update",  [](bool) { TestUpdate(); } },
    };
    const bool all = module && _wcsicmp(module, L"all") == 0;
    bool any = false;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    for (const Mod& m : kMods) {
        if (!all && (!module || _wcsicmp(module, m.name) != 0)) continue;
        any = true;
        const bool before = g_ok;
        g_ok = true;
        g_log += std::wstring(L"[") + m.name + L"]\n";
        QueryPerformanceCounter(&t0);
        m.run(otherInstance);
        QueryPerformanceCounter(&t1);
        wchar_t buf[96];
        swprintf_s(buf, L"=> %s %s (%.0f ms)\n\n", m.name, g_ok ? L"PASS" : L"FAIL",
                   static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart));
        g_log += buf;
        g_ok = g_ok && before;
    }
    if (!any) {
        Write(L"usage: Owlshot.exe --selftest <core|ui|overlay|ocr|video|update|all>\n");
        return 2;
    }
    g_log += g_ok ? L"SELFTEST PASS\n" : L"SELFTEST FAIL\n";
    Write(g_log);
    return g_ok ? 0 : 1;
}
