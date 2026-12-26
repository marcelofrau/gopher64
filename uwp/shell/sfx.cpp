// Port-owned (P5 shell). See sfx.h.
#include "sfx.h"

#ifndef G64_SHELL_NO_AUDIO
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>
#endif

#include <algorithm>
#include <cmath>

namespace g64shell {
namespace {

constexpr int kSampleRate = 44100;
constexpr double kTwoPi = 6.28318530717958647692;

// Warm, band-limited N64-style marimba / glassy bell voice:
// fundamental sine + gentle triangle/2nd-harmonic shimmer + soft exponential decay,
// with a short linear attack ramp so there is never a harsh click.
void add_bell_note(std::vector<double>& mix, int sample_rate, double start_sec, double dur_sec, double freq_start,
                   double freq_end, double amp, double decay_rate, double bright = 0.22) {
    const size_t start_idx = static_cast<size_t>(std::max(0.0, start_sec * sample_rate));
    const size_t count = static_cast<size_t>(std::max(1.0, dur_sec * sample_rate));
    if (mix.size() < start_idx + count) mix.resize(start_idx + count, 0.0);

    const double attack_sec = std::min(0.004, dur_sec * 0.15);
    const double release_sec = std::min(0.012, dur_sec * 0.25);
    double phase1 = 0.0;
    double phase2 = 0.0;
    double phase3 = 0.0;

    for (size_t i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / sample_rate;
        const double u = static_cast<double>(i) / static_cast<double>(count);
        // Fast exponential pitch bend (gives the classic N64 menu pop/glide character).
        const double glide = 1.0 - std::exp(-t * 36.0);
        const double freq = freq_start + (freq_end - freq_start) * glide;

        phase1 += kTwoPi * freq / sample_rate;
        phase2 += kTwoPi * (freq * 2.0) / sample_rate;
        phase3 += kTwoPi * (freq * 3.0) / sample_rate;

        // Smooth attack & end-of-clip anti-click tail.
        double env = std::exp(-t * decay_rate);
        if (t < attack_sec) env *= (t / attack_sec);
        const double rem = dur_sec - t;
        if (rem < release_sec) env *= std::max(0.0, rem / release_sec);

        // High harmonics decay faster than the fundamental for a warm 90s console feel.
        const double h2_env = std::exp(-t * decay_rate * 1.9);
        const double h3_env = std::exp(-t * decay_rate * 3.2);
        const double sample =
            std::sin(phase1) + bright * h2_env * std::sin(phase2) + (bright * 0.35) * h3_env * std::sin(phase3);

        mix[start_idx + i] += amp * env * sample * (1.0 - 0.05 * u);
    }
}

// Soft triangle-leaning tone for gentle feedback (e.g., error bump or warm bass support).
void add_warm_note(std::vector<double>& mix, int sample_rate, double start_sec, double dur_sec, double freq_start,
                   double freq_end, double amp, double decay_rate) {
    const size_t start_idx = static_cast<size_t>(std::max(0.0, start_sec * sample_rate));
    const size_t count = static_cast<size_t>(std::max(1.0, dur_sec * sample_rate));
    if (mix.size() < start_idx + count) mix.resize(start_idx + count, 0.0);

    const double attack_sec = std::min(0.006, dur_sec * 0.2);
    const double release_sec = std::min(0.015, dur_sec * 0.3);
    double phase = 0.0;

    for (size_t i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / sample_rate;
        const double u = static_cast<double>(i) / static_cast<double>(count);
        const double freq = freq_start + (freq_end - freq_start) * u;
        phase += kTwoPi * freq / sample_rate;

        double env = std::exp(-t * decay_rate);
        if (t < attack_sec) env *= (t / attack_sec);
        const double rem = dur_sec - t;
        if (rem < release_sec) env *= std::max(0.0, rem / release_sec);

        // Soft clipped sine + gentle 3rd harmonic (warm triangle character).
        const double s = std::sin(phase) - 0.12 * std::sin(3.0 * phase);
        mix[start_idx + i] += amp * env * s;
    }
}

std::vector<int16_t> finalize_pcm(const std::vector<double>& mix) {
    std::vector<int16_t> out(mix.size());
    for (size_t i = 0; i < mix.size(); ++i) {
        // Gentle soft-limiter guarantees zero harsh clipping even if notes overlap.
        const double v = std::tanh(mix[i]);
        const double scaled = std::clamp(v * 30000.0, -32767.0, 32767.0);
        out[i] = static_cast<int16_t>(std::lround(scaled));
    }
    return out;
}

}  // namespace

std::vector<int16_t> synthesize_sfx(Sfx id, int sample_rate) {
    std::vector<double> mix;
    switch (id) {
    case Sfx::Move:
        // Tactile N64 cursor tick (Ocarina / Mario 64 menu style): quick upward marimba pip.
        add_bell_note(mix, sample_rate, 0.0, 0.062, 620.0, 784.0, 0.24, 52.0, 0.28);
        add_bell_note(mix, sample_rate, 0.0, 0.030, 1568.0, 1568.0, 0.06, 95.0, 0.10);
        break;
    case Sfx::Confirm:
        // Classic bright N64 2-note confirm chime (C6 -> E6, with gentle G5 warmth underneath).
        add_bell_note(mix, sample_rate, 0.000, 0.105, 1046.50, 1046.50, 0.28, 22.0, 0.26);
        add_bell_note(mix, sample_rate, 0.048, 0.185, 1318.51, 1318.51, 0.32, 14.5, 0.30);
        add_warm_note(mix, sample_rate, 0.048, 0.160, 659.25, 659.25, 0.10, 16.0);
        break;
    case Sfx::Back:
        // Soft descending 2-note N64 cancel chime (E5 -> C5).
        add_bell_note(mix, sample_rate, 0.000, 0.090, 659.25, 640.00, 0.24, 24.0, 0.18);
        add_bell_note(mix, sample_rate, 0.046, 0.155, 523.25, 512.00, 0.24, 17.0, 0.14);
        break;
    case Sfx::Toggle:
        // Crisp C-button / option-switch pip (A5 -> B5 quick sparkle).
        add_bell_note(mix, sample_rate, 0.000, 0.055, 880.00, 987.77, 0.24, 42.0, 0.30);
        add_bell_note(mix, sample_rate, 0.022, 0.075, 1174.66, 1174.66, 0.15, 32.0, 0.20);
        break;
    case Sfx::Launch:
        // Iconic N64 "Start Game!" ascending bell arpeggio (C5 -> E5 -> G5 -> C6).
        add_bell_note(mix, sample_rate, 0.000, 0.160, 523.25, 523.25, 0.24, 15.0, 0.24);
        add_bell_note(mix, sample_rate, 0.052, 0.170, 659.25, 659.25, 0.26, 14.0, 0.26);
        add_bell_note(mix, sample_rate, 0.104, 0.190, 783.99, 783.99, 0.28, 12.5, 0.28);
        add_bell_note(mix, sample_rate, 0.156, 0.340, 1046.50, 1046.50, 0.34, 8.2, 0.34);
        add_warm_note(mix, sample_rate, 0.156, 0.320, 523.25, 523.25, 0.14, 9.0);
        break;
    case Sfx::Intro:
        // Warm, atmospheric N64-era boot chime as the 3D N fades in from black.
        add_warm_note(mix, sample_rate, 0.000, 0.950, 261.63, 261.63, 0.14, 3.2);
        add_bell_note(mix, sample_rate, 0.020, 0.880, 523.25, 523.25, 0.18, 3.6, 0.22);
        add_bell_note(mix, sample_rate, 0.090, 0.850, 659.25, 659.25, 0.16, 3.8, 0.24);
        add_bell_note(mix, sample_rate, 0.160, 0.920, 783.99, 783.99, 0.18, 3.5, 0.26);
        add_bell_note(mix, sample_rate, 0.240, 0.960, 1046.50, 1046.50, 0.14, 3.3, 0.30);
        break;
    case Sfx::Error:
        // Gentle low double-bump (never harsh).
        add_warm_note(mix, sample_rate, 0.000, 0.075, 220.0, 196.0, 0.25, 28.0);
        add_warm_note(mix, sample_rate, 0.068, 0.115, 174.6, 155.0, 0.25, 22.0);
        break;
    case Sfx::Count:
        break;
    }
    return finalize_pcm(mix);
}

#ifndef G64_SHELL_NO_AUDIO
struct SoundEffects::Impl {
    static constexpr size_t kVoiceCount = 6;
    IXAudio2* engine = nullptr;
    IXAudio2MasteringVoice* mastering = nullptr;
    std::array<IXAudio2SourceVoice*, kVoiceCount> voices{};
    size_t next_voice = 0;

    bool init() {
        if (FAILED(XAudio2Create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !engine) {
            shutdown();
            return false;
        }
        // 7-parameter CreateMasteringVoice matching uwp/audio/g64_xaudio2.cpp (Xbox UWP SDK).
        if (FAILED(engine->CreateMasteringVoice(&mastering, 1, static_cast<UINT32>(kSampleRate), 0, nullptr, nullptr,
                                                AudioCategory_GameEffects)) ||
            !mastering) {
            shutdown();
            return false;
        }
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 1;
        fmt.nSamplesPerSec = static_cast<DWORD>(kSampleRate);
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 2;
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        fmt.cbSize = 0;
        for (size_t i = 0; i < kVoiceCount; ++i) {
            if (FAILED(engine->CreateSourceVoice(&voices[i], &fmt)) || !voices[i]) {
                shutdown();
                return false;
            }
            voices[i]->SetVolume(0.75f);
        }
        return true;
    }

    void stop_all() {
        for (IXAudio2SourceVoice* v : voices) {
            if (v) {
                v->Stop(0);
                v->FlushSourceBuffers();
            }
        }
    }

    void shutdown() {
        for (IXAudio2SourceVoice*& v : voices) {
            if (v) {
                v->Stop(0);
                v->FlushSourceBuffers();
                v->DestroyVoice();
                v = nullptr;
            }
        }
        if (mastering) {
            mastering->DestroyVoice();
            mastering = nullptr;
        }
        if (engine) {
            engine->Release();
            engine = nullptr;
        }
    }

    void play(const std::vector<int16_t>& pcm, float volume) {
        if (!engine || pcm.empty()) return;
        size_t chosen = kVoiceCount;
        for (size_t i = 0; i < kVoiceCount; ++i) {
            const size_t idx = (next_voice + i) % kVoiceCount;
            if (!voices[idx]) continue;
            XAUDIO2_VOICE_STATE st{};
            voices[idx]->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (st.BuffersQueued == 0) {
                chosen = idx;
                break;
            }
        }
        if (chosen == kVoiceCount) {
            chosen = next_voice;
            if (!voices[chosen]) return;
            voices[chosen]->Stop(0);
            voices[chosen]->FlushSourceBuffers();
        }
        next_voice = (chosen + 1) % kVoiceCount;

        IXAudio2SourceVoice* v = voices[chosen];
        v->SetVolume(volume);
        XAUDIO2_BUFFER xbuf{};
        xbuf.Flags = XAUDIO2_END_OF_STREAM;
        xbuf.AudioBytes = static_cast<UINT32>(pcm.size() * sizeof(int16_t));
        xbuf.pAudioData = reinterpret_cast<const BYTE*>(pcm.data());
        if (SUCCEEDED(v->SubmitSourceBuffer(&xbuf))) {
            v->Start(0);
        }
    }
};
#else
struct SoundEffects::Impl {
    bool init() { return false; }
    void stop_all() {}
    void shutdown() {}
    void play(const std::vector<int16_t>&, float) {}
};
#endif

SoundEffects::SoundEffects(bool enabled) : enabled_(enabled) {
    for (size_t i = 0; i < static_cast<size_t>(Sfx::Count); ++i) {
        clips_[i] = synthesize_sfx(static_cast<Sfx>(i), kSampleRate);
    }
    impl_ = new Impl();
    if (!impl_->init()) {
        delete impl_;
        impl_ = nullptr;
    }
}

SoundEffects::~SoundEffects() {
    if (impl_) {
        impl_->shutdown();
        delete impl_;
        impl_ = nullptr;
    }
}

void SoundEffects::set_enabled(bool enabled) {
    enabled_ = enabled;
    if (!enabled_ && impl_) impl_->stop_all();
}

void SoundEffects::stop_all() {
    if (impl_) impl_->stop_all();
}

void SoundEffects::play(Sfx id) {
    if (!enabled_ || !impl_) return;
    const size_t idx = static_cast<size_t>(id);
    if (idx >= clips_.size()) return;
    const float vol = (id == Sfx::Move) ? 0.65f : (id == Sfx::Intro ? 0.72f : 0.80f);
    impl_->play(clips_[idx], vol);
}

}  // namespace g64shell
