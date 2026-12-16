#include <unknwn.h>  // must precede winrt/base.h so classic COM interop works
#include "ocr_engine.h"
#include "app.h"

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

namespace ocr = winrt::Windows::Media::Ocr;
namespace img = winrt::Windows::Graphics::Imaging;

std::thread g_worker;
std::atomic<bool> g_busy{ false };

// Bilinear resize of an opaque BGRA image.
Image Resize(const Image& src, int w, int h) {
    Image out;
    out.w = w;
    out.h = h;
    out.px.resize(static_cast<size_t>(w) * h);
    const float fx = static_cast<float>(src.w) / w, fy = static_cast<float>(src.h) / h;
    for (int y = 0; y < h; ++y) {
        const float sy = std::clamp((y + 0.5f) * fy - 0.5f, 0.0f, static_cast<float>(src.h - 1));
        const int y0 = static_cast<int>(sy), y1 = std::min(y0 + 1, src.h - 1);
        const float ty = sy - static_cast<float>(y0);
        const uint32_t* r0 = &src.px[static_cast<size_t>(y0) * src.w];
        const uint32_t* r1 = &src.px[static_cast<size_t>(y1) * src.w];
        for (int x = 0; x < w; ++x) {
            const float sx = std::clamp((x + 0.5f) * fx - 0.5f, 0.0f, static_cast<float>(src.w - 1));
            const int x0 = static_cast<int>(sx), x1 = std::min(x0 + 1, src.w - 1);
            const float tx = sx - static_cast<float>(x0);
            uint32_t v = 0xFF000000u;
            for (int c = 0; c < 24; c += 8) {
                const float a = static_cast<float>((r0[x0] >> c) & 0xFF), b = static_cast<float>((r0[x1] >> c) & 0xFF);
                const float d = static_cast<float>((r1[x0] >> c) & 0xFF), e = static_cast<float>((r1[x1] >> c) & 0xFF);
                const float top = a + (b - a) * tx, bot = d + (e - d) * tx;
                v |= static_cast<uint32_t>(std::lround(top + (bot - top) * ty)) << c;
            }
            out.px[static_cast<size_t>(y) * w + x] = v;
        }
    }
    return out;
}

ocr::OcrEngine PickEngine() {
    // 1) The user's Windows profile languages (honours their own priority list).
    if (auto e = ocr::OcrEngine::TryCreateFromUserProfileLanguages()) return e;
    // 2) Any installed recognizer, Turkish first, then English, then whatever exists.
    auto langs = ocr::OcrEngine::AvailableRecognizerLanguages();
    for (const wchar_t* want : { L"tr", L"en" }) {
        for (const auto& l : langs) {
            const std::wstring tag{ l.LanguageTag() };
            if (_wcsnicmp(tag.c_str(), want, 2) == 0)
                if (auto e = ocr::OcrEngine::TryCreateFromLanguage(l)) return e;
        }
    }
    for (const auto& l : langs)
        if (auto e = ocr::OcrEngine::TryCreateFromLanguage(l)) return e;
    return nullptr;
}

// Lines in reading order; a vertical gap wider than ~1 line height starts a new paragraph.
std::wstring Assemble(const ocr::OcrResult& res) {
    std::wstring out;
    float prevBottom = -1.0f, prevHeight = 0.0f;
    for (const auto& line : res.Lines()) {
        std::wstring text{ line.Text() };
        if (text.empty()) continue;
        float top = 1e9f, bottom = -1e9f;
        for (const auto& w : line.Words()) {
            const auto r = w.BoundingRect();
            top = std::min(top, r.Y);
            bottom = std::max(bottom, r.Y + r.Height);
        }
        const float height = bottom > top ? bottom - top : 0.0f;
        if (!out.empty()) {
            out += L"\r\n";
            const float ref = std::max(prevHeight, height);
            if (prevBottom >= 0.0f && ref > 0.0f && top - prevBottom > ref * 1.1f) out += L"\r\n";
        }
        out += text;
        prevBottom = bottom;
        prevHeight = height;
    }
    return out;
}

// Child-process side: recognise `src` with the native engine. Runs only inside "Owlshot.exe --ocr-worker".
std::wstring Recognize(Image src, bool& engineOk) {
    std::wstring text;
    engineOk = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            if (auto engine = PickEngine()) {
                engineOk = true;
                // Small UI text recognises far better at 2x; very large captures must fit MaxImageDimension.
                const int maxDim = static_cast<int>(ocr::OcrEngine::MaxImageDimension());
                float scale = 1.0f;
                if (std::max(src.w, src.h) * 2 <= maxDim && static_cast<long long>(src.w) * src.h <= 2'500'000LL) scale = 2.0f;
                else if (std::max(src.w, src.h) > maxDim) scale = static_cast<float>(maxDim) / static_cast<float>(std::max(src.w, src.h));
                if (scale != 1.0f) {
                    const int sw = std::max(1, static_cast<int>(std::lround(src.w * scale)));
                    const int sh = std::max(1, static_cast<int>(std::lround(src.h * scale)));
                    src = Resize(src, sw, sh);
                }
                const uint32_t bytes = static_cast<uint32_t>(src.px.size() * sizeof(uint32_t));
                const int w = src.w, h = src.h;
                img::SoftwareBitmap bmp{ nullptr };
                {
                    winrt::Windows::Storage::Streams::Buffer buf(bytes);
                    std::memcpy(buf.data(), src.px.data(), bytes);
                    buf.Length(bytes);
                    src = Image{};
                    bmp = img::SoftwareBitmap::CreateCopyFromBuffer(buf, img::BitmapPixelFormat::Bgra8, w, h,
                                                                    img::BitmapAlphaMode::Premultiplied);
                }
                text = Assemble(engine.RecognizeAsync(bmp).get());
                bmp.Close();
            }
        } catch (...) {
        }
        winrt::uninit_apartment();
    } catch (...) {
    }
    return text;
}

std::wstring SelfPath() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

// Host side. The Windows OCR runtime keeps ~100 MB of model memory committed for the life of the process,
// so recognition runs in a short-lived "Owlshot.exe --ocr-worker" child: when it exits, all of it is gone.
// Image in: an inherited shared-memory section [int32 w][int32 h][BGRA...]. Text out: an inherited pipe
// [uint32 engineOk][UTF-16 text...].
void Run(Image src, OcrTarget target) {
    auto* result = new OcrResult{};
    result->target = target;

    const size_t bytes = 8 + src.px.size() * sizeof(uint32_t);
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE,
                                    static_cast<DWORD>(static_cast<unsigned long long>(bytes) >> 32),
                                    static_cast<DWORD>(bytes & 0xFFFFFFFFu), nullptr);
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (map && CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
        if (auto* view = static_cast<uint8_t*>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, bytes))) {
            const int32_t dims[2] = { src.w, src.h };
            std::memcpy(view, dims, 8);
            std::memcpy(view + 8, src.px.data(), bytes - 8);
            UnmapViewOfFile(view);
            src = Image{};

            std::wstring cmd = L"\"" + SelfPath() + L"\" --ocr-worker " +
                               std::to_wstring(reinterpret_cast<uintptr_t>(map)) + L" " +
                               std::to_wstring(reinterpret_cast<uintptr_t>(writePipe));
            // Inherit exactly these two handles.
            SIZE_T attrSize = 0;
            InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
            std::vector<uint8_t> attrBuf(attrSize);
            auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
            HANDLE inherit[2] = { map, writePipe };
            STARTUPINFOEXW si{};
            si.StartupInfo.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) {
                if (UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr)) {
                    si.lpAttributeList = attrs;
                    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                                       nullptr, nullptr, &si.StartupInfo, &pi)) {
                        CloseHandle(writePipe);  // so ReadFile sees EOF when the child exits
                        writePipe = nullptr;
                        std::vector<uint8_t> out;
                        uint8_t chunk[16384];
                        DWORD got = 0;
                        while (ReadFile(readPipe, chunk, sizeof(chunk), &got, nullptr) && got > 0) out.insert(out.end(), chunk, chunk + got);
                        if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
                        CloseHandle(pi.hThread);
                        CloseHandle(pi.hProcess);
                        if (out.size() >= 4) {
                            uint32_t ok = 0;
                            std::memcpy(&ok, out.data(), 4);
                            result->engineOk = ok != 0;
                            const size_t chars = (out.size() - 4) / sizeof(wchar_t);
                            result->text.assign(reinterpret_cast<const wchar_t*>(out.data() + 4), chars);
                        }
                    }
                }
                DeleteProcThreadAttributeList(attrs);
            }
        }
    }
    if (writePipe) CloseHandle(writePipe);
    if (readPipe) CloseHandle(readPipe);
    if (map) CloseHandle(map);
    if (!PostMessageW(App_Host(), WM_APP_OCR, 0, reinterpret_cast<LPARAM>(result))) delete result;
}

} // namespace

bool Ocr_Start(Image src, OcrTarget target) {
    if (src.Empty() || g_busy.exchange(true)) return false;
    if (g_worker.joinable()) g_worker.join();
    try {
        g_worker = std::thread(Run, std::move(src), target);
    } catch (...) {
        g_busy = false;
        return false;
    }
    return true;
}

std::unique_ptr<OcrResult> Ocr_Take(LPARAM lParam) {
    std::unique_ptr<OcrResult> r(reinterpret_cast<OcrResult*>(lParam));
    if (g_worker.joinable()) g_worker.join();
    g_busy = false;
    return r;
}

bool Ocr_IsBusy() { return g_busy.load(); }

int Ocr_CountChars(const std::wstring& text) {
    int n = 0;
    for (wchar_t c : text)
        if (c != L'\r' && !IS_LOW_SURROGATE(c)) ++n;
    return n;
}

void Ocr_Join() {
    if (g_worker.joinable()) g_worker.join();
    g_busy = false;
}

int Ocr_WorkerMain(const wchar_t* mapArg, const wchar_t* pipeArg) {
    HANDLE map = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(mapArg, nullptr, 10)));
    HANDLE pipe = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(pipeArg, nullptr, 10)));
    Image src;
    if (const auto* view = static_cast<const uint8_t*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0))) {
        int32_t dims[2] = {};
        std::memcpy(dims, view, 8);
        MEMORY_BASIC_INFORMATION mbi{};
        VirtualQuery(view, &mbi, sizeof(mbi));
        const size_t need = 8 + static_cast<size_t>(std::max(0, dims[0])) * static_cast<size_t>(std::max(0, dims[1])) * 4;
        if (dims[0] > 0 && dims[1] > 0 && need <= mbi.RegionSize) {
            src.w = dims[0];
            src.h = dims[1];
            src.px.resize(static_cast<size_t>(src.w) * src.h);
            std::memcpy(src.px.data(), view + 8, src.px.size() * 4);
        }
        UnmapViewOfFile(view);
    }
    CloseHandle(map);
    bool engineOk = false;
    const std::wstring text = src.Empty() ? std::wstring{} : Recognize(std::move(src), engineOk);
    const uint32_t ok = engineOk ? 1u : 0u;
    DWORD w = 0;
    WriteFile(pipe, &ok, 4, &w, nullptr);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(text.data());
    size_t left = text.size() * sizeof(wchar_t);
    while (left > 0) {
        const DWORD n = static_cast<DWORD>(std::min<size_t>(left, 1u << 20));
        if (!WriteFile(pipe, p, n, &w, nullptr) || w == 0) break;
        p += w;
        left -= w;
    }
    CloseHandle(pipe);
    return 0;
}
