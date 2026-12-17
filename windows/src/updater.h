#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>

// In-place updater fed by GitHub Releases (no extra DLLs: WinHTTP, delay-loaded, only while a check or download runs).
// Flow: Update_Check → WM_APP_UPDATE → dialog → download Owlshot.exe to %TEMP% → a self-deleting .bat waits for this
// process to exit, copies the new exe over the running one, restarts it and removes the temp folder.
// User data (%APPDATA%\Owlshot\config.ini) is never touched.

inline constexpr wchar_t kUpdateApiUrl[] = L"https://api.github.com/repos/byr3xh4/owlshot/releases/latest";
inline constexpr char kUpdateAssetName[] = "Owlshot.exe";

struct UpdateRelease {
    std::wstring tag;        // "v1.2.0"
    std::wstring version;    // "1.2.0"
    std::wstring notes;      // release body (Markdown, \r removed)
    std::wstring assetUrl;   // browser_download_url of Owlshot.exe ("" when the release has none)
    uint64_t assetSize = 0;
};

// Pure helpers (also used by --selftest update).
bool Update_ParseVersion(std::wstring_view text, int out[4]);             // "v1.2.3" → {1,2,3,0}
int Update_CompareVersions(std::wstring_view a, std::wstring_view b);     // <0 a older, 0 same, >0 a newer
bool Update_ParseRelease(const std::string& json, UpdateRelease& out);    // GitHub "release" JSON (UTF-8)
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
