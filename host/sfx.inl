/* Overlapping effects, and the music, read from its file while it plays. A one-shot can sit at a
   point, or an entity can carry a sound that follows it: quieter with
   distance, and shifted left or right. Wav and mp3 are decoded to PCM.
   Windows plays through XAudio2, Linux through the small mixer below. */

#include <atomic>
#include <memory>

static void sfx_log_once(const std::string& msg) {
    static std::unordered_set<std::string> logged;
    if (!logged.insert(msg).second) return;
    log_push(msg);
}

#ifdef _WIN32
#include <xaudio2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <thread>
#include "sound_win.h"
/* In mfplat but missing from mingw's mfidl.h. */
extern "C" HRESULT WINAPI MFCreateMFByteStreamOnStream(IStream* stream, IMFByteStream** out);

struct SfxCallback : IXAudio2VoiceCallback {
    std::atomic<int>* done = nullptr;
    bool looping = false;
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void*) override {
        if (looping) return;
        if (done) done->store(1);
    }
    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {
        if (done) done->store(1);
    }
};

struct PcmClip {
    std::vector<BYTE> fmt;
    std::vector<BYTE> pcm;
    WAVEFORMATEX* wf() { return fmt.size() >= sizeof(WAVEFORMATEX) ? (WAVEFORMATEX*)fmt.data() : nullptr; }
};

struct SfxVoice {
    std::atomic<int> done{0};
    IXAudio2SourceVoice* x = nullptr;
    SfxCallback cb;
};

static IXAudio2* g_xa = nullptr;
static IXAudio2MasteringVoice* g_xaMaster = nullptr;
static int g_xaReady = 0;
static int g_xaFailed = 0;
static int g_mfReady = 0;
static std::unordered_map<std::string, std::unique_ptr<PcmClip>> g_pcmCache;

static std::wstring sfx_wide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), n);
    if (!w.empty() && w.back() == 0) w.pop_back();
    return w;
}

static HRESULT sfx_xaudio_create(IXAudio2** out) {
    static HMODULE dll = nullptr;
    if (!dll) dll = LoadLibraryExA("xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return E_FAIL;
    using Fn = HRESULT (__stdcall *)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR, DWORD);
    auto fn = (Fn)GetProcAddress(dll, "XAudio2CreateWithVersionInfo");
    if (!fn) return E_FAIL;
    return fn(out, 0, XAUDIO2_DEFAULT_PROCESSOR, 0x0A000006);
}

static int sfx_engine_ok() {
    if (g_xaReady) return 1;
    if (g_xaFailed) return 0;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        g_xaFailed = 1;
        sfx_log_once("[sfx] audio device failed to start");
        return 0;
    }
    hr = sfx_xaudio_create(&g_xa);
    if (FAILED(hr) || !g_xa) {
        g_xaFailed = 1;
        sfx_log_once("[sfx] audio device failed to start");
        return 0;
    }
    hr = g_xa->CreateMasteringVoice(&g_xaMaster);
    if (FAILED(hr) || !g_xaMaster) {
        g_xa->Release();
        g_xa = nullptr;
        g_xaFailed = 1;
        sfx_log_once("[sfx] audio device failed to start");
        return 0;
    }
    g_xaReady = 1;
    return 1;
}

static PcmClip* sfx_decode(const std::string& path) {
    auto found = g_pcmCache.find(path);
    if (found != g_pcmCache.end()) return found->second.get();
    if (!g_mfReady) {
        if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
            sfx_log_once("[sfx] could not open sound files");
            return nullptr;
        }
        g_mfReady = 1;
    }
    std::wstring w = sfx_wide(path);
    IMFSourceReader* reader = nullptr;
    HRESULT hr = E_FAIL;
    if (engine_content_key_loaded()) {
        /* Protected game: decrypt in memory and decode from there. */
        auto bytes = content_read_bytes(path);
        if (bytes.empty()) return nullptr;
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
        if (!mem) return nullptr;
        if (void* p = GlobalLock(mem)) {
            std::memcpy(p, bytes.data(), bytes.size());
            GlobalUnlock(mem);
        }
        IStream* stream = nullptr;
        if (CreateStreamOnHGlobal(mem, TRUE, &stream) != S_OK) { GlobalFree(mem); return nullptr; }
        IMFByteStream* bs = nullptr;
        hr = MFCreateMFByteStreamOnStream(stream, &bs);
        stream->Release();
        if (FAILED(hr) || !bs) return nullptr;
        /* The file name lets Media Foundation pick the decoder by extension. */
        IMFAttributes* attrs = nullptr;
        if (SUCCEEDED(bs->QueryInterface(IID_PPV_ARGS(&attrs))) && attrs) {
            attrs->SetString(MF_BYTESTREAM_ORIGIN_NAME, w.c_str());
            attrs->Release();
        }
        hr = MFCreateSourceReaderFromByteStream(bs, nullptr, &reader);
        bs->Release();
    } else {
        hr = MFCreateSourceReaderFromURL(w.c_str(), nullptr, &reader);
    }
    if (FAILED(hr) || !reader) return nullptr;

    IMFMediaType* outType = nullptr;
    hr = MFCreateMediaType(&outType);
    if (FAILED(hr) || !outType) { reader->Release(); return nullptr; }
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    outType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
    outType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    outType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 44100 * 4);
    hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, outType);
    outType->Release();
    if (FAILED(hr)) { reader->Release(); return nullptr; }

    IMFMediaType* got = nullptr;
    reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got);
    WAVEFORMATEX* wf = nullptr;
    UINT32 wfSize = 0;
    if (!got || FAILED(MFCreateWaveFormatExFromMFMediaType(got, &wf, &wfSize)) || !wf) {
        if (got) got->Release();
        reader->Release();
        return nullptr;
    }
    got->Release();

    PcmClip clip;
    clip.fmt.assign((BYTE*)wf, (BYTE*)wf + wfSize);
    CoTaskMemFree(wf);

    for (;;) {
        DWORD flags = 0;
        IMFSample* sample = nullptr;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
            if (sample) sample->Release();
            break;
        }
        if (!sample) continue;
        IMFMediaBuffer* buffer = nullptr;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer) {
            BYTE* data = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(buffer->Lock(&data, nullptr, &len)) && data && len) {
                clip.pcm.insert(clip.pcm.end(), data, data + len);
                buffer->Unlock();
            }
            buffer->Release();
        }
        sample->Release();
    }
    reader->Release();
    if (clip.pcm.empty() || !clip.wf()) return nullptr;
    auto owned = std::make_unique<PcmClip>(std::move(clip));
    PcmClip* ptr = owned.get();
    g_pcmCache.emplace(path, std::move(owned));
    return ptr;
}

static void sfx_voice_free(SfxVoice& v) {
    if (!v.x) return;
    v.x->Stop(0);
    v.x->FlushSourceBuffers();
    v.x->DestroyVoice();
    v.x = nullptr;
}

/* Makes the voice for clip and hands it the samples. voice_go starts it. */
static bool sfx_voice_new(SfxVoice& v, PcmClip* clip, bool loop) {
    if (!clip->wf()) return false;
    v.cb.done = &v.done;
    v.cb.looping = loop;
    if (FAILED(g_xa->CreateSourceVoice(&v.x, clip->wf(), 0, 1.0f, &v.cb)) || !v.x) { v.x = nullptr; return false; }
    XAUDIO2_BUFFER buf{};
    buf.AudioBytes = (UINT32)clip->pcm.size();
    buf.pAudioData = clip->pcm.data();
    buf.Flags = XAUDIO2_END_OF_STREAM;
    if (loop) buf.LoopCount = XAUDIO2_LOOP_INFINITE;
    if (SUCCEEDED(v.x->SubmitSourceBuffer(&buf))) return true;
    sfx_voice_free(v);
    return false;
}

static void sfx_voice_go(SfxVoice& v) { v.x->Start(0); }

static void sfx_voice_volume(SfxVoice& v, PcmClip* clip, float gain, float left, float right) {
    if (!v.x) return;
    int nch = clip && clip->wf() && clip->wf()->nChannels > 0 ? std::min<int>(clip->wf()->nChannels, 8) : 2;
    float ch[8] = { left, right, gain, gain, gain, gain, gain, gain };
    if (nch == 1) ch[0] = gain;
    v.x->SetChannelVolumes((UINT32)nch, ch);
}

/* 16-bit stereo samples made by the engine, as a clip */
static std::unique_ptr<PcmClip> sfx_clip_of(const std::vector<int16_t>& stereo, int rate) {
    auto clip = std::make_unique<PcmClip>();
    clip->fmt.assign(sizeof(WAVEFORMATEX), 0);
    WAVEFORMATEX* wf = (WAVEFORMATEX*)clip->fmt.data();
    wf->wFormatTag = WAVE_FORMAT_PCM;
    wf->nChannels = 2;
    wf->nSamplesPerSec = (DWORD)rate;
    wf->wBitsPerSample = 16;
    wf->nBlockAlign = 4;
    wf->nAvgBytesPerSec = (DWORD)rate * 4;
    clip->pcm.resize(stereo.size() * 2);
    std::memcpy(clip->pcm.data(), stereo.data(), clip->pcm.size());
    return clip;
}

static void sfx_device_close() {
    if (g_xaMaster) { g_xaMaster->DestroyVoice(); g_xaMaster = nullptr; }
    if (g_xa) { g_xa->Release(); g_xa = nullptr; }
    if (g_mfReady) { MFShutdown(); g_mfReady = 0; }
    g_xaReady = 0;
}

/* ---- music: a thread reads the file a little ahead of what is heard */

static const int kMusicRate = 48000, kMusicPart = 12000, kMusicParts = 4;   /* four quarter seconds ahead */
struct MusicPlayer {
    IXAudio2SourceVoice* x = nullptr;
    ma_decoder dec;
    bool decOn = false, loop = false;
    std::vector<uint8_t> file;               /* the decoder reads from it */
    std::vector<float> part[kMusicParts];
    std::thread worker;
    HANDLE stop = nullptr;
    std::atomic<bool> ended{ false };
};
static MusicPlayer g_music;

static void music_work() {
    int next = 0;
    bool last = false;
    do {
        XAUDIO2_VOICE_STATE st{};
        g_music.x->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (last && st.BuffersQueued == 0) { g_music.ended.store(true); return; }
        while (!last && st.BuffersQueued < (UINT32)kMusicParts) {
            std::vector<float>& p = g_music.part[next];
            p.resize((size_t)kMusicPart * 2);
            int have = 0;
            bool again = false;              /* went back to the start without a sound since */
            while (have < kMusicPart) {
                ma_uint64 got = 0;
                ma_decoder_read_pcm_frames(&g_music.dec, p.data() + (size_t)have * 2, (ma_uint64)(kMusicPart - have), &got);
                have += (int)got;
                if (got > 0) { again = false; continue; }
                if (!g_music.loop || again || ma_decoder_seek_to_pcm_frame(&g_music.dec, 0) != MA_SUCCESS) { last = true; break; }
                again = true;
            }
            if (have == 0) break;
            XAUDIO2_BUFFER b{};
            b.AudioBytes = (UINT32)have * 8;
            b.pAudioData = (const BYTE*)p.data();
            if (last) b.Flags = XAUDIO2_END_OF_STREAM;
            if (FAILED(g_music.x->SubmitSourceBuffer(&b))) { last = true; break; }
            next = (next + 1) % kMusicParts;
            ++st.BuffersQueued;
        }
    } while (WaitForSingleObject(g_music.stop, 50) == WAIT_TIMEOUT);
}

static void music_apply_volume() { if (g_music.x) g_music.x->SetVolume(g.musicVolume / 1000.f); }

static bool music_ended() {
    if (!g_music.x || g_music.worker.joinable()) return g_music.ended.load();
    XAUDIO2_VOICE_STATE st{};                /* a whole song handed over at once */
    g_music.x->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    return st.BuffersQueued == 0;
}

static void music_close() {
    if (g_music.worker.joinable()) {
        SetEvent(g_music.stop);
        g_music.worker.join();
    }
    if (g_music.stop) { CloseHandle(g_music.stop); g_music.stop = nullptr; }
    if (g_music.x) {
        g_music.x->Stop(0);
        g_music.x->DestroyVoice();
        g_music.x = nullptr;
    }
    if (g_music.decOn) ma_decoder_uninit(&g_music.dec);
    g_music.decOn = false;
    std::vector<uint8_t>().swap(g_music.file);
    g_music.ended.store(false);
    g.musicPlaying = false;
}

extern "C" int engine_music_play(const char* path, int loop) {
    if (!path || !*path) return 0;
    music_close();
    std::string resolved = asset_resolve(path);
    std::error_code ec;
    if (!fs::exists(resolved, ec)) resolved = (fs::path(engine_exe_dir()) / path).string();
    if (!fs::exists(resolved, ec)) {
        log_push(std::string("[music] missing: ") + path);
        return 0;
    }
    if (!sfx_engine_ok()) return 0;
    /* music used to set the program's own volume in Windows, which Windows
       remembers: a game left at 0 would stay silent */
    DWORD was = 0;
    if (waveOutGetVolume(nullptr, &was) == MMSYSERR_NOERROR && was == 0) waveOutSetVolume(nullptr, 0xFFFFFFFF);

    g_music.loop = loop != 0;
    g_music.file = content_read_bytes(resolved);
    ma_decoder_config c = ma_decoder_config_init(ma_format_f32, 2, kMusicRate);
    g_music.decOn = !g_music.file.empty()
        && ma_decoder_init_memory(g_music.file.data(), g_music.file.size(), &c, &g_music.dec) == MA_SUCCESS;
    if (g_music.decOn) {
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        wf.nChannels = 2;
        wf.nSamplesPerSec = kMusicRate;
        wf.wBitsPerSample = 32;
        wf.nBlockAlign = 8;
        wf.nAvgBytesPerSec = kMusicRate * 8;
        if (FAILED(g_xa->CreateSourceVoice(&g_music.x, &wf))) g_music.x = nullptr;
    } else if (PcmClip* clip = sfx_decode(resolved)) {   /* wma, m4a: what Windows itself can read */
        if (FAILED(g_xa->CreateSourceVoice(&g_music.x, clip->wf()))) g_music.x = nullptr;
        XAUDIO2_BUFFER b{};
        b.AudioBytes = (UINT32)clip->pcm.size();
        b.pAudioData = clip->pcm.data();
        b.Flags = XAUDIO2_END_OF_STREAM;
        if (loop) b.LoopCount = XAUDIO2_LOOP_INFINITE;
        if (g_music.x && FAILED(g_music.x->SubmitSourceBuffer(&b))) { g_music.x->DestroyVoice(); g_music.x = nullptr; }
    }
    if (!g_music.x) {
        music_close();
        log_push(std::string("[music] could not play: ") + resolved);
        return 0;
    }
    music_apply_volume();
    if (g_music.decOn) {
        g_music.stop = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        g_music.worker = std::thread(music_work);
    }
    g_music.x->Start(0);
    g.musicPlaying = true;
    return 1;
}

#else  /* Linux: every voice and the music mixed into one device */

struct PcmClip {
    std::vector<int16_t> pcm;   /* stereo */
    int rate = 44100;
};

struct SfxVoice {
    std::atomic<int> done{ 0 };
    const PcmClip* clip = nullptr;   /* null: not playing */
    double pos = 0;                  /* in frames of the clip */
    bool loop = false, on = false;
    float left = 0, right = 0;       /* wanted volume, and the one now: */
    float nowL = -1, nowR = -1;      /* it slides there, so nothing clicks */
};

static const int kMixRate = 48000;
static ma_device g_mixDevice;
static std::mutex g_mixLock;               /* voices and music, against the device's thread */
static std::vector<SfxVoice*> g_mixVoices;
static ma_decoder g_mixMusic;
static bool g_mixMusicOn = false, g_mixMusicLoop = false;
static std::vector<uint8_t> g_mixMusicFile;   /* the decoder reads from it */
static std::atomic<float> g_mixMusicVolume{ 0.75f };
static int g_xaReady = 0, g_xaFailed = 0;
static std::unordered_map<std::string, std::unique_ptr<PcmClip>> g_pcmCache;

static void mix_voice(SfxVoice& v, float* out, ma_uint32 frames) {
    const int64_t n = (int64_t)v.clip->pcm.size() / 2;
    const int16_t* p = v.clip->pcm.data();
    const double step = (double)v.clip->rate / kMixRate;
    if (v.nowL < 0) { v.nowL = v.left; v.nowR = v.right; }
    const float dl = (v.left - v.nowL) / frames, dr = (v.right - v.nowR) / frames;
    for (ma_uint32 i = 0; i < frames; ++i) {
        if (v.pos >= (double)n) {
            if (!v.loop) { v.on = false; v.done.store(1); return; }
            v.pos = std::fmod(v.pos, (double)n);
        }
        const int64_t a = (int64_t)v.pos;
        const int64_t b = a + 1 < n ? a + 1 : (v.loop ? 0 : a);
        const float t = (float)(v.pos - (double)a);
        v.nowL += dl;
        v.nowR += dr;
        out[i * 2]     += (p[a * 2]     + (p[b * 2]     - p[a * 2])     * t) / 32768.f * v.nowL;
        out[i * 2 + 1] += (p[a * 2 + 1] + (p[b * 2 + 1] - p[a * 2 + 1]) * t) / 32768.f * v.nowR;
        v.pos += step;
    }
}

static void mix_music(float* out, ma_uint32 frames) {
    float part[512];
    const float vol = g_mixMusicVolume.load();
    bool rewound = false;
    while (frames > 0) {
        ma_uint64 got = 0;
        ma_decoder_read_pcm_frames(&g_mixMusic, part, std::min<ma_uint32>(frames, 256), &got);
        if (got == 0) {
            if (!g_mixMusicLoop || rewound || ma_decoder_seek_to_pcm_frame(&g_mixMusic, 0) != MA_SUCCESS) {
                g_mixMusicOn = false;
                return;
            }
            rewound = true;
            continue;
        }
        rewound = false;
        for (ma_uint64 i = 0; i < got * 2; ++i) out[i] += part[i] * vol;
        out += got * 2;
        frames -= (ma_uint32)got;
    }
}

/* on the device's thread */
static void mix_callback(ma_device*, void* output, const void*, ma_uint32 frames) {
    float* out = (float*)output;   /* silence already */
    std::lock_guard<std::mutex> l(g_mixLock);
    for (SfxVoice* v : g_mixVoices) if (v->on && v->clip) mix_voice(*v, out, frames);
    if (g_mixMusicOn) mix_music(out, frames);
}

static int sfx_engine_ok() {
    if (g_xaReady) return 1;
    if (g_xaFailed) return 0;
    ma_device_config c = ma_device_config_init(ma_device_type_playback);
    c.playback.format = ma_format_f32;
    c.playback.channels = 2;
    c.sampleRate = kMixRate;
    c.dataCallback = mix_callback;
    if (ma_device_init(nullptr, &c, &g_mixDevice) != MA_SUCCESS || ma_device_start(&g_mixDevice) != MA_SUCCESS) {
        g_xaFailed = 1;
        sfx_log_once("[sfx] audio device failed to start");
        return 0;
    }
    if (g_mixDevice.pContext->backend == ma_backend_null) sfx_log_once("[sfx] no sound output found on this computer");
    g_xaReady = 1;
    return 1;
}

static void sfx_device_close() {
    if (g_xaReady) ma_device_uninit(&g_mixDevice);
    g_xaReady = 0;
}

static PcmClip* sfx_decode(const std::string& path) {
    auto found = g_pcmCache.find(path);
    if (found != g_pcmCache.end()) return found->second.get();
    const std::vector<uint8_t> file = content_read_bytes(path);
    ma_decoder_config c = ma_decoder_config_init(ma_format_s16, 2, 0);   /* its own rate */
    ma_decoder d;
    if (file.empty() || ma_decoder_init_memory(file.data(), file.size(), &c, &d) != MA_SUCCESS) return nullptr;
    auto clip = std::make_unique<PcmClip>();
    clip->rate = (int)d.outputSampleRate;
    std::vector<int16_t> part(8192 * 2);
    for (ma_uint64 got = 0; ma_decoder_read_pcm_frames(&d, part.data(), 8192, &got), got > 0; got = 0)
        clip->pcm.insert(clip->pcm.end(), part.begin(), part.begin() + (ptrdiff_t)got * 2);
    ma_decoder_uninit(&d);
    if (clip->pcm.empty() || clip->rate <= 0) return nullptr;
    return (g_pcmCache[path] = std::move(clip)).get();
}

static void sfx_voice_free(SfxVoice& v) {
    if (!v.clip) return;
    std::lock_guard<std::mutex> l(g_mixLock);
    g_mixVoices.erase(std::remove(g_mixVoices.begin(), g_mixVoices.end(), &v), g_mixVoices.end());
    v.clip = nullptr;
    v.on = false;
}

static bool sfx_voice_new(SfxVoice& v, PcmClip* clip, bool loop) {
    if (clip->pcm.size() < 2) return false;
    v.clip = clip;
    v.loop = loop;
    v.on = false;
    v.pos = 0;
    v.nowL = v.nowR = -1;
    std::lock_guard<std::mutex> l(g_mixLock);
    g_mixVoices.push_back(&v);
    return true;
}

static void sfx_voice_go(SfxVoice& v) {
    std::lock_guard<std::mutex> l(g_mixLock);
    v.on = true;
}

static void sfx_voice_volume(SfxVoice& v, PcmClip*, float, float left, float right) {
    std::lock_guard<std::mutex> l(g_mixLock);
    v.left = left;
    v.right = right;
}

static std::unique_ptr<PcmClip> sfx_clip_of(const std::vector<int16_t>& stereo, int rate) {
    auto clip = std::make_unique<PcmClip>();
    clip->pcm = stereo;
    clip->rate = rate;
    return clip;
}

/* ---- music: read from the file while it plays */

static void music_apply_volume() { g_mixMusicVolume.store(g.musicVolume / 1000.f); }

static bool music_ended() {
    std::lock_guard<std::mutex> l(g_mixLock);
    return !g_mixMusicOn;
}

static void music_close() {
    if (g_xaReady) {
        std::lock_guard<std::mutex> l(g_mixLock);
        g_mixMusicOn = false;
    }
    if (!g_mixMusicFile.empty()) ma_decoder_uninit(&g_mixMusic);
    g_mixMusicFile.clear();
    g_mixMusicFile.shrink_to_fit();
    g.musicPlaying = false;
}

extern "C" int engine_music_play(const char* path, int loop) {
    if (!path || !*path) return 0;
    music_close();
    std::string resolved = asset_resolve(path);
    std::error_code ec;
    if (!fs::exists(resolved, ec)) resolved = std::string(engine_exe_dir()) + "/" + path;
    if (!fs::exists(resolved, ec)) {
        log_push(std::string("[music] missing: ") + path);
        return 0;
    }
    if (!sfx_engine_ok()) return 0;
    g_mixMusicFile = content_read_bytes(resolved);
    ma_decoder_config c = ma_decoder_config_init(ma_format_f32, 2, kMixRate);
    if (g_mixMusicFile.empty()
        || ma_decoder_init_memory(g_mixMusicFile.data(), g_mixMusicFile.size(), &c, &g_mixMusic) != MA_SUCCESS) {
        g_mixMusicFile.clear();
        log_push(std::string("[music] could not play: ") + resolved);
        return 0;
    }
    music_apply_volume();
    std::lock_guard<std::mutex> l(g_mixLock);
    g_mixMusicLoop = loop != 0;
    g_mixMusicOn = true;
    g.musicPlaying = true;
    return 1;
}
#endif

/* ---- the sounds playing, the same everywhere */

static int g_sfxLive = 0;
static std::string g_previewPath;

struct SfxSlot {
    SfxVoice voice;
    int used = 0;
    int loop = 0;
    int spatial = 0;
    int follow = 0;
    int entity = -1;
    float x = 0, y = 0, z = 0;
    int range = 800;
    std::string path;
    PcmClip* clip = nullptr;
    float gain = 1.f;   /* on top of the master volume (weather sounds fade) */
};

static const int kSfxMax = 16;
static SfxSlot g_sfxSlot[kSfxMax];

static void sfx_voice_stop(SfxSlot& s) {
    sfx_voice_free(s.voice);
    s.used = 0;
    s.loop = 0;
    s.follow = 0;
    s.spatial = 0;
    s.entity = -1;
    s.clip = nullptr;
    s.path.clear();
    s.voice.done.store(0);
}

static void sfx_stop_all() {
    for (int i = 0; i < kSfxMax; ++i) sfx_voice_stop(g_sfxSlot[i]);
    g_previewPath.clear();
}

static void sfx_shutdown() {
    music_close();
    sfx_stop_all();
    g_pcmCache.clear();
    sfx_device_close();
}

struct SfxEar { float x, y, z, yaw; int mode; int n = 1; float at[4][3] = {}; };   /* n > 1: split screen, an ear a player */

static int sfx_players(int cams[4]);   /* players.inl */

static SfxEar sfx_ear_at(int only) {
    SfxEar L;
    L.x = g.width * 0.5f;
    L.y = g.height * 0.5f;
    L.z = 0;
    L.yaw = 0;
    L.mode = g.render3d ? 1 : 0;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || (only >= 0 ? s != only : !e.isCamera)) continue;
        L.x = e.x + e.w * 0.5f;
        L.y = e.y + e.h * 0.5f;
        L.z = (float)e.z;
        int yaw = e.rotY;
        if (yaw > 180) yaw -= 360;
        L.yaw = (float)yaw;
        if (e.text == "look") {
            L.mode = 2;
            int pitch = e.rotX;
            if (pitch > 180) pitch -= 360;
            float pr = (float)pitch * 0.0174532925f;
            if (pr > 1.55f) pr = 1.55f;
            if (pr < -1.55f) pr = -1.55f;
            float yr = L.yaw * 0.0174532925f;
            float lx = std::cos(pr) * std::cos(yr);
            float ly = -std::sin(pr);
            float lz = std::cos(pr) * std::sin(yr);
            L.x += lx * 42.f;
            L.y += ly * 42.f;
            L.z += lz * 42.f;
        }
        break;
    }
    return L;
}

static SfxEar sfx_ear() {
    int cams[4];
    const int n = sfx_players(cams);
    if (n == 0) return sfx_ear_at(-1);
    SfxEar L = sfx_ear_at(cams[0]);
    for (int i = 0; i < n; ++i) {
        const SfxEar e = sfx_ear_at(cams[i]);
        L.at[i][0] = e.x; L.at[i][1] = e.y; L.at[i][2] = e.z;
    }
    L.n = n;
    return L;
}

static void sfx_apply(SfxSlot& s, const SfxEar& L) {
    float master = g.sfxVolume / 1000.f;
    float atten = 1.f;
    float pan = 0.f;
    if (s.spatial) {
        float dx = s.x - L.x;
        float dy = s.y - L.y;
        float dz = s.z - L.z;
        float dist;
        float side;
        if (L.n > 1) {   /* as loud as for the player nearest to it, and from the middle */
            dist = 1e30f;
            side = 0.f;
            for (int i = 0; i < L.n; ++i) {
                const float ax = s.x - L.at[i][0], ay = s.y - L.at[i][1], az = s.z - L.at[i][2];
                dist = std::min(dist, std::sqrt(ax * ax + ay * ay + az * az));
            }
        } else if (L.mode == 0) {
            dist = std::sqrt(dx * dx + dy * dy);
            side = dx;
        } else if (L.mode == 2) {
            dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            float yr = L.yaw * 0.0174532925f;
            side = dx * std::sin(yr) + dz * (-std::cos(yr));
        } else {
            dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            side = dx;
        }
        float range = (float)s.range;
        if (range < 1.f) range = 1.f;
        atten = 1.f - dist / range;
        if (atten < 0.f) atten = 0.f;
        pan = side / (range * 0.5f);
        if (pan < -1.f) pan = -1.f;
        if (pan > 1.f) pan = 1.f;
    }
    float gain = master * atten * s.gain;
    float angle = (pan + 1.f) * 0.78539816f;
    float left = std::cos(angle) * gain;
    float right = std::sin(angle) * gain;
    sfx_voice_volume(s.voice, s.clip, gain, left, right);
}

static int sfx_acquire() {
    for (int i = 0; i < kSfxMax; ++i) if (!g_sfxSlot[i].used) return i;
    for (int i = 0; i < kSfxMax; ++i) if (g_sfxSlot[i].used && !g_sfxSlot[i].loop) return i;
    return -1;
}

/* The slot that is playing, or -1. */
static int sfx_start_idx(const std::string& resolved, float x, float y, float z,
                         int range, int loop, int spatial, int follow, int entity, float gain = 1.f) {
    if (!sfx_engine_ok()) return -1;
    PcmClip* clip = sfx_decode(resolved);
    if (!clip) {
        sfx_log_once(std::string("[sfx] could not play: ") + resolved);
        return -1;
    }
    int idx = sfx_acquire();
    if (idx < 0) return -1;
    SfxSlot& s = g_sfxSlot[idx];
    sfx_voice_stop(s);
    if (!sfx_voice_new(s.voice, clip, loop != 0)) {
        sfx_log_once(std::string("[sfx] could not play: ") + resolved);
        return -1;
    }
    s.loop = loop ? 1 : 0;
    s.used = 1;
    s.spatial = spatial ? 1 : 0;
    s.follow = follow ? 1 : 0;
    s.entity = entity;
    s.x = x; s.y = y; s.z = z;
    s.range = range > 0 ? range : 800;
    s.path = resolved;
    s.clip = clip;
    s.gain = gain;
    s.voice.done.store(0);
    sfx_apply(s, sfx_ear());
    sfx_voice_go(s.voice);
    return idx;
}

static int sfx_start(const std::string& resolved, float x, float y, float z,
                     int range, int loop, int spatial, int follow, int entity) {
    return sfx_start_idx(resolved, x, y, z, range, loop, spatial, follow, entity) >= 0 ? 1 : 0;
}

/* Sound made by the engine (weather, glass): 16-bit stereo samples kept
   under a name that is not a file. */
static void sfx_pcm_cache(const std::string& key, const std::vector<int16_t>& stereo, int rate) {
    if (g_pcmCache.count(key)) return;
    g_pcmCache[key] = sfx_clip_of(stereo, rate);
}

/* Plays it everywhere at once. The slot that plays it, or -1. */
static int sfx_play_pcm(const std::string& key, const std::vector<int16_t>& stereo, int rate,
                        int loop, float gain) {
    if (!sfx_engine_ok() || stereo.size() < 4) return -1;
    sfx_pcm_cache(key, stereo, rate);
    return sfx_start_idx(key, 0, 0, 0, 800, loop, 0, 0, -1, gain);
}

/* The same, heard from scene point x, y, z (px) out to range px. */
static int sfx_play_pcm_at(const std::string& key, const std::vector<int16_t>& stereo, int rate,
                           float x, float y, float z, int range, float gain) {
    if (!sfx_engine_ok() || stereo.size() < 4) return -1;
    sfx_pcm_cache(key, stereo, rate);
    return sfx_start_idx(key, x, y, z, range, 0, 1, 0, -1, gain);
}

/* Whether slot idx is still playing key. */
static bool sfx_slot_is(int idx, const std::string& key) {
    return idx >= 0 && idx < kSfxMax && g_sfxSlot[idx].used && !g_sfxSlot[idx].voice.done.load()
        && g_sfxSlot[idx].path == key;
}
static void sfx_slot_gain(int idx, float gain) {
    if (idx < 0 || idx >= kSfxMax || !g_sfxSlot[idx].used) return;
    g_sfxSlot[idx].gain = gain;
    sfx_apply(g_sfxSlot[idx], sfx_ear());
}
static void sfx_slot_stop(int idx) {
    if (idx < 0 || idx >= kSfxMax || !g_sfxSlot[idx].used) return;
    sfx_voice_stop(g_sfxSlot[idx]);
}

static std::string sfx_resolve(const char* path) {
    if (!path || !*path) return "";
    std::string resolved = asset_resolve(path);
    std::error_code ec;
    if (!fs::exists(resolved, ec)) {
        std::string fallback = std::string(engine_exe_dir()) + "\\" + path;
        if (fs::exists(fallback, ec)) resolved = fallback;
        else {
            sfx_log_once(std::string("[sfx] missing: ") + path);
            return "";
        }
    }
    /* Encrypted assets are decrypted in memory by sfx_decode, which caches
       the decoded sound by this path. */
    return resolved;
}

static void sfx_place_entity(const Entity& e, float& x, float& y, float& z) {
    x = e.x + e.w * 0.5f;
    y = e.y + e.h * 0.5f;
    z = e.z + e.depth * 0.5f;
}

static void sfx_restart_scene() {
    sfx_stop_all();
    if (!g_sfxLive) return;
    for (int i = 0; i < (int)g.entities.size(); ++i) {
        const Entity& e = g.entities[i];
        if (!e.active || e.sound.empty()) continue;
        std::string path = sfx_resolve(e.sound.c_str());
        if (path.empty()) continue;
        float x, y, z;
        sfx_place_entity(e, x, y, z);
        sfx_start(path, x, y, z, e.soundRange, e.soundLoop, 1, 1, i);
    }
}

static void sfx_tick() {
    if (!g_xaReady) return;
    SfxEar ear = sfx_ear();
    for (int i = 0; i < kSfxMax; ++i) {
        SfxSlot& s = g_sfxSlot[i];
        if (!s.used) continue;
        if (s.voice.done.load()) { sfx_voice_stop(s); continue; }
        if (s.follow) {
            if (s.entity < 0 || s.entity >= (int)g.entities.size() || !g.entities[s.entity].active
                || g.entities[s.entity].sound.empty()) {
                sfx_voice_stop(s);
                continue;
            }
            sfx_place_entity(g.entities[s.entity], s.x, s.y, s.z);
            s.range = g.entities[s.entity].soundRange > 0 ? g.entities[s.entity].soundRange : 800;
        }
        sfx_apply(s, ear);
    }
}

extern "C" int engine_sfx_play(const char* path) {
    std::string resolved = sfx_resolve(path);
    if (resolved.empty()) return 0;
    return sfx_start(resolved, 0, 0, 0, 800, 0, 0, 0, -1);
}

/* 1 started, 2 stopped the one already playing, 0 failed. */
extern "C" int engine_sfx_preview(const char* path) {
    std::string resolved = sfx_resolve(path);
    if (resolved.empty()) return 0;
    int same = 0;
    for (int i = 0; i < kSfxMax; ++i) {
        SfxSlot& s = g_sfxSlot[i];
        if (!s.used || s.follow) continue;
        int mine = 0;
        if (!g_previewPath.empty() && s.path == g_previewPath) mine = 1;
        if (s.path == resolved) mine = 1;
        if (!mine) continue;
        if (s.path == resolved && !s.voice.done.load()) same = 1;
        sfx_voice_stop(s);
    }
    g_previewPath.clear();
    if (same) return 2;
    int ok = sfx_start(resolved, 0, 0, 0, 800, 0, 0, 0, -1);
    if (ok) g_previewPath = resolved;
    return ok;
}

extern "C" int engine_sfx_preview_on() {
    if (g_previewPath.empty()) return 0;
    for (int i = 0; i < kSfxMax; ++i) {
        SfxSlot& s = g_sfxSlot[i];
        if (s.used && !s.follow && !s.voice.done.load() && s.path == g_previewPath) return 1;
    }
    g_previewPath.clear();
    return 0;
}

extern "C" int engine_sfx_play_at(const char* path, float x, float y, float z) {
    std::string resolved = sfx_resolve(path);
    if (resolved.empty()) return 0;
    return sfx_start(resolved, x, y, z, 800, 0, 1, 0, -1);
}

static void sfx_on_scene_loaded() {
    if (g_sfxLive) sfx_restart_scene();
}

extern "C" void engine_sfx_set_live(int on) {
    int want = on ? 1 : 0;
    if (g_sfxLive == want) {
        if (want) sfx_restart_scene();
        return;
    }
    g_sfxLive = want;
    if (want) sfx_restart_scene();
    else sfx_stop_all();
}
