#include <unknwn.h>  // must precede winrt/base.h so winrt::guid converts to GUID and classic COM interop works
#include "recorder.h"
#include "app.h"
#include "config.h"
#include "image_utils.h"

#include <d3d11_4.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl/client.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wdx = winrt::Windows::Graphics::DirectX;

namespace {

constexpr int64_t kHns = 10'000'000;          // 100 ns ticks per second
constexpr int kFps = 60;
constexpr int kRingTextures = 3;
constexpr UINT32 kRate = 48000;
constexpr UINT32 kChannels = 2;
constexpr int64_t kAudioLag = kHns * 120 / 1000;  // mix window: packets may arrive this late
constexpr int64_t kAudioRing = kRate * 2;         // 2 s of frames
constexpr int64_t kMaxChunk = kRate / 10;         // 100 ms per AAC input sample

int64_t Now100ns() {
    LARGE_INTEGER q, f;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    return (q.QuadPart / f.QuadPart) * kHns + (q.QuadPart % f.QuadPart) * kHns / f.QuadPart;
}

struct Shared {
    std::thread worker;
    std::atomic<bool> active{ false };
    std::atomic<bool> stop{ false };
    std::atomic<bool> micMuted{ false };
    std::atomic<bool> micAvailable{ false };
    std::atomic<int64_t> start{ 0 };  // 100 ns QPC time of video frame 0; 0 until recording really begins
    std::atomic<int64_t> pauseAccum{ 0 };  // total paused time so far (100 ns)
    std::atomic<int64_t> pauseBegin{ 0 };  // QPC time the current pause began, 0 while running
    std::atomic<int> resumeGen{ 0 };       // bumped on every resume so audio sources re-anchor
    bool ok = false;
    std::wstring path;
    RECT region{};     // recorded area, screen pixels
    HMONITOR monitor = nullptr;
    RECT crop{};       // recorded area relative to the monitor
    bool wantSystem = true;
    bool wantMic = true;
};
Shared g_rec;

// Media timeline (100 ns since frame 0) with paused spans cut out; frozen while paused.
int64_t MediaTime(int64_t qpc100ns) {
    const int64_t pb = g_rec.pauseBegin.load();
    if (pb && qpc100ns > pb) qpc100ns = pb;
    return qpc100ns - g_rec.start.load() - g_rec.pauseAccum.load();
}

// ---------------------------------------------------------------- audio sources

struct AudioSrc {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> cap;
    bool isMic = false;
    bool isFloat = true;
    UINT32 channels = kChannels;
    int64_t nextPos = -1;
    int gen = 0;
    bool ok() const { return cap != nullptr; }
};

bool IsFloatFormat(const WAVEFORMATEX* wf) {
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        return reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return false;
}

bool IsPcm16(const WAVEFORMATEX* wf) {
    if (wf->wBitsPerSample != 16) return false;
    if (wf->wFormatTag == WAVE_FORMAT_PCM) return true;
    return wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
           reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf)->SubFormat == KSDATAFORMAT_SUBTYPE_PCM;
}

bool OpenSource(IMMDeviceEnumerator* en, AudioSrc& s, bool loopback) {
    ComPtr<IMMDevice> dev;
    if (FAILED(en->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &dev))) return false;
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(s.client.GetAddressOf()))))
        return false;
    const DWORD base = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
    constexpr REFERENCE_TIME kBuffer = kHns / 5;  // 200 ms

    // Preferred: let the audio engine resample to 48 kHz stereo float for us.
    WAVEFORMATEX want{};
    want.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    want.nChannels = kChannels;
    want.nSamplesPerSec = kRate;
    want.wBitsPerSample = 32;
    want.nBlockAlign = static_cast<WORD>(want.nChannels * 4);
    want.nAvgBytesPerSec = want.nSamplesPerSec * want.nBlockAlign;
    HRESULT hr = s.client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                      base | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                      kBuffer, 0, &want, nullptr);
    if (SUCCEEDED(hr)) {
        s.isFloat = true;
        s.channels = kChannels;
    } else {
        // Fallback: the device mix format, as long as it already runs at 48 kHz.
        s.client.Reset();
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(s.client.GetAddressOf()))))
            return false;
        WAVEFORMATEX* mix = nullptr;
        if (FAILED(s.client->GetMixFormat(&mix)) || !mix) return false;
        const bool usable = mix->nSamplesPerSec == kRate && mix->nChannels >= 1 && (IsFloatFormat(mix) || IsPcm16(mix));
        if (usable) {
            s.isFloat = IsFloatFormat(mix);
            s.channels = mix->nChannels;
            hr = s.client->Initialize(AUDCLNT_SHAREMODE_SHARED, base, kBuffer, 0, mix, nullptr);
        }
        CoTaskMemFree(mix);
        if (!usable || FAILED(hr)) return false;
    }
    if (FAILED(s.client->GetService(IID_PPV_ARGS(&s.cap)))) {
        s.cap.Reset();
        return false;
    }
    s.isMic = !loopback;
    return true;
}

// ---------------------------------------------------------------- session

struct Session {
    // Direct3D
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> latest;
    ComPtr<ID3D11Texture2D> ring[kRingTextures];
    ComPtr<ID3D11Texture2D> staging;
    int ringIdx = 0;
    wdx::Direct3D11::IDirect3DDevice winrtDevice{ nullptr };

    // Capture
    wgc::GraphicsCaptureItem item{ nullptr };
    wgc::Direct3D11CaptureFramePool pool{ nullptr };
    wgc::GraphicsCaptureSession session{ nullptr };
    winrt::Windows::Graphics::SizeInt32 poolSize{};

    // Encoder
    ComPtr<IMFDXGIDeviceManager> mgr;
    UINT mgrToken = 0;
    ComPtr<IMFSinkWriter> writer;
    std::mutex writerMx;
    DWORD vStream = 0, aStream = 0;
    bool gpu = true;
    bool wrote = false;
    int w = 0, h = 0;

    // Audio
    ComPtr<IMMDeviceEnumerator> enumerator;
    AudioSrc loop, mic;
    bool hasAudio = false;
    std::thread audioThread;
    std::atomic<bool> audioRun{ false };
    std::atomic<int64_t> videoEnd{ 0 };  // 100 ns, end of the last written video frame
    std::vector<float> mixRing;
    int64_t emitted = 0;
    std::atomic<bool> failed{ false };

    bool Setup() {
        if (!wgc::GraphicsCaptureSession::IsSupported()) return false;
        w = g_rec.crop.right - g_rec.crop.left;
        h = g_rec.crop.bottom - g_rec.crop.top;

        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
        const UINT flags[] = { D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, D3D11_CREATE_DEVICE_BGRA_SUPPORT };
        HRESULT hr = E_FAIL;
        for (UINT f : flags) {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, f, levels, static_cast<UINT>(std::size(levels)),
                                   D3D11_SDK_VERSION, &dev, nullptr, &ctx);
            if (SUCCEEDED(hr)) break;
        }
        if (FAILED(hr))
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr)) return false;
        ComPtr<ID3D11Multithread> mt;
        if (SUCCEEDED(ctx.As(&mt))) mt->SetMultithreadProtected(TRUE);  // Media Foundation shares the device

        ComPtr<IDXGIDevice> dxgi;
        if (FAILED(dev.As(&dxgi))) return false;
        winrt::com_ptr<::IInspectable> insp;
        if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), insp.put()))) return false;
        winrtDevice = insp.as<wdx::Direct3D11::IDirect3DDevice>();

        auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        if (FAILED(interop->CreateForMonitor(g_rec.monitor, winrt::guid_of<wgc::GraphicsCaptureItem>(), winrt::put_abi(item))) || !item)
            return false;
        poolSize = item.Size();
        pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(winrtDevice, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, poolSize);
        session = pool.CreateCaptureSession(item);
        try { session.IsCursorCaptureEnabled(true); } catch (...) {}
        try { session.IsBorderRequired(false); } catch (...) {}  // Windows 11: no yellow capture border

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &latest))) return false;
        for (auto& t : ring)
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &t))) return false;
        ComPtr<ID3D11RenderTargetView> rtv;
        if (SUCCEEDED(dev->CreateRenderTargetView(latest.Get(), nullptr, &rtv))) {
            const float black[4] = { 0, 0, 0, 1 };
            ctx->ClearRenderTargetView(rtv.Get(), black);
        }

        if (g_rec.wantSystem || g_rec.wantMic) {
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
                if (g_rec.wantSystem && !OpenSource(enumerator.Get(), loop, true)) loop = AudioSrc{};
                if (g_rec.wantMic && !OpenSource(enumerator.Get(), mic, false)) mic = AudioSrc{};
            }
        }
        hasAudio = loop.ok() || mic.ok();
        g_rec.micAvailable = mic.ok();

        if (CreateWriter(true)) return true;
        gpu = false;
        return CreateWriter(false);
    }

    bool CreateWriter(bool useGpu) {
        writer.Reset();
        mgr.Reset();
        DeleteFileW(g_rec.path.c_str());
        gpu = useGpu;

        ComPtr<IMFAttributes> attrs;
        if (FAILED(MFCreateAttributes(&attrs, 4))) return false;
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
        if (useGpu) {
            if (FAILED(MFCreateDXGIDeviceManager(&mgrToken, &mgr)) || FAILED(mgr->ResetDevice(dev.Get(), mgrToken))) return false;
            attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, mgr.Get());
        } else if (!staging) {
            D3D11_TEXTURE2D_DESC td{};
            latest->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return false;
        }
        if (FAILED(MFCreateSinkWriterFromURL(g_rec.path.c_str(), nullptr, attrs.Get(), &writer))) return false;

        // Video: RGB32 frames in, H.264 out (the sink writer inserts the GPU colour converter + hardware encoder).
        const UINT32 bitrate = static_cast<UINT32>(std::clamp<int64_t>(static_cast<int64_t>(w) * h * kFps / 10, 2'000'000, 60'000'000));
        ComPtr<IMFMediaType> vout, vin;
        if (FAILED(MFCreateMediaType(&vout)) || FAILED(MFCreateMediaType(&vin))) return false;
        vout->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        vout->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        vout->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        vout->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        vout->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        MFSetAttributeSize(vout.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(w), static_cast<UINT32>(h));
        MFSetAttributeRatio(vout.Get(), MF_MT_FRAME_RATE, kFps, 1);
        MFSetAttributeRatio(vout.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(writer->AddStream(vout.Get(), &vStream))) return false;

        vin->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        vin->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        vin->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        vin->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(w * 4));  // positive stride = top-down rows
        MFSetAttributeSize(vin.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(w), static_cast<UINT32>(h));
        MFSetAttributeRatio(vin.Get(), MF_MT_FRAME_RATE, kFps, 1);
        MFSetAttributeRatio(vin.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(writer->SetInputMediaType(vStream, vin.Get(), nullptr))) return false;

        if (hasAudio) {
            ComPtr<IMFMediaType> aout, ain;
            if (FAILED(MFCreateMediaType(&aout)) || FAILED(MFCreateMediaType(&ain))) return false;
            aout->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            aout->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            aout->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            aout->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
            aout->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
            aout->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);  // 192 kbps
            if (FAILED(writer->AddStream(aout.Get(), &aStream))) return false;

            ain->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            ain->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            ain->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            ain->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
            ain->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
            ain->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kChannels * 2);
            ain->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kRate * kChannels * 2);
            if (FAILED(writer->SetInputMediaType(aStream, ain.Get(), nullptr))) return false;
        }
        return SUCCEEDED(writer->BeginWriting());
    }

    // Copies the newest captured frame (cropped) into `latest`. Returns true if a frame arrived.
    bool Pump() {
        bool got = false;
        for (;;) {
            wgc::Direct3D11CaptureFrame frame{ nullptr };
            try { frame = pool.TryGetNextFrame(); } catch (...) { break; }
            if (!frame) break;
            const auto size = frame.ContentSize();
            auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            ComPtr<ID3D11Texture2D> src;
            if (access && SUCCEEDED(access->GetInterface(IID_PPV_ARGS(&src)))) {
                D3D11_BOX box{};
                box.left = static_cast<UINT>(g_rec.crop.left);
                box.top = static_cast<UINT>(g_rec.crop.top);
                box.right = static_cast<UINT>(std::min<LONG>(g_rec.crop.right, size.Width));
                box.bottom = static_cast<UINT>(std::min<LONG>(g_rec.crop.bottom, size.Height));
                box.front = 0;
                box.back = 1;
                if (box.right > box.left && box.bottom > box.top)
                    ctx->CopySubresourceRegion(latest.Get(), 0, 0, 0, 0, src.Get(), 0, &box);
            }
            frame.Close();
            if (size.Width != poolSize.Width || size.Height != poolSize.Height) {  // monitor resolution changed
                poolSize = size;
                pool.Recreate(winrtDevice, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, poolSize);
            }
            got = true;
        }
        return got;
    }

    HRESULT WriteVideo(int64_t ts, int64_t dur) {
        ComPtr<IMFMediaBuffer> buf;
        HRESULT hr;
        if (gpu) {
            ID3D11Texture2D* tex = ring[ringIdx].Get();
            ringIdx = (ringIdx + 1) % kRingTextures;
            ctx->CopyResource(tex, latest.Get());
            hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), tex, 0, FALSE, &buf);
            if (FAILED(hr)) return hr;
            ComPtr<IMF2DBuffer> b2;
            DWORD len = 0;
            if (SUCCEEDED(buf.As(&b2)) && SUCCEEDED(b2->GetContiguousLength(&len))) buf->SetCurrentLength(len);
        } else {
            ctx->CopyResource(staging.Get(), latest.Get());
            D3D11_MAPPED_SUBRESOURCE map{};
            hr = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map);
            if (FAILED(hr)) return hr;
            const DWORD rowBytes = static_cast<DWORD>(w) * 4;
            hr = MFCreateMemoryBuffer(rowBytes * static_cast<DWORD>(h), &buf);
            BYTE* dst = nullptr;
            if (SUCCEEDED(hr) && SUCCEEDED(hr = buf->Lock(&dst, nullptr, nullptr))) {
                for (int y = 0; y < h; ++y)
                    std::memcpy(dst + static_cast<size_t>(y) * rowBytes, static_cast<const BYTE*>(map.pData) + static_cast<size_t>(y) * map.RowPitch, rowBytes);
                buf->Unlock();
                buf->SetCurrentLength(rowBytes * static_cast<DWORD>(h));
            }
            ctx->Unmap(staging.Get(), 0);
            if (FAILED(hr)) return hr;
        }
        ComPtr<IMFSample> sample;
        if (FAILED(hr = MFCreateSample(&sample)) || FAILED(hr = sample->AddBuffer(buf.Get()))) return hr;
        sample->SetSampleTime(ts);
        sample->SetSampleDuration(dur);
        std::lock_guard lock(writerMx);
        return writer->WriteSample(vStream, sample.Get());
    }

    // ---- audio

    void Mix(int64_t pos, const BYTE* data, UINT32 frames, const AudioSrc& s) {
        for (UINT32 i = 0; i < frames; ++i) {
            const int64_t p = pos + i;
            if (p < emitted) continue;
            if (p >= emitted + kAudioRing) break;
            float lr[2];
            for (UINT32 c = 0; c < 2; ++c) {
                const UINT32 ch = std::min(c, s.channels - 1);  // mono sources feed both channels
                const size_t idx = static_cast<size_t>(i) * s.channels + ch;
                lr[c] = s.isFloat ? reinterpret_cast<const float*>(data)[idx]
                                  : static_cast<float>(reinterpret_cast<const int16_t*>(data)[idx]) / 32768.0f;
            }
            float* d = &mixRing[static_cast<size_t>(p % kAudioRing) * 2];
            d[0] += lr[0];
            d[1] += lr[1];
        }
    }

    void Drain(AudioSrc& s) {
        if (!s.ok()) return;
        UINT32 packet = 0;
        while (SUCCEEDED(s.cap->GetNextPacketSize(&packet)) && packet > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            UINT64 devPos = 0, qpc = 0;
            if (FAILED(s.cap->GetBuffer(&data, &frames, &flags, &devPos, &qpc))) break;
            // Place every packet on the shared timeline by its capture timestamp; small jitter is snapped
            // to the previous packet's end so consecutive packets stay sample-contiguous (no clicks).
            const int64_t t = qpc ? static_cast<int64_t>(qpc) : Now100ns();
            const int64_t pb = g_rec.pauseBegin.load();
            if (pb && t >= pb) {  // captured while paused: discard
                s.cap->ReleaseBuffer(frames);
                continue;
            }
            if (const int gen = g_rec.resumeGen.load(); gen != s.gen) {
                s.gen = gen;
                s.nextPos = -1;
            }
            int64_t pos = MediaTime(t) * kRate / kHns;
            if (s.nextPos >= 0 && std::llabs(pos - s.nextPos) < static_cast<int64_t>(kRate) / 50) pos = s.nextPos;
            s.nextPos = pos + frames;
            const bool muted = s.isMic && g_rec.micMuted.load();
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && !muted && frames) Mix(pos, data, frames, s);
            s.cap->ReleaseBuffer(frames);
        }
    }

    HRESULT Emit(int64_t upTo) {
        while (emitted < upTo) {
            const int64_t n = std::min(upTo - emitted, kMaxChunk);
            const DWORD bytes = static_cast<DWORD>(n * kChannels * 2);
            ComPtr<IMFMediaBuffer> buf;
            HRESULT hr = MFCreateMemoryBuffer(bytes, &buf);
            BYTE* dst = nullptr;
            if (FAILED(hr) || FAILED(hr = buf->Lock(&dst, nullptr, nullptr))) return hr;
            auto* out = reinterpret_cast<int16_t*>(dst);
            for (int64_t i = 0; i < n; ++i) {
                float* m = &mixRing[static_cast<size_t>((emitted + i) % kAudioRing) * 2];
                for (int c = 0; c < 2; ++c) {
                    const float v = std::clamp(m[c], -1.0f, 1.0f);
                    out[i * 2 + c] = static_cast<int16_t>(std::lround(v * 32767.0f));
                    m[c] = 0.0f;
                }
            }
            buf->Unlock();
            buf->SetCurrentLength(bytes);
            ComPtr<IMFSample> sample;
            if (FAILED(hr = MFCreateSample(&sample)) || FAILED(hr = sample->AddBuffer(buf.Get()))) return hr;
            const int64_t ts = emitted * kHns / kRate;
            sample->SetSampleTime(ts);
            sample->SetSampleDuration((emitted + n) * kHns / kRate - ts);
            {
                std::lock_guard lock(writerMx);
                if (FAILED(hr = writer->WriteSample(aStream, sample.Get()))) return hr;
            }
            emitted += n;
        }
        return S_OK;
    }

    void AudioLoop() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        mixRing.assign(static_cast<size_t>(kAudioRing) * 2, 0.0f);
        emitted = 0;
        if (loop.ok()) loop.client->Start();
        if (mic.ok()) mic.client->Start();
        while (audioRun.load()) {
            Sleep(5);
            Drain(loop);
            Drain(mic);
            const int64_t upTo = (MediaTime(Now100ns()) - kAudioLag) * kRate / kHns;
            if (FAILED(Emit(upTo))) {
                failed = true;
                break;
            }
        }
        Drain(loop);
        Drain(mic);
        if (!failed) Emit(videoEnd.load() * kRate / kHns);  // audio ends exactly with the video
        if (loop.ok()) loop.client->Stop();
        if (mic.ok()) mic.client->Stop();
        mixRing.clear();
        mixRing.shrink_to_fit();
        if (SUCCEEDED(co)) CoUninitialize();
    }

    // ---- main loop

    void Run() {
        session.StartCapture();
        const ULONGLONG t0 = GetTickCount64();
        while (!g_rec.stop && !Pump() && GetTickCount64() - t0 < 1500) Sleep(4);  // let the first real frame land

        g_rec.start = Now100ns();
        const int64_t period = kHns / kFps;
        HRESULT hr = WriteVideo(0, period);
        if (FAILED(hr) && gpu) {  // some drivers accept the GPU path but reject surfaces; fall back to system memory
            if (CreateWriter(false)) hr = WriteVideo(0, period);
        }
        if (FAILED(hr)) {
            failed = true;
            return;
        }
        wrote = true;
        videoEnd = period;

        if (hasAudio) {
            audioRun = true;
            audioThread = std::thread([this] { AudioLoop(); });
        }

        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer) timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
        int64_t n = 1;
        while (!g_rec.stop && !failed) {
            const int64_t target = n * kHns / kFps;
            if (g_rec.pauseBegin.load()) {  // paused: keep the frame pool drained, write nothing
                Pump();
                Sleep(10);
                continue;
            }
            const int64_t now = MediaTime(Now100ns());
            if (now < target) {
                LARGE_INTEGER due;
                due.QuadPart = -(target - now);
                if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
                else Sleep(1);
                continue;
            }
            if (now - target > 3 * period) {  // fell behind (system stall): skip ahead, keep real-time timestamps
                n = now * kFps / kHns;
                continue;
            }
            Pump();
            const int64_t ts = n * kHns / kFps, next = (n + 1) * kHns / kFps;
            if (FAILED(WriteVideo(ts, next - ts))) {
                failed = true;
                break;
            }
            videoEnd = next;
            ++n;
        }
        if (timer) CloseHandle(timer);
        audioRun = false;
        if (audioThread.joinable()) audioThread.join();
    }

    bool Teardown() {
        audioRun = false;
        if (audioThread.joinable()) audioThread.join();
        try { if (session) session.Close(); } catch (...) {}
        try { if (pool) pool.Close(); } catch (...) {}
        session = nullptr;
        pool = nullptr;
        item = nullptr;
        bool ok = false;
        if (writer) {
            ok = wrote && SUCCEEDED(writer->Finalize());
            writer.Reset();
        }
        if (!ok) DeleteFileW(g_rec.path.c_str());
        mgr.Reset();
        loop = AudioSrc{};
        mic = AudioSrc{};
        enumerator.Reset();
        for (auto& t : ring) t.Reset();
        latest.Reset();
        staging.Reset();
        winrtDevice = nullptr;
        if (ctx) ctx->ClearState();
        ctx.Reset();
        dev.Reset();
        return ok;
    }
};

void Worker() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    const bool mf = SUCCEEDED(MFStartup(MF_VERSION));
    bool ok = false, started = false;
    if (mf) {
        auto s = std::make_unique<Session>();
        try {
            if (s->Setup()) {
                started = true;
                PostMessageW(App_Host(), WM_APP_RECORDER, static_cast<WPARAM>(RecEvent::Started), 0);
                s->Run();
            }
        } catch (...) {
            s->failed = true;
        }
        try { ok = s->Teardown(); } catch (...) { ok = false; }
        s.reset();
        MFShutdown();
    }
    CoFreeUnusedLibrariesEx(0, 0);  // unload the encoder / capture COM DLLs this MTA thread pulled in
    g_rec.ok = ok;
    winrt::uninit_apartment();
    PostMessageW(App_Host(), WM_APP_RECORDER, static_cast<WPARAM>(started ? RecEvent::Finished : RecEvent::Failed), 0);
}

} // namespace

bool Recorder_Start(RECT region) {
    if (g_rec.active) return false;

    POINT c{ (region.left + region.right) / 2, (region.top + region.bottom) / 2 };
    HMONITOR mon = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return false;
    const RECT m = mi.rcMonitor;
    const LONG mw = m.right - m.left, mh = m.bottom - m.top;
    RECT sel{};
    if (!IntersectRect(&sel, &region, &m)) sel = m;

    // H.264 needs even dimensions; keep a sane minimum and stay inside the monitor.
    LONG w = std::min(mw, std::max<LONG>(sel.right - sel.left, 32)) & ~1L;
    LONG h = std::min(mh, std::max<LONG>(sel.bottom - sel.top, 32)) & ~1L;
    const LONG x = std::clamp<LONG>(sel.left - m.left, 0, mw - w);
    const LONG y = std::clamp<LONG>(sel.top - m.top, 0, mh - h);
    if (w < 2 || h < 2) return false;

    g_rec.monitor = mon;
    g_rec.crop = RECT{ x, y, x + w, y + h };
    g_rec.region = RECT{ m.left + x, m.top + y, m.left + x + w, m.top + y + h };
    g_rec.path = Image_NewCapturePath(Cfg().savePath, L".mp4");
    g_rec.wantSystem = Cfg().systemAudio;
    g_rec.wantMic = Cfg().includeMic;
    g_rec.stop = false;
    g_rec.micMuted = false;
    g_rec.micAvailable = false;
    g_rec.start = 0;
    g_rec.pauseAccum = 0;
    g_rec.pauseBegin = 0;
    g_rec.ok = false;
    g_rec.active = true;
    try {
        g_rec.worker = std::thread(Worker);
    } catch (...) {
        g_rec.active = false;
        return false;
    }
    return true;
}

void Recorder_Stop() { g_rec.stop = true; }

void Recorder_Join() {
    g_rec.stop = true;
    if (g_rec.worker.joinable()) g_rec.worker.join();
    g_rec.active = false;
    g_rec.start = 0;
}

bool Recorder_IsActive() { return g_rec.active; }
bool Recorder_Succeeded() { return g_rec.ok; }
const std::wstring& Recorder_Path() { return g_rec.path; }
RECT Recorder_Region() { return g_rec.region; }

int64_t Recorder_ElapsedMs() {
    return g_rec.start.load() ? MediaTime(Now100ns()) / 10'000 : 0;
}

bool Recorder_IsPaused() { return g_rec.pauseBegin.load() != 0; }

void Recorder_SetPaused(bool paused) {
    if (!g_rec.active || !g_rec.start.load()) return;
    const int64_t pb = g_rec.pauseBegin.load();
    if (paused && !pb) {
        g_rec.pauseBegin = Now100ns();
    } else if (!paused && pb) {
        g_rec.pauseAccum += Now100ns() - pb;  // accumulate first so readers never see time jump forward
        g_rec.resumeGen++;
        g_rec.pauseBegin = 0;
    }
}

bool Recorder_SelfTest(std::wstring& log) {
    bool ok = true;
    auto line = [&](bool pass, const wchar_t* text, bool required = true) {
        log += pass ? L"  ok   " : (required ? L"  FAIL " : L"  warn ");
        log += text;
        log += L"\n";
        if (!pass && required) ok = false;
    };
    // Same MTA worker thread the recorder uses, so apartment rules match production.
    std::thread t([&] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            line(wgc::GraphicsCaptureSession::IsSupported(), L"Windows.Graphics.Capture supported");

            const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
            ComPtr<ID3D11Device> dev;
            ComPtr<ID3D11DeviceContext> ctx;
            bool hw = SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                                  D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                                                  static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &dev, nullptr, &ctx));
            if (!hw)
                D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                  static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &dev, nullptr, &ctx);
            line(dev != nullptr, hw ? L"Direct3D 11 hardware device (BGRA + video)" : L"Direct3D 11 device (WARP fallback)");

            bool wgcOk = false;
            ComPtr<IDXGIDevice> dxgi;
            winrt::com_ptr<::IInspectable> insp;
            if (dev && SUCCEEDED(dev.As(&dxgi)) && SUCCEEDED(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), insp.put()))) {
                auto winrtDev = insp.as<wdx::Direct3D11::IDirect3DDevice>();
                wgc::GraphicsCaptureItem item{ nullptr };
                auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
                const HMONITOR mon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
                if (SUCCEEDED(interop->CreateForMonitor(mon, winrt::guid_of<wgc::GraphicsCaptureItem>(), winrt::put_abi(item))) && item) {
                    auto pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
                        winrtDev, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, item.Size());
                    auto session = pool.CreateCaptureSession(item);  // created, never started: no capture border
                    wgcOk = item.Size().Width > 0 && item.Size().Height > 0;
                    session.Close();
                    pool.Close();
                }
                winrtDev.Close();
            }
            line(wgcOk, L"capture item + frame pool + session for the primary monitor");
            dxgi.Reset();
            if (ctx) ctx->ClearState();
            ctx.Reset();
            dev.Reset();

            if (SUCCEEDED(MFStartup(MF_VERSION))) {
                auto count = [](const GUID& category, const GUID& major, const GUID& sub) {
                    MFT_REGISTER_TYPE_INFO out{ major, sub };
                    IMFActivate** acts = nullptr;
                    UINT32 n = 0;
                    MFTEnumEx(category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                              nullptr, &out, &acts, &n);
                    for (UINT32 i = 0; i < n; ++i) acts[i]->Release();
                    CoTaskMemFree(acts);
                    return n;
                };
                line(count(MFT_CATEGORY_VIDEO_ENCODER, MFMediaType_Video, MFVideoFormat_H264) > 0, L"Media Foundation H.264 encoder");
                line(count(MFT_CATEGORY_AUDIO_ENCODER, MFMediaType_Audio, MFAudioFormat_AAC) > 0, L"Media Foundation AAC encoder");
                MFShutdown();
            } else {
                line(false, L"Media Foundation startup");
            }

            ComPtr<IMMDeviceEnumerator> en;
            bool loop = false, mic = false;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) {
                for (int k = 0; k < 2; ++k) {
                    ComPtr<IMMDevice> d;
                    ComPtr<IAudioClient> client;
                    WAVEFORMATEX* mix = nullptr;
                    const bool good = SUCCEEDED(en->GetDefaultAudioEndpoint(k == 0 ? eRender : eCapture, eConsole, &d)) &&
                                      SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                                            reinterpret_cast<void**>(client.GetAddressOf()))) &&
                                      SUCCEEDED(client->GetMixFormat(&mix)) && mix;
                    CoTaskMemFree(mix);
                    (k == 0 ? loop : mic) = good;
                }
            }
            line(en != nullptr, L"WASAPI device enumerator");
            line(loop, L"WASAPI default output (system audio loopback)", false);
            line(mic, L"WASAPI default microphone", false);
        } catch (const winrt::hresult_error& e) {
            line(false, (L"WinRT error: " + std::wstring(e.message())).c_str());
        } catch (...) {
            line(false, L"unexpected exception");
        }
        CoFreeUnusedLibrariesEx(0, 0);
        winrt::uninit_apartment();
    });
    t.join();
    return ok;
}

bool Recorder_MicAvailable() { return g_rec.micAvailable; }
bool Recorder_MicMuted() { return g_rec.micMuted; }
void Recorder_SetMicMuted(bool muted) { g_rec.micMuted = muted; }
