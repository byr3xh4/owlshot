#pragma once
#include <windows.h>
#include <memory>
#include <string>
#include <vector>
#include "image_utils.h"
#include "localization.h"

// Shared emoji catalog (`shared/emoji_catalog.json`, embedded as RCDATA resource 2; macOS bundles the same file).
// Parsed lazily when the picker opens and released with the overlay; only the Recent list and GIF paths stay.

struct EmojiItem {
    std::wstring glyph;
    std::wstring en;  // lowercase search keywords
    std::wstring tr;
};

struct EmojiCategory {
    std::wstring id, icon, en, tr;
    std::vector<EmojiItem> items;
};

bool Emoji_Load();    // idempotent; false if the resource is missing or malformed
void Emoji_Unload();  // frees the parsed catalog (Recent and GIF paths are kept)
const std::vector<EmojiCategory>& Emoji_Categories();
size_t Emoji_Count();

// Recent picks (most recent first, max 30), seeded with the catalog's `recent_default`.
const std::vector<std::wstring>& Emoji_Recent();
void Emoji_PushRecent(const std::wstring& glyph);

// Case-insensitive (Turkish-aware) substring search over EN + TR keywords; max 200 results.
std::vector<std::wstring> Emoji_Search(const std::wstring& query);

// ---- GIF stickers (custom local .gif files; first frame is stamped on the static screenshot).
// Paths persist for the session; decoded frames (premultiplied BGRA, longest side <= 512 px) are released with the overlay.
bool Gif_Add(const std::wstring& path);          // false if it is not a readable GIF
int Gif_AddFromClipboard(HWND owner);            // .gif files (CF_HDROP) or raw "GIF" data; returns how many were added
int Gif_AddFromDrop(HDROP drop);
size_t Gif_Count();
std::shared_ptr<const Image> Gif_Frame(size_t index);  // decodes on first use
void Gif_ReleaseFrames();
// Online GIF search hook: no provider/API key is configured in this build, so the picker shows the offline state.
bool Gif_SearchAvailable();

// --selftest: catalog shape + search + GIF decode round-trip.
bool EmojiCatalog_SelfTest(std::wstring& log);
