#include "updater.h"
#include "app.h"
#include "localization.h"
#include "main_window.h"
#include "tray.h"
#include "version.h"

#include <bcrypt.h>
#include <commctrl.h>
#include <winhttp.h>
#include <atomic>
#include <cwchar>
#include <memory>

namespace {

// ---------------------------------------------------------------- text helpers

std::wstring Wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string Utf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// ---------------------------------------------------------------- minimal JSON reading

bool IsWs(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// Position of the value of `"key":` at or after `from` (whitespace skipped), npos when absent.
size_t FindKey(const std::string& j, const char* key, size_t from) {
    const std::string pat = std::string("\"") + key + "\"";
    for (size_t p = j.find(pat, from); p != std::string::npos; p = j.find(pat, p + 1)) {
        size_t q = p + pat.size();
        while (q < j.size() && IsWs(j[q])) ++q;
        if (q >= j.size() || j[q] != ':') continue;
        ++q;
        while (q < j.size() && IsWs(j[q])) ++q;
        return q;
    }
    return std::string::npos;
}

int Hex4(const std::string& j, size_t p) {
    if (p + 4 > j.size()) return -1;
    int v = 0;
    for (size_t i = p; i < p + 4; ++i) {
        const char c = j[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

// JSON string at `p` (must be '"'), escapes decoded to UTF-8. `null` gives "" and true.
bool ReadString(const std::string& j, size_t p, std::string& out) {
    out.clear();
    if (p == std::string::npos || p >= j.size()) return false;
    if (j.compare(p, 4, "null") == 0) return true;
    if (j[p] != '"') return false;
    for (size_t i = p + 1; i < j.size(); ++i) {
        const char c = j[i];
        if (c == '"') return true;
        if (c != '\\') {
            out += c;
            continue;
        }
        if (++i >= j.size()) return false;
        switch (j[i]) {
        case '"':  out += '"'; break;
        case '\\': out += '\\'; break;
        case '/':  out += '/'; break;
        case 'b':  out += '\b'; break;
        case 'f':  out += '\f'; break;
        case 'n':  out += '\n'; break;
        case 'r':  out += '\r'; break;
        case 't':  out += '\t'; break;
        case 'u': {
            int cp = Hex4(j, i + 1);
            if (cp < 0) return false;
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < j.size() && j[i + 1] == '\\' && j[i + 2] == 'u') {
                const int lo = Hex4(j, i + 3);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                }
            }
            AppendUtf8(out, static_cast<uint32_t>(cp));
            break;
        }
        default: return false;
        }
    }
    return false;
}

bool ReadNumber(const std::string& j, size_t p, uint64_t& out) {
    out = 0;
    if (p == std::string::npos || p >= j.size() || j[p] < '0' || j[p] > '9') return false;
    for (; p < j.size() && j[p] >= '0' && j[p] <= '9'; ++p) out = out * 10 + static_cast<uint64_t>(j[p] - '0');
    return true;
}

// ---------------------------------------------------------------- HTTP (WinHTTP, delay-loaded)

// GET `url`; the body goes to `body` or, when `file` is set, into that file. Follows redirects (https → https).
bool HttpGet(const std::wstring& url, std::string* body, HANDLE file, uint64_t* received) {
    URL_COMPONENTS uc{ sizeof(uc) };
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    uc.dwExtraInfoLength = 1;  // query string is appended to the path below
    std::wstring extra;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) return false;
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength) extra.assign(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    const std::wstring object = std::wstring(path) + extra;

    const std::wstring agent = std::wstring(L"Owlshot-Updater/") + OWLSHOT_VERSION_WSTR;
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    bool ok = false;
    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (req) {
        const wchar_t* headers = body ? L"Accept: application/vnd.github+json\r\n" : L"Accept: application/octet-stream\r\n";
        if (WinHttpSendRequest(req, headers, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, len = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &len, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                ok = true;
                char buf[16384];
                uint64_t total = 0;
                for (;;) {
                    DWORD got = 0;
                    if (!WinHttpReadData(req, buf, sizeof(buf), &got)) { ok = false; break; }
                    if (got == 0) break;
                    total += got;
                    if (body) {
                        body->append(buf, got);
                        if (body->size() > 4u * 1024u * 1024u) { ok = false; break; }  // a release JSON is a few KB
                    } else {
                        DWORD written = 0;
                        if (!WriteFile(file, buf, got, &written, nullptr) || written != got) { ok = false; break; }
                    }
                }
                if (received) *received = total;
            }
        }
        WinHttpCloseHandle(req);
    }
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

// ---------------------------------------------------------------- state

enum UpdMsg : WPARAM { MsgChecked = 1, MsgDownloaded = 2 };

struct CheckResult {
    bool manual = false;
    bool ok = false;
    UpdateRelease rel;
};

struct DownloadResult {
    bool ok = false;
    bool badChecksum = false;  // downloaded completely but the SHA-256 differs from the release digest
    std::wstring dir, exe;
};

std::atomic<bool> g_busy{ false };
UpdateRelease g_pending;      // newer release found by the last check
bool g_hasPending = false;
bool g_balloonIsUpdate = false;

void Post(UpdMsg kind, void* payload) {
    if (!PostMessageW(App_Host(), WM_APP_UPDATE, kind, reinterpret_cast<LPARAM>(payload))) {
        if (kind == MsgChecked) delete static_cast<CheckResult*>(payload);
        else delete static_cast<DownloadResult*>(payload);
        g_busy = false;
    }
}

DWORD WINAPI CheckThread(void* p) {
    auto* r = static_cast<CheckResult*>(p);
    std::string json;
    r->ok = HttpGet(kUpdateApiUrl, &json, nullptr, nullptr) && Update_ParseRelease(json, r->rel);
    Post(MsgChecked, r);
    return 0;
}

DWORD WINAPI DownloadThread(void* p) {
    auto* r = static_cast<DownloadResult*>(p);
    HANDLE f = CreateFileW(r->exe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        uint64_t got = 0;
        r->ok = HttpGet(g_pending.assetUrl, nullptr, f, &got) && got > 0 &&
                (g_pending.assetSize == 0 || got == g_pending.assetSize);
        CloseHandle(f);
        if (r->ok) {  // must match the release's SHA-256 digest exactly (corrupted / truncated / swapped file)
            r->ok = !g_pending.sha256.empty() && Update_Sha256(r->exe) == g_pending.sha256;
            r->badChecksum = !r->ok;
        }
        if (r->ok) {  // and be a PE image
            char mz[2] = {};
            DWORD read = 0;
            HANDLE h = CreateFileW(r->exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            r->ok = h != INVALID_HANDLE_VALUE && ReadFile(h, mz, 2, &read, nullptr) && read == 2 && mz[0] == 'M' && mz[1] == 'Z';
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
    }
    Post(MsgDownloaded, r);
    return 0;
}

bool StartThread(LPTHREAD_START_ROUTINE fn, void* arg) {
    HANDLE t = CreateThread(nullptr, 64 * 1024, fn, arg, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!t) return false;
    CloseHandle(t);
    return true;
}

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return std::wstring(buf, n);
}

std::wstring DirOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool CanWriteNextToExe() {
    const std::wstring probe = DirOf(ExePath()) + L"\\.owlshot-update-probe";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

HRESULT CALLBACK DialogProc(HWND hwnd, UINT msg, WPARAM, LPARAM, LONG_PTR) {
    if (msg == TDN_CREATED) App_ForceForeground(hwnd);
    return S_OK;
}

constexpr int kBtnUpdate = 100;
constexpr int kBtnLater = 101;

// Simple message (up to date / errors).
void Message(const wchar_t* instruction, const std::wstring& content, PCWSTR icon) {
    if (App_Headless()) return;
    TASKDIALOGCONFIG c{ sizeof(c) };
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    c.hInstance = App_Instance();
    c.pszWindowTitle = T(S::UpdSection);
    c.pszMainIcon = icon;
    c.pszMainInstruction = instruction;
    c.pszContent = content.c_str();
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    c.pfCallback = DialogProc;
    TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
}

void Fail(S text) { Message(T(S::UpdFailed), T(text), TD_ERROR_ICON); }

void StartDownload() {
    if (g_busy.exchange(true)) return;
    if (g_pending.assetUrl.empty()) {
        g_busy = false;
        Fail(S::UpdNoAsset);
        return;
    }
    if (!CanWriteNextToExe()) {
        g_busy = false;
        Fail(S::UpdNoWrite);
        return;
    }
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t dir[MAX_PATH];
    swprintf_s(dir, L"%sOwlshot-update-%lu-%llu", tmp, GetCurrentProcessId(), GetTickCount64());
    auto* r = new DownloadResult;
    r->dir = dir;
    r->exe = r->dir + L"\\Owlshot.exe";
    if (!CreateDirectoryW(dir, nullptr) || !StartThread(DownloadThread, r)) {
        RemoveDirectoryW(dir);
        delete r;
        g_busy = false;
        Fail(S::UpdTryAgain);
        return;
    }
    App_Toast(T(S::UpdSection), T(S::UpdDownloading));
    MainWindow_Refresh();
}

void ShowDialog() {
    if (App_Headless() || !g_hasPending) return;
    wchar_t title[160], current[160];
    swprintf_s(title, T(S::UpdAvailableFmt), g_pending.version.c_str());
    swprintf_s(current, T(S::UpdCurrentFmt), OWLSHOT_VERSION_WSTR);
    std::wstring notes = g_pending.notes;
    if (notes.size() > 3000) notes = notes.substr(0, 3000) + L"…";
    const TASKDIALOG_BUTTON buttons[] = { { kBtnUpdate, T(S::UpdNow) }, { kBtnLater, T(S::UpdLater) } };
    TASKDIALOGCONFIG c{ sizeof(c) };
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_HICON_MAIN | (notes.empty() ? 0 : TDF_EXPANDED_BY_DEFAULT);
    c.hInstance = App_Instance();
    c.pszWindowTitle = T(S::UpdSection);
    c.hMainIcon = App_Icon(true);
    c.pszMainInstruction = title;
    c.pszContent = current;
    c.pszExpandedInformation = notes.empty() ? nullptr : notes.c_str();
    c.pszExpandedControlText = T(S::UpdReleaseNotes);
    c.pszCollapsedControlText = T(S::UpdReleaseNotes);
    c.pButtons = buttons;
    c.cButtons = static_cast<UINT>(std::size(buttons));
    c.nDefaultButton = kBtnUpdate;
    c.pfCallback = DialogProc;
    int pressed = 0;
    if (SUCCEEDED(TaskDialogIndirect(&c, &pressed, nullptr, nullptr)) && pressed == kBtnUpdate) StartDownload();
}

void Install(const DownloadResult& r) {
    const std::wstring bat = r.dir + L"\\update.bat";
    const std::string script = Update_HelperScript(GetCurrentProcessId(), r.exe, ExePath(), r.dir, true);
    HANDLE f = CreateFileW(bat.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool saved = f != INVALID_HANDLE_VALUE &&
                       WriteFile(f, script.data(), static_cast<DWORD>(script.size()), &written, nullptr) &&
                       written == script.size();
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!saved || !Update_RunScript(bat)) {
        DeleteFileW(bat.c_str());
        DeleteFileW(r.exe.c_str());
        RemoveDirectoryW(r.dir.c_str());
        Fail(S::UpdTryAgain);
        return;
    }
    App_Post(AppCmd::Exit);  // the helper waits for this process, swaps the exe and restarts it
}

} // namespace

// ---------------------------------------------------------------- public

bool Update_ParseVersion(std::wstring_view text, int out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = 0;
    size_t p = 0;
    while (p < text.size() && (text[p] == L' ' || text[p] == L'v' || text[p] == L'V')) ++p;
    int part = 0;
    bool any = false;
    while (p < text.size() && part < 4) {
        if (text[p] < L'0' || text[p] > L'9') break;
        int v = 0;
        while (p < text.size() && text[p] >= L'0' && text[p] <= L'9') {
            v = v * 10 + (text[p] - L'0');
            if (v > 99999) return false;
            ++p;
        }
        out[part++] = v;
        any = true;
        if (p < text.size() && text[p] == L'.') ++p;
        else break;
    }
    return any;
}

int Update_CompareVersions(std::wstring_view a, std::wstring_view b) {
    int va[4], vb[4];
    Update_ParseVersion(a, va);
    Update_ParseVersion(b, vb);
    for (int i = 0; i < 4; ++i)
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return 0;
}

bool Update_ParseRelease(const std::string& json, UpdateRelease& out) {
    out = UpdateRelease{};
    std::string s;
    if (!ReadString(json, FindKey(json, "tag_name", 0), s) || s.empty()) return false;
    out.tag = Wide(s);
    int v[4];
    if (!Update_ParseVersion(out.tag, v)) return false;
    out.version = out.tag;
    while (!out.version.empty() && (out.version[0] == L'v' || out.version[0] == L'V')) out.version.erase(0, 1);

    if (ReadString(json, FindKey(json, "body", 0), s)) {
        out.notes = Wide(s);
        std::erase(out.notes, L'\r');
        while (!out.notes.empty() && (out.notes.back() == L'\n' || out.notes.back() == L' ')) out.notes.pop_back();
    }

    const size_t assets = FindKey(json, "assets", 0);
    if (assets != std::string::npos) {
        for (size_t p = FindKey(json, "name", assets); p != std::string::npos; p = FindKey(json, "name", p + 1)) {
            if (!ReadString(json, p, s) || s != kUpdateAssetName) continue;
            // browser_download_url closes each asset object, so this asset's digest sits between its name and its url.
            const size_t urlAt = FindKey(json, "browser_download_url", p);
            const size_t digestAt = FindKey(json, "digest", p);
            std::string url, digest;
            const bool hasDigest = digestAt < urlAt && ReadString(json, digestAt, digest) && digest.size() == 7 + 64 &&
                                   digest.rfind("sha256:", 0) == 0 &&
                                   digest.find_first_not_of("0123456789abcdefABCDEF", 7) == std::string::npos;
            // No verifiable digest or a non-GitHub url: no download offered at all.
            if (hasDigest && ReadString(json, urlAt, url) && url.rfind(kUpdateDownloadPrefix, 0) == 0) {
                out.assetUrl = Wide(url);
                out.sha256 = digest.substr(7);
                for (char& c : out.sha256) c = static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
                ReadNumber(json, FindKey(json, "size", p), out.assetSize);
            }
            break;
        }
    }
    return true;
}

std::string Update_Sha256(const std::wstring& path, std::string_view data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32] = {};
    bool ok = BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0));
    if (ok && path.empty()) {
        ok = BCRYPT_SUCCESS(BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                                           static_cast<ULONG>(data.size()), 0));
    } else if (ok) {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        ok = f != INVALID_HANDLE_VALUE;
        char buf[65536];
        for (DWORD got = 0; ok;) {
            if (!ReadFile(f, buf, sizeof(buf), &got, nullptr)) ok = false;
            else if (got == 0) break;
            else ok = BCRYPT_SUCCESS(BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf), got, 0));
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0));
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    for (unsigned char b : digest) {
        hex += kHex[b >> 4];
        hex += kHex[b & 15];
    }
    return hex;
}

std::string Update_HelperScript(DWORD pid, const std::wstring& newExe, const std::wstring& target,
                                const std::wstring& tempDir, bool relaunch) {
    auto q = [](std::wstring s) {  // %VAR% expansion must not touch paths
        for (size_t p = s.find(L'%'); p != std::wstring::npos; p = s.find(L'%', p + 2)) s.insert(p, 1, L'%');
        return L"\"" + s + L"\"";
    };
    wchar_t id[16];
    swprintf_s(id, L"%lu", pid);
    std::wstring b;
    b += L"@echo off\r\n";
    b += L"chcp 65001 >nul\r\n";
    b += L"cd /d \"%TEMP%\"\r\n";
    b += L"set n=0\r\n";
    b += L":wait\r\n";  // up to ~2 min for the app to exit
    b += std::wstring(L"tasklist /FI \"PID eq ") + id + L"\" /NH 2>nul | find \" " + id + L" \" >nul || goto ready\r\n";
    b += L"set /a n+=1\r\n";
    b += L"if %n% geq 120 goto done\r\n";
    b += L"ping -n 2 127.0.0.1 >nul\r\n";
    b += L"goto wait\r\n";
    b += L":ready\r\n";
    b += L"set n=0\r\n";
    b += L":copy\r\n";  // the image can stay locked for a moment after exit
    b += L"copy /Y /B " + q(newExe) + L" " + q(target) + L" >nul 2>&1 && goto launch\r\n";
    b += L"set /a n+=1\r\n";
    b += L"if %n% geq 20 goto launch\r\n";  // give up: restart the old version
    b += L"ping -n 2 127.0.0.1 >nul\r\n";
    b += L"goto copy\r\n";
    b += L":launch\r\n";
    if (relaunch) b += L"start \"\" " + q(target) + L"\r\n";
    b += L":done\r\n";
    b += L"(goto) 2>nul & rmdir /s /q " + q(tempDir) + L"\r\n";  // removes the folder and this script
    return Utf8(b);
}

bool Update_RunScript(const std::wstring& batPath, HANDLE* process) {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring cmd = std::wstring(sys) + L"\\cmd.exe";
    std::wstring line = L"\"" + cmd + L"\" /d /q /c \"\"" + batPath + L"\"\"";
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(cmd.c_str(), line.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB, nullptr, tmp, &si, &pi) &&
        !CreateProcessW(cmd.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
                        nullptr, tmp, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    if (process) *process = pi.hProcess;
    else CloseHandle(pi.hProcess);
    return true;
}

void Update_Check(bool manual) {
    if (App_Headless()) return;
    if (g_busy.exchange(true)) {
        if (manual && g_hasPending) ShowDialog();
        return;
    }
    auto* r = new CheckResult;
    r->manual = manual;
    if (!StartThread(CheckThread, r)) {
        delete r;
        g_busy = false;
        if (manual) Message(T(S::UpdSection), T(S::UpdCheckFailed), TD_WARNING_ICON);
        return;
    }
    if (manual) MainWindow_Refresh();
}

bool Update_IsBusy() { return g_busy.load(); }

void Update_OnMessage(WPARAM wParam, LPARAM lParam) {
    if (wParam == MsgChecked) {
        std::unique_ptr<CheckResult> r(reinterpret_cast<CheckResult*>(lParam));
        g_busy = false;
        MainWindow_Refresh();
        App_TrimMemory();
        if (!r->ok) {
            if (r->manual) Message(T(S::UpdSection), T(S::UpdCheckFailed), TD_WARNING_ICON);
            return;
        }
        if (Update_CompareVersions(r->rel.version, OWLSHOT_VERSION_WSTR) <= 0) {
            g_hasPending = false;
            if (r->manual) {
                wchar_t buf[160];
                swprintf_s(buf, T(S::UpdUpToDateFmt), OWLSHOT_VERSION_WSTR);
                Message(T(S::UpdUpToDate), buf, TD_INFORMATION_ICON);
            }
            return;
        }
        g_pending = std::move(r->rel);
        g_hasPending = true;
        if (r->manual) {
            ShowDialog();
        } else {
            wchar_t title[160];
            swprintf_s(title, T(S::UpdAvailableFmt), g_pending.version.c_str());
            Tray_Balloon(title, T(S::UpdClickToUpdate));
            g_balloonIsUpdate = true;
        }
    } else if (wParam == MsgDownloaded) {
        std::unique_ptr<DownloadResult> r(reinterpret_cast<DownloadResult*>(lParam));
        g_busy = false;
        MainWindow_Refresh();
        App_TrimMemory();
        if (!r->ok) {
            DeleteFileW(r->exe.c_str());
            RemoveDirectoryW(r->dir.c_str());
            Fail(r->badChecksum ? S::UpdBadChecksum : S::UpdTryAgain);
            return;
        }
        Install(*r);
    }
}

bool Update_OnBalloonClick() {
    if (!g_balloonIsUpdate) return false;
    g_balloonIsUpdate = false;
    ShowDialog();
    return true;
}

void Update_ForgetBalloon() { g_balloonIsUpdate = false; }
