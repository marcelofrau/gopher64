// UWP-PORT: XAudio2 audio backend implementation. See g64_xaudio2.h. (D-08)
//
// Architecture (adapted from Ymir's xaudio2_backend.cpp, commit 071639c9, to gopher64's push
// model): the emulator pushes S16LE stereo frames into a lock-guarded ring buffer. XAudio2 owns
// a source voice with N recycled buffers; its IXAudio2VoiceCallback::OnBufferEnd thread refills
// the next buffer from the ring, applying the input/output rates and ratio as linear resampling. If the ring
// runs dry the tail is zero-filled (no click-free hold yet; matches SDL's underrun silence).
// The producer and audio callback share a mutex; diagnostic output runs after it is released.

#include "g64_xaudio2.h"

#include <windows.h>
#include <xaudio2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

extern "C" void gopher64_uwp_log_native(const char *message);

namespace {

constexpr size_t kBufferCount = 4;      // recycled XAudio2 buffers in flight
constexpr size_t kFramesPerBuffer = 512; // stereo frames per buffer (matches Ymir's low-latency choice)

thread_local char g_last_error[256] = {0};

void set_error(const char *msg) {
    std::strncpy(g_last_error, msg, sizeof(g_last_error) - 1);
    g_last_error[sizeof(g_last_error) - 1] = '\0';
}

} // namespace

struct G64Audio {
    IXAudio2 *engine = nullptr;
    IXAudio2MasteringVoice *mastering = nullptr;
    IXAudio2SourceVoice *source = nullptr;

    std::mutex mutex;
    int freq = 44100;
    int output_freq = 44100;
    int channels = 2;
    float gain = 1.0f;
    float freq_ratio = 1.0f;
    std::atomic<bool> running{false};

    // Ring buffer of interleaved S16 samples (not frames).
    std::vector<int16_t> ring;
    size_t ring_head = 0; // read position
    size_t ring_tail = 0; // write position
    size_t ring_count = 0; // samples currently stored
    std::atomic<size_t> ring_count_atomic{0}; // lock-free mirror for g64_audio_queued()

    // Fractional read cursor for linear resampling.
    double resample_pos = 0.0;
    int16_t last_l = 0, last_r = 0; // last emitted frame, faded out on underrun to avoid a click

    // Recycled output buffers.
    std::vector<std::vector<int16_t>> buffers;
    std::array<bool, kBufferCount> in_flight{};
    size_t next_buffer = 0;
    uint64_t underrun_frames = 0;
    uint64_t concealed_frames = 0;
    uint64_t stretched_frames = 0;
    std::vector<int16_t> stretch_buffer;
    uint64_t overflow_samples = 0;
    uint64_t submit_failures = 0;
    bool full_refill = false;
    uint64_t exact_drains = 0;
    uint64_t cleared_frames = 0;
    size_t min_queued = SIZE_MAX;
    std::atomic<HRESULT> voice_error{S_OK};
    HRESULT last_submit_error = S_OK;
    uint64_t last_report_ms = 0;

    struct VoiceCallback;
    VoiceCallback *callback = nullptr;

    void refill_locked();
    void stretch_locked(size_t frames);
    size_t resample_locked(int16_t *out, size_t frames);
    void release_locked();
};

// --- ring helpers (call with mutex held) -----------------------------------
namespace {

constexpr size_t kRingCap = 32768; // power-of-2 (~0.51 s at 32 kHz stereo); enables mask indexing
constexpr size_t kRingMask = kRingCap - 1;

void ring_push(G64Audio *a, const int16_t *src, size_t samples) {
    if (a->ring.size() != kRingCap || samples == 0) {
        return;
    }
    if (samples > kRingCap) {
        a->overflow_samples += samples - kRingCap;
        src += (samples - kRingCap);
        samples = kRingCap;
    }
    const size_t free_space = kRingCap - a->ring_count;
    if (samples > free_space) {
        const size_t drop = samples - free_space;
        a->overflow_samples += drop;
        a->ring_head = (a->ring_head + drop) & kRingMask;
        a->ring_count -= drop;
    }
    const size_t first = (kRingCap - a->ring_tail) < samples ? (kRingCap - a->ring_tail) : samples;
    std::memcpy(a->ring.data() + a->ring_tail, src, first * sizeof(int16_t));
    if (samples > first) {
        std::memcpy(a->ring.data(), src + first, (samples - first) * sizeof(int16_t));
    }
    a->ring_tail = (a->ring_tail + samples) & kRingMask;
    a->ring_count += samples;
    a->ring_count_atomic.store(a->ring_count, std::memory_order_relaxed);
}

// Read one interleaved stereo frame (2 samples) at integer offset `frame` from head, without
// consuming. Returns false if not enough data.
bool ring_peek_frame(const G64Audio *a, size_t frame, int16_t &l, int16_t &r) {
    const size_t sample_index = frame * 2;
    if (sample_index + 1 >= a->ring_count) {
        return false;
    }
    const size_t idx = (a->ring_head + sample_index) & kRingMask;
    l = a->ring[idx];
    r = a->ring[(idx + 1) & kRingMask];
    return true;
}

// Consume `frames` stereo frames from the head.
void ring_consume_frames(G64Audio *a, size_t frames) {
    size_t samples = frames * 2;
    if (samples > a->ring_count) {
        samples = a->ring_count;
    }
    a->ring_head = (a->ring_head + samples) & kRingMask;
    a->ring_count -= samples;
    a->ring_count_atomic.store(a->ring_count, std::memory_order_relaxed);
}

} // namespace

// --- XAudio2 voice callback -------------------------------------------------
struct G64Audio::VoiceCallback final : public IXAudio2VoiceCallback {
    explicit VoiceCallback(G64Audio &owner) noexcept : owner(owner) {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) noexcept override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() noexcept override {}
    void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT error) noexcept override {
        owner.voice_error.store(error, std::memory_order_relaxed);
    }
    void STDMETHODCALLTYPE OnBufferStart(void *) noexcept override {}
    void STDMETHODCALLTYPE OnLoopEnd(void *) noexcept override {}
    void STDMETHODCALLTYPE OnBufferEnd(void *context) noexcept override {
        const size_t index = reinterpret_cast<size_t>(context);
        std::lock_guard<std::mutex> lock(owner.mutex);
        if (index < kBufferCount) {
            owner.in_flight[index] = false;
        }
        if (owner.running.load(std::memory_order_relaxed)) {
            owner.refill_locked();
        }
    }
    G64Audio &owner;
};

// For a short gap, repeat a slice at the best matching stereo overlap. Keep both
// ends of the real block intact so the next DMA continues at the original pitch.
static bool bridge_short_gap(int16_t *out, size_t produced, size_t frames) {
    constexpr size_t overlap = 64;
    const size_t gap = frames - produced;
    if (!gap || gap > 128 || produced < gap + 2 * overlap) return false;
    size_t best = gap;
    uint64_t cost = UINT64_MAX;
    for (size_t start = gap + 1; start + overlap < produced; start += 4) {
        uint64_t error = 0;
        for (size_t i = start * 2; i < (start + overlap) * 2; ++i) {
            const int64_t delta = out[i] - out[i - gap * 2];
            error += delta * delta;
        }
        if (error < cost) {
            best = start;
            cost = error;
            if (!cost) break;
        }
    }
    // Work backwards so the earlier source remains available even for tiny gaps.
    for (size_t f = frames; f-- > best;) {
        const int weight = f - best < overlap ? int(f - best + 1) : int(overlap);
        for (size_t i = f * 2; i < f * 2 + 2; ++i) {
            const int earlier = out[i - gap * 2];
            out[i] = weight == int(overlap) ? int16_t(earlier) :
                int16_t((out[i] * (int(overlap) - weight) + earlier * weight) / int(overlap));
        }
    }
    return true;
}

// Slows playback without changing pitch while the game produces audio below real time. When the
// queue cannot cover this refill plus half of another, repeat whole waveform periods of the
// queued audio, picked by correlation and crossfaded. Both ends of the queue stay untouched, so
// the previous block and the next DMA still join exactly.
void G64Audio::stretch_locked(size_t frames) {
    const double step = static_cast<double>(freq_ratio) * freq / output_freq;
    const size_t need = static_cast<size_t>(resample_pos + frames * step) + 2;
    const size_t want = need + need / 2;
    const size_t have = ring_count / 2;
    const size_t overlap = static_cast<size_t>(freq) / 250; // 4 ms
    const size_t min_lag = static_cast<size_t>(freq) / 400; // 2.5 ms
    const size_t max_lag = static_cast<size_t>(freq) / 70;  // 14 ms
    if (have >= want || overlap == 0 || min_lag == 0) {
        return;
    }
    std::vector<int16_t> &x = stretch_buffer;
    x.resize(have * 2);
    for (size_t i = 0; i < have * 2; ++i) {
        x[i] = ring[(ring_head + i) & kRingMask];
    }
    const auto mono = [&x](size_t frame) { return float(x[frame * 2]) + float(x[frame * 2 + 1]); };
    // Below about 57% of real time the gap is left to the fade: longer repeats sound like echo.
    const size_t limit = have + have * 3 / 4;
    size_t at = 0;
    size_t total = have;
    while (total < want && at + min_lag + overlap <= total) {
        const size_t longest = (std::min)({max_lag, total - at - overlap, limit - total});
        if (longest < min_lag) {
            break;
        }
        size_t lag = longest;
        float best = 0.0f;
        for (size_t candidate = min_lag; candidate <= longest; ++candidate) {
            float cross = 0.0f, energy = 1.0f;
            for (size_t i = 0; i < overlap; i += 2) {
                const float later = mono(at + candidate + i);
                cross += mono(at + i) * later;
                energy += later * later;
            }
            const float score = cross / std::sqrt(energy);
            if (score > best) {
                best = score;
                lag = candidate;
            }
        }
        // x[..at+lag] plays as is, then fades back into x[at..] and continues from there.
        x.insert(x.begin() + (at + lag) * 2, x.begin() + at * 2, x.begin() + (at + lag) * 2);
        for (size_t i = 0; i < overlap; ++i) {
            const size_t to = (at + lag + i) * 2;
            // The old continuation moved up by `lag` frames with the insertion.
            const size_t from = to + lag * 2;
            const int weight = static_cast<int>(i + 1);
            const int whole = static_cast<int>(overlap + 1);
            for (size_t c = 0; c < 2; ++c) {
                x[to + c] = static_cast<int16_t>((x[from + c] * (whole - weight) + x[to + c] * weight) / whole);
            }
        }
        total += lag;
        at += lag + overlap;
    }
    if (total == have) {
        return;
    }
    ring_head = (ring_head - (total - have) * 2) & kRingMask;
    for (size_t i = 0; i < total * 2; ++i) {
        ring[(ring_head + i) & kRingMask] = x[i];
    }
    ring_count = total * 2;
    ring_count_atomic.store(ring_count, std::memory_order_relaxed);
    stretched_frames += total - have;
}

size_t G64Audio::resample_locked(int16_t *out, size_t frames) {    // shortcut: queued samples use the latest input rate, track rate segments if games switch mid-buffer.
    const double step = static_cast<double>(freq_ratio) * freq / output_freq;
    size_t produced = 0;
    for (size_t f = 0; f < frames; ++f) {
        const size_t base = static_cast<size_t>(resample_pos);
        int16_t l0, r0, l1, r1;
        if (!ring_peek_frame(this, base, l0, r0)) {
            break; // ran dry
        }
        // Linear interpolation toward the next frame when available.
        const double frac = resample_pos - static_cast<double>(base);
        if (frac > 0.0 && ring_peek_frame(this, base + 1, l1, r1)) {
            out[f * 2] = static_cast<int16_t>(l0 + (l1 - l0) * frac);
            out[f * 2 + 1] = static_cast<int16_t>(r0 + (r1 - r0) * frac);
        } else {
            out[f * 2] = l0;
            out[f * 2 + 1] = r0;
        }
        resample_pos += step;
        produced++;
    }

    // Advance the ring by the whole frames we consumed, keep the fractional remainder.
    const size_t consumed = static_cast<size_t>(resample_pos);
    ring_consume_frames(this, consumed);
    resample_pos -= static_cast<double>(consumed);

    // Zero-fill the tail on underrun and mirror upstream's -0.0005 drift nudge down so
    // freq_ratio cannot stay ratcheted at 1.005 indefinitely.
    if (produced > 0) {
        last_l = out[(produced - 1) * 2];
        last_r = out[(produced - 1) * 2 + 1];
    }
    const bool bridged = bridge_short_gap(out, produced, frames);
    if (bridged) {
        concealed_frames += frames - produced;
    } else if (produced < frames) {
        // Ramp the last frame to silence over ~2 ms instead of a hard step to zero.
        constexpr size_t kFade = 64;
        for (size_t f = produced; f < frames; ++f) {
            const size_t i = f - produced;
            const float g = i < kFade ? 1.0f - static_cast<float>(i + 1) / kFade : 0.0f;
            out[f * 2] = static_cast<int16_t>(last_l * g);
            out[f * 2 + 1] = static_cast<int16_t>(last_r * g);
        }
        last_l = last_r = 0;
        const float next = freq_ratio - 0.0005f;
        freq_ratio = next < 0.995f ? 0.995f : next;
    }
    underrun_frames += frames - produced;
    full_refill = produced == frames || bridged;
    if (produced == frames && !ring_count) ++exact_drains;
    if (ring_count / 2 < min_queued) min_queued = ring_count / 2;
    return produced;
}

void G64Audio::refill_locked() {
    if (source == nullptr) {
        return;
    }
    // Find a free buffer slot.
    size_t slot = kBufferCount;
    for (size_t i = 0; i < kBufferCount; ++i) {
        const size_t candidate = (next_buffer + i) % kBufferCount;
        if (!in_flight[candidate]) {
            slot = candidate;
            break;
        }
    }
    if (slot == kBufferCount) {
        return; // all queued; wait for the next OnBufferEnd
    }

    std::vector<int16_t> &out = buffers[slot];
    stretch_locked(kFramesPerBuffer);
    resample_locked(out.data(), kFramesPerBuffer);

    XAUDIO2_BUFFER xbuf{};
    xbuf.AudioBytes = static_cast<UINT32>(kFramesPerBuffer * 2 * sizeof(int16_t));
    xbuf.pAudioData = reinterpret_cast<const BYTE *>(out.data());
    xbuf.pContext = reinterpret_cast<void *>(slot);
    const HRESULT result = source->SubmitSourceBuffer(&xbuf);
    if (FAILED(result)) {
        full_refill = false;
        ++submit_failures;
        last_submit_error = result;
        return;
    }
    in_flight[slot] = true;
    next_buffer = (slot + 1) % kBufferCount;
}

void G64Audio::release_locked() {
    running.store(false, std::memory_order_relaxed);
    if (source != nullptr) {
        source->Stop(0);
        source->FlushSourceBuffers();
        source->DestroyVoice();
        source = nullptr;
    }
    if (mastering != nullptr) {
        mastering->DestroyVoice();
        mastering = nullptr;
    }
    if (engine != nullptr) {
        engine->Release();
        engine = nullptr;
    }
    in_flight.fill(false);
    next_buffer = 0;
}

// --- C ABI ------------------------------------------------------------------
extern "C" {

G64Audio *g64_audio_open(int freq, int channels) {
    if (freq <= 0 || channels != 2) {
        set_error("invalid audio format");
        return nullptr;
    }
    auto *a = new (std::nothrow) G64Audio();
    if (a == nullptr) {
        set_error("out of memory");
        return nullptr;
    }
    a->freq = freq;
    a->output_freq = freq;
    a->channels = channels;
    a->callback = new G64Audio::VoiceCallback(*a);

    // Fixed power-of-2 ring (~0.51 s at 32 kHz stereo); bounds latency and avoids modulo ops.
    a->ring.assign(kRingCap, 0);
    a->buffers.resize(kBufferCount);
    for (auto &b : a->buffers) {
        b.assign(kFramesPerBuffer * 2, 0);
    }

    std::lock_guard<std::mutex> lock(a->mutex);
    if (FAILED(XAudio2Create(&a->engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) || a->engine == nullptr) {
        set_error("XAudio2Create failed");
        a->release_locked();
        delete a->callback;
        delete a;
        return nullptr;
    }
    // This SDK's CreateMasteringVoice has no channel-mask argument (7 params).
    if (FAILED(a->engine->CreateMasteringVoice(&a->mastering, static_cast<UINT32>(channels),
                                               static_cast<UINT32>(freq), 0, nullptr, nullptr,
                                               AudioCategory_GameEffects)) ||
        a->mastering == nullptr) {
        set_error("CreateMasteringVoice failed");
        a->release_locked();
        delete a->callback;
        delete a;
        return nullptr;
    }
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = static_cast<WORD>(channels);
    fmt.nSamplesPerSec = static_cast<DWORD>(freq);
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * (fmt.wBitsPerSample / 8));
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize = 0;
    if (FAILED(a->engine->CreateSourceVoice(&a->source, &fmt, 0, XAUDIO2_DEFAULT_FREQ_RATIO,
                                            a->callback)) ||
        a->source == nullptr) {
        set_error("CreateSourceVoice failed");
        a->release_locked();
        delete a->callback;
        delete a;
        return nullptr;
    }
    a->source->SetVolume(a->gain);
    return a;
}

void g64_audio_put(G64Audio *audio, const void *data, int bytes) {
    if (audio == nullptr || data == nullptr || bytes <= 0) {
        return;
    }
    struct {
        int freq, output_freq;
        float ratio;
        uint64_t queued, underrun, overflow, failures, span_ms;
        HRESULT last_error;
        uint64_t minimum, exact, cleared, concealed, stretched;
    } snapshot{};
    {
        std::lock_guard<std::mutex> lock(audio->mutex);
        ring_push(audio, static_cast<const int16_t *>(data), static_cast<size_t>(bytes) / sizeof(int16_t));
        const uint64_t now = GetTickCount64();
        if (audio->last_report_ms == 0) {
            audio->last_report_ms = now;
        } else if (now - audio->last_report_ms >= 5000) {
            snapshot = {audio->freq, audio->output_freq, audio->freq_ratio, audio->ring_count / 2,
                        audio->underrun_frames, audio->overflow_samples, audio->submit_failures,
                        now - audio->last_report_ms, audio->last_submit_error,
                        audio->min_queued == SIZE_MAX ? 0 : audio->min_queued,
                        audio->exact_drains, audio->cleared_frames, audio->concealed_frames,
                        audio->stretched_frames};
            audio->concealed_frames = audio->stretched_frames = 0;
            audio->min_queued = SIZE_MAX;
            audio->exact_drains = audio->cleared_frames = 0;
            audio->underrun_frames = 0;
            audio->overflow_samples = 0;
            audio->submit_failures = 0;
            audio->last_report_ms = now;
        }
    }
    if (snapshot.span_ms != 0) {
        XAUDIO2_PERFORMANCE_DATA perf{};
        XAUDIO2_VOICE_STATE state{};
        audio->engine->GetPerformanceData(&perf);
        audio->source->GetState(&state);
        char report[512];
        std::snprintf(report, sizeof(report),
                      "audio: input=%dHz voice=%dHz ratio=%.6f queued=%llu frames underrun=%llu frames "
                      "overflow=%llu samples submit_failures=%llu last_submit=0x%08lX span=%llums "
                      "min_queued=%llu exact_drains=%llu cleared=%llu played=%llu buffers=%u "
                      "glitches_total=%u voice_error=0x%08lX concealed=%llu stretched=%llu",
                      snapshot.freq, snapshot.output_freq, snapshot.ratio,
                      static_cast<unsigned long long>(snapshot.queued),
                      static_cast<unsigned long long>(snapshot.underrun),
                      static_cast<unsigned long long>(snapshot.overflow),
                      static_cast<unsigned long long>(snapshot.failures),
                      static_cast<unsigned long>(snapshot.last_error),
                      static_cast<unsigned long long>(snapshot.span_ms), snapshot.minimum,
                      snapshot.exact, snapshot.cleared, state.SamplesPlayed, state.BuffersQueued,
                      perf.GlitchesSinceEngineStarted,
                      static_cast<unsigned long>(audio->voice_error.load(std::memory_order_relaxed)),
                      snapshot.concealed, snapshot.stretched);
        gopher64_uwp_log_native(report);
    }
}

int g64_audio_queued(G64Audio *audio) {
    if (audio == nullptr) {
        return 0;
    }
    return static_cast<int>(audio->ring_count_atomic.load(std::memory_order_relaxed) * sizeof(int16_t));
}

int g64_audio_available(G64Audio *audio) {
    if (!audio) return 0;
    const int queued = g64_audio_queued(audio);
    if (queued) return queued;
    std::lock_guard<std::mutex> lock(audio->mutex);
    // queue_audio inserts recovery silence only when no playable block remains.
    return audio->full_refill ? int(kFramesPerBuffer * 2 * sizeof(int16_t)) : 0;
}

void g64_audio_clear(G64Audio *audio) {
    if (audio == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    audio->cleared_frames += audio->ring_count / 2;
    audio->full_refill = false;
    audio->ring_head = audio->ring_tail = audio->ring_count = 0;
    audio->ring_count_atomic.store(0, std::memory_order_relaxed);
    audio->resample_pos = 0.0;
}

int g64_audio_set_format(G64Audio *audio, int freq, int channels) {
    if (audio == nullptr || freq <= 0 || channels != 2) {
        set_error("invalid audio format");
        gopher64_uwp_log_native("audio: rejected invalid input format");
        return 0;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    audio->freq = freq;
    audio->channels = channels;
    return 1;
}

void g64_audio_set_gain(G64Audio *audio, float gain) {
    if (audio == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    audio->gain = gain;
    if (audio->source != nullptr) {
        audio->source->SetVolume(gain);
    }
}

float g64_audio_get_gain(G64Audio *audio) {
    if (audio == nullptr) {
        return 1.0f;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    return audio->gain;
}

void g64_audio_set_freq_ratio(G64Audio *audio, float ratio) {
    if (audio == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    audio->freq_ratio = ratio;
}

float g64_audio_get_freq_ratio(G64Audio *audio) {
    if (audio == nullptr) {
        return 1.0f;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    return audio->freq_ratio;
}

void g64_audio_pause(G64Audio *audio) {
    if (audio == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    if (audio->source != nullptr) {
        audio->source->Stop(0);
    }
    audio->running.store(false, std::memory_order_relaxed);
}

void g64_audio_resume(G64Audio *audio) {
    if (audio == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(audio->mutex);
    if (audio->source == nullptr) {
        return;
    }
    if (FAILED(audio->source->Start(0))) {
        set_error("source->Start failed");
        return;
    }
    audio->running.store(true, std::memory_order_relaxed);
    for (size_t i = 0; i < kBufferCount; ++i) {
        audio->refill_locked();
    }
}

void g64_audio_close(G64Audio *audio) {
    if (audio == nullptr) {
        return;
    }
    // Detach COM voices under the lock, then tear them down outside the lock so
    // DestroyVoice() cannot AB-BA deadlock with OnBufferEnd() waiting on audio->mutex.
    IXAudio2SourceVoice *source = nullptr;
    IXAudio2MasteringVoice *mastering = nullptr;
    IXAudio2 *engine = nullptr;
    audio->running.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(audio->mutex);
        source = audio->source;
        mastering = audio->mastering;
        engine = audio->engine;
        audio->source = nullptr;
        audio->mastering = nullptr;
        audio->engine = nullptr;
        audio->in_flight.fill(false);
        audio->next_buffer = 0;
    }
    if (source != nullptr) {
        source->Stop(0);
        source->FlushSourceBuffers();
        source->DestroyVoice();
    }
    if (mastering != nullptr) {
        mastering->DestroyVoice();
    }
    if (engine != nullptr) {
        engine->Release();
    }
    delete audio->callback;
    delete audio;
}

const char *g64_audio_last_error(void) {
    return g_last_error;
}

} // extern "C"
