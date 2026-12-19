#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>

// In-place updater fed by GitHub Releases (no extra DLLs: WinHTTP, delay-loaded, only while a check or download runs).
// Flow: Update_Check → WM_APP_UPDATE → dialog → download Owlshot.exe to %TEMP% → a self-deleting .bat waits for this
// process to exit, copies the new exe over the running one, restarts it and removes the temp folder.
// User data (%APPDATA%\Owlshot\config.ini) is never touched.

// By numeric repository id (byr3xh4/owlshot = 1500495915), not owner/name: the id survives a user or repo rename and
// can never be claimed by someone else who registers a freed name (a name-based URL would then serve their releases).
inline constexpr wchar_t kUpdateApiUrl[] = L"https://api.github.com/repositories/1500495915/releases/latest";
inline constexpr char kUpdateAssetName[] = "Owlshot.exe";
// Only GitHub release downloads are fetched (they redirect to GitHub's own object storage).
inline constexpr char kUpdateDownloadPrefix[] = "https://github.com/";

struct UpdateRelease {
    std::wstring tag;        // "v1.2.0"
    std::wstring version;    // "1.2.0"
    std::wstring notes;      // release body (Markdown, \r removed)
    std::wstring assetUrl;   // browser_download_url of Owlshot.exe ("" when the release has none or no SHA-256 digest)
    uint64_t assetSize = 0;
    std::string sha256;      // asset "digest" from the API ("sha256:<hex>"), 64 lowercase hex chars
};

// Pure helpers (also used by --selftest update).
bool Update_ParseVersion(std::wstring_view text, int out[4]);             // "v1.2.3" → {1,2,3,0}
int Update_CompareVersions(std::wstring_view a, std::wstring_view b);     // <0 a older, 0 same, >0 a newer
bool Update_ParseRelease(const std::string& json, UpdateRelease& out);    // GitHub "release" JSON (UTF-8)
// SHA-256 of a file (or of `data` when `path` is empty) as 64 lowercase hex chars; "" on error (BCrypt, no extra DLL).
std::string Update_Sha256(const std::wstring& path, std::string_view data = {});
// UTF-8 batch file: waits for `pid` to exit, copies `newExe` over `target`, starts it (if `relaunch`), removes `tempDir`.
std::string Update_HelperScript(DWORD pid, const std::wstring& newExe, const std::wstring& target,
                                const std::wstring& tempDir, bool relaunch);
// Runs a helper script hidden and detached (cmd.exe /d /c).
bool Update_RunScript(const std::wstring& batPath, HANDLE* process = nullptr);

void Update_Check(bool manual);              // async; result arrives as WM_APP_UPDATE
bool Update_IsBusy();                        // a check or download is running
void Update_OnMessage(WPARAM wParam, LPARAM lParam);
bool Update_OnBalloonClick();                // true when the last balloon was "update available" (opens the dialog)
void Update_ForgetBalloon();                 // another balloon replaced ours
