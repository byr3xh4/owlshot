#include "emoji_catalog.h"
#include "gdiplus_inc.h"

#include <shellapi.h>
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <utility>

namespace {

// ---------------------------------------------------------------- minimal JSON reader (objects, arrays, strings, numbers, literals)

struct JVal {
    enum class T { Null, Str, Num, Arr, Obj, Bool } t = T::Null;
    std::string s;  // UTF-8
    std::vector<JVal> a;
    std::vector<std::pair<std::string, JVal>> o;

    const JVal* Get(const char* key) const {
        for (auto& kv : o)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

class JParser {
public:
    JParser(const char* p, const char* end) : p_(p), end_(end) {}

    bool Parse(JVal& out) {
        if (!Value(out, 0)) return false;
        Ws();
        return p_ == end_;
    }

private:
    const char* p_;
    const char* end_;

    void Ws() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\n' || *p_ == '\r' || *p_ == '\t')) ++p_;
    }

    static void PutUtf8(std::string& s, unsigned cp) {
        if (cp < 0x80) s += static_cast<char>(cp);
        else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool Hex4(unsigned& v) {
        if (end_ - p_ < 4) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = *p_++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool Str(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        ++p_;
        while (p_ < end_ && *p_ != '"') {
            if (*p_ != '\\') {
                out += *p_++;
                continue;
            }
            if (++p_ >= end_) return false;
            const char e = *p_++;
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                unsigned cp = 0;
                if (!Hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                    p_ += 2;
                    unsigned lo = 0;
                    if (!Hex4(lo)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                PutUtf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        if (p_ >= end_) return false;
        ++p_;
        return true;
    }

    bool Value(JVal& v, int depth) {
        if (depth > 16) return false;
        Ws();
        if (p_ >= end_) return false;
        const char c = *p_;
        if (c == '"') {
            v.t = JVal::T::Str;
            return Str(v.s);
        }
        if (c == '[') {
            v.t = JVal::T::Arr;
            ++p_;
            Ws();
            if (p_ < end_ && *p_ == ']') { ++p_; return true; }
            for (;;) {
                v.a.emplace_back();
                if (!Value(v.a.back(), depth + 1)) return false;
                Ws();
                if (p_ < end_ && *p_ == ',') { ++p_; continue; }
                if (p_ < end_ && *p_ == ']') { ++p_; return true; }
                return false;
            }
        }
        if (c == '{') {
            v.t = JVal::T::Obj;
            ++p_;
            Ws();
            if (p_ < end_ && *p_ == '}') { ++p_; return true; }
            for (;;) {
                Ws();
                std::string key;
                if (!Str(key)) return false;
                Ws();
                if (p_ >= end_ || *p_ != ':') return false;
                ++p_;
                v.o.emplace_back(std::move(key), JVal{});
                if (!Value(v.o.back().second, depth + 1)) return false;
                Ws();
                if (p_ < end_ && *p_ == ',') { ++p_; continue; }
                if (p_ < end_ && *p_ == '}') { ++p_; return true; }
                return false;
            }
        }
        auto lit = [&](const char* word, JVal::T t) {
            const size_t n = strlen(word);
            if (static_cast<size_t>(end_ - p_) < n || strncmp(p_, word, n) != 0) return false;
            p_ += n;
            v.t = t;
            return true;
        };
        if (c == 't') return lit("true", JVal::T::Bool);
        if (c == 'f') return lit("false", JVal::T::Bool);
        if (c == 'n') return lit("null", JVal::T::Null);
        if (c == '-' || (c >= '0' && c <= '9')) {
            v.t = JVal::T::Num;
            while (p_ < end_ && (*p_ == '-' || *p_ == '+' || *p_ == '.' || *p_ == 'e' || *p_ == 'E' || (*p_ >= '0' && *p_ <= '9')))
                v.s += *p_++;
            return true;
        }
        return false;
    }
};

std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring Lower(const std::wstring& s, const wchar_t* locale) {
    if (s.empty()) return s;
    const int n = LCMapStringEx(locale, LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING, s.c_str(), static_cast<int>(s.size()),
                                nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return s;
    std::wstring out(static_cast<size_t>(n), L'\0');
    LCMapStringEx(locale, LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING, s.c_str(), static_cast<int>(s.size()), out.data(), n,
                  nullptr, nullptr, 0);
    return out;
}

std::vector<EmojiCategory> g_cats;
std::vector<std::wstring> g_recent;
std::vector<std::wstring> g_recentDefault;
bool g_loaded = false;

struct GifEntry {
    std::wstring path;
    std::shared_ptr<const Image> frame;
};
std::vector<GifEntry> g_gifs;
constexpr size_t kMaxGifs = 24;
constexpr int kMaxGifSide = 512;

bool IsGifFile(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char head[6]{};
    DWORD got = 0;
    const BOOL ok = ReadFile(f, head, sizeof(head), &got, nullptr);
    CloseHandle(f);
    return ok && got == 6 && memcmp(head, "GIF8", 4) == 0;
}

// First frame -> premultiplied BGRA, scaled so the longest side is <= kMaxGifSide.
std::shared_ptr<const Image> DecodeFirstFrame(const std::wstring& path) {
    Gdiplus::Bitmap src(path.c_str());
    if (src.GetLastStatus() != Gdiplus::Ok) return nullptr;
    const int sw = static_cast<int>(src.GetWidth()), sh = static_cast<int>(src.GetHeight());
    if (sw <= 0 || sh <= 0) return nullptr;
    const double k = std::min(1.0, static_cast<double>(kMaxGifSide) / std::max(sw, sh));
    const int w = std::max(1, static_cast<int>(sw * k + 0.5)), h = std::max(1, static_cast<int>(sh * k + 0.5));
    Gdiplus::Bitmap dst(w, h, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics gr(&dst);
        gr.Clear(Gdiplus::Color(0, 0, 0, 0));
        gr.SetInterpolationMode(k < 1.0 ? Gdiplus::InterpolationModeHighQualityBicubic : Gdiplus::InterpolationModeNearestNeighbor);
        gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        if (gr.DrawImage(&src, 0, 0, w, h) != Gdiplus::Ok) return nullptr;
    }
    Gdiplus::BitmapData bd{};
    Gdiplus::Rect rc(0, 0, w, h);
    if (dst.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok) return nullptr;
    auto img = std::make_shared<Image>();
    img->w = w;
    img->h = h;
    img->px.resize(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        memcpy(img->px.data() + static_cast<size_t>(y) * w, static_cast<const BYTE*>(bd.Scan0) + static_cast<ptrdiff_t>(y) * bd.Stride,
               static_cast<size_t>(w) * 4);
    dst.UnlockBits(&bd);
    return img;
}

bool EncoderClsid(const wchar_t* mime, CLSID& out) {
    UINT num = 0, size = 0;
    if (Gdiplus::GetImageEncodersSize(&num, &size) != Gdiplus::Ok || size == 0) return false;
    std::vector<BYTE> buf(size);
    auto* enc = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, enc) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < num; ++i)
        if (wcscmp(enc[i].MimeType, mime) == 0) {
            out = enc[i].Clsid;
            return true;
        }
    return false;
}

std::wstring TempGifPath() {
    wchar_t dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, dir);
    wchar_t name[64];
    swprintf_s(name, L"Owlshot-gif-%llu.gif", static_cast<unsigned long long>(GetTickCount64()));
    return std::wstring(dir) + name;
}

} // namespace

bool Emoji_Load() {
    if (g_loaded) return true;
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(2), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
    const char* data = mem ? static_cast<const char*>(LockResource(mem)) : nullptr;
    const DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!data || size == 0) return false;
    JVal root;
    if (!JParser(data, data + size).Parse(root) || root.t != JVal::T::Obj) return false;
    const JVal* cats = root.Get("categories");
    if (!cats || cats->t != JVal::T::Arr) return false;
    std::vector<EmojiCategory> out;
    for (const JVal& c : cats->a) {
        EmojiCategory cat;
        for (auto [key, dst] : { std::pair{ "id", &cat.id }, std::pair{ "icon", &cat.icon }, std::pair{ "en", &cat.en }, std::pair{ "tr", &cat.tr } })
            if (const JVal* v = c.Get(key)) *dst = Wide(v->s);
        const JVal* list = c.Get("emojis");
        if (!list || list->t != JVal::T::Arr) return false;
        for (const JVal& e : list->a) {
            if (e.t != JVal::T::Arr || e.a.size() < 3) return false;
            cat.items.push_back(EmojiItem{ Wide(e.a[0].s), Lower(Wide(e.a[1].s), L"en-US"), Lower(Wide(e.a[2].s), L"tr-TR") });
        }
        out.push_back(std::move(cat));
    }
    g_recentDefault.clear();
    if (const JVal* rec = root.Get("recent_default"))
        for (const JVal& r : rec->a) g_recentDefault.push_back(Wide(r.s));
    if (g_recent.empty()) g_recent = g_recentDefault;
    g_cats = std::move(out);
    g_loaded = !g_cats.empty();
    return g_loaded;
}

void Emoji_Unload() {
    g_cats.clear();
    g_cats.shrink_to_fit();
    g_recentDefault.clear();
    g_recentDefault.shrink_to_fit();
    g_loaded = false;
}

const std::vector<EmojiCategory>& Emoji_Categories() { return g_cats; }

size_t Emoji_Count() {
    size_t n = 0;
    for (auto& c : g_cats) n += c.items.size();
    return n;
}

const std::vector<std::wstring>& Emoji_Recent() { return g_recent; }

void Emoji_PushRecent(const std::wstring& glyph) {
    if (glyph.empty()) return;
    g_recent.erase(std::remove(g_recent.begin(), g_recent.end(), glyph), g_recent.end());
    g_recent.insert(g_recent.begin(), glyph);
    if (g_recent.size() > 30) g_recent.resize(30);
}

std::vector<std::wstring> Emoji_Search(const std::wstring& query) {
    std::vector<std::wstring> out;
    const size_t a = query.find_first_not_of(L' '), b = query.find_last_not_of(L' ');
    if (a == std::wstring::npos) return out;
    const std::wstring q = Lower(query.substr(a, b - a + 1), g_lang.load() == Lang::TR ? L"tr-TR" : L"en-US");
    for (auto& c : g_cats)
        for (auto& e : c.items)
            if (e.glyph == q || e.en.find(q) != std::wstring::npos || e.tr.find(q) != std::wstring::npos) {
                out.push_back(e.glyph);
                if (out.size() >= 200) return out;
            }
    return out;
}

bool Gif_Add(const std::wstring& path) {
    if (!IsGifFile(path)) return false;
    for (auto& g : g_gifs)
        if (_wcsicmp(g.path.c_str(), path.c_str()) == 0) return true;
    auto frame = DecodeFirstFrame(path);
    if (!frame) return false;
    g_gifs.insert(g_gifs.begin(), GifEntry{ path, std::move(frame) });
    if (g_gifs.size() > kMaxGifs) g_gifs.resize(kMaxGifs);
    return true;
}

int Gif_AddFromDrop(HDROP drop) {
    int added = 0;
    const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; ++i) {
        wchar_t path[MAX_PATH * 2]{};
        if (DragQueryFileW(drop, i, path, static_cast<UINT>(std::size(path))) && Gif_Add(path)) ++added;
    }
    return added;
}

int Gif_AddFromClipboard(HWND owner) {
    if (!OpenClipboard(owner)) return 0;
    int added = 0;
    if (HANDLE h = GetClipboardData(CF_HDROP)) {
        added = Gif_AddFromDrop(static_cast<HDROP>(h));
    } else if (const UINT fmt = RegisterClipboardFormatW(L"GIF"); fmt && IsClipboardFormatAvailable(fmt)) {
        if (HANDLE g = GetClipboardData(fmt)) {
            const SIZE_T size = GlobalSize(g);
            if (const void* p = GlobalLock(g)) {
                const std::wstring path = TempGifPath();
                HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
                DWORD wrote = 0;
                const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, p, static_cast<DWORD>(size), &wrote, nullptr) && wrote == size;
                if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
                GlobalUnlock(g);
                if (ok && Gif_Add(path)) ++added;
                else DeleteFileW(path.c_str());
            }
        }
    }
    CloseClipboard();
    return added;
}

size_t Gif_Count() { return g_gifs.size(); }

std::shared_ptr<const Image> Gif_Frame(size_t index) {
    if (index >= g_gifs.size()) return nullptr;
    GifEntry& e = g_gifs[index];
    if (!e.frame) e.frame = DecodeFirstFrame(e.path);
    return e.frame;
}

void Gif_ReleaseFrames() {
    for (auto& g : g_gifs) g.frame.reset();
}

bool Gif_SearchAvailable() { return false; }

bool EmojiCatalog_SelfTest(std::wstring& log) {
    bool ok = true;
    auto line = [&](bool pass, const std::wstring& text) {
        log += (pass ? L"  ok   " : L"  FAIL ") + text + L"\n";
        ok = ok && pass;
    };
    const bool loaded = Emoji_Load();
    bool fields = loaded;
    for (auto& c : Emoji_Categories()) {
        fields = fields && !c.id.empty() && !c.icon.empty() && !c.en.empty() && !c.tr.empty() && !c.items.empty();
        for (auto& e : c.items) fields = fields && !e.glyph.empty() && !e.en.empty() && !e.tr.empty();
    }
    line(loaded && Emoji_Categories().size() == 8 && Emoji_Count() >= 1000 && fields && Emoji_Recent().size() >= 10,
         L"shared emoji catalog: " + std::to_wstring(Emoji_Categories().size()) + L" categories, " + std::to_wstring(Emoji_Count()) +
             L" emoji, EN+TR keywords");
    const Lang saved = g_lang.load();
    g_lang.store(Lang::TR);
    const auto tr = Emoji_Search(L"KALP");
    g_lang.store(Lang::EN);
    const auto en = Emoji_Search(L"thumbs");
    g_lang.store(saved);
    const bool heart = std::find(tr.begin(), tr.end(), std::wstring(L"\u2764\uFE0F")) != tr.end();
    const bool thumbs = !en.empty() && en.front() == L"\U0001F44D";
    line(heart && thumbs && Emoji_Search(L"zzzqqq").empty(), L"emoji search (TR \"KALP\", EN \"thumbs\", no match)");
    Emoji_PushRecent(L"\U0001F680");
    line(Emoji_Recent().front() == L"\U0001F680", L"recent emoji");

    // GIF: encode a 2-frame-free 40x20 GIF with GDI+, import it, decode its first frame.
    bool gifOk = false;
    CLSID clsid{};
    const std::wstring path = TempGifPath();
    if (EncoderClsid(L"image/gif", clsid)) {
        Gdiplus::Bitmap bmp(40, 20, PixelFormat32bppARGB);
        {
            Gdiplus::Graphics gr(&bmp);
            gr.Clear(Gdiplus::Color(255, 255, 71, 87));
        }
        if (bmp.Save(path.c_str(), &clsid, nullptr) == Gdiplus::Ok) {
            const size_t before = Gif_Count();
            gifOk = Gif_Add(path) && Gif_Count() == before + 1;
            const auto frame = gifOk ? Gif_Frame(0) : nullptr;
            gifOk = gifOk && frame && frame->w == 40 && frame->h == 20 && ((frame->px[0] >> 16) & 0xFF) > 200;
            gifOk = gifOk && !Gif_Add(L"C:\\Windows\\win.ini");
        }
    }
    line(gifOk, L"GIF sticker import + first-frame decode");
    if (!g_gifs.empty() && g_gifs.front().path == path) g_gifs.erase(g_gifs.begin());
    DeleteFileW(path.c_str());
    line(!Gif_SearchAvailable(), L"GIF search offline (no API key configured)");
    Emoji_Unload();
    return ok;
}
