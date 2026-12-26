#pragma once
// Port-owned (P5 shell): lightweight N64-inspired procedural menu sound effects over XAudio2.
// Pre-synthesizes short 16-bit PCM clips once at startup (no audio asset files, no WASAPI
// deadlock on Xbox UWP, no worker threads or callbacks).

#include <array>
#include <cstdint>
#include <vector>

namespace g64shell {

enum class Sfx : size_t {
    Move = 0,     // D-pad / stick focus movement (crisp woody/bell cursor blip)
    Confirm = 1,  // A button confirm / open page (bright N64 2-note chime)
    Back = 2,     // B button back / cancel (soft descending 2-note chime)
    Toggle = 3,   // Left/Right option change or tab switch (snappy C-button pip)
    Launch = 4,   // Launching or resuming a game (classic N64 4-note sparkle arpeggio)
    Intro = 5,    // Boot splash 3D "N" fade-in chord (warm atmospheric chime)
    Error = 6,    // Disabled / invalid action (gentle low double-thud)
    Count = 7
};

// Pure PCM generator (mono 16-bit signed PCM at `sample_rate` Hz). Exposed for unit tests.
std::vector<int16_t> synthesize_sfx(Sfx id, int sample_rate = 44100);

class SoundEffects {
public:
    explicit SoundEffects(bool enabled = true);
    ~SoundEffects();
    SoundEffects(const SoundEffects&) = delete;
    SoundEffects& operator=(const SoundEffects&) = delete;

    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }
    void play(Sfx id);
    void stop_all();

private:
    struct Impl;
    Impl* impl_ = nullptr;
    bool enabled_ = true;
    std::array<std::vector<int16_t>, static_cast<size_t>(Sfx::Count)> clips_;
};

}  // namespace g64shell
