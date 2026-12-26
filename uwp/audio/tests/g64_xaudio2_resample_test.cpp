#include "../g64_xaudio2.cpp"
#include <cassert>
#include <cmath>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

extern "C" void gopher64_uwp_log_native(const char *) {}

int main() {
    G64Audio audio;
    audio.output_freq = 33600;
    audio.ring.assign(kRingCap, 0);
    std::vector<int16_t> input(4096);
    for (size_t i = 0; i < input.size() / 2; ++i) {
        input[i * 2] = static_cast<int16_t>(i * 10);
        input[i * 2 + 1] = static_cast<int16_t>(-static_cast<int>(i * 10));
    }
    std::vector<int16_t> output(1024);
    ring_push(&audio, input.data(), input.size());
    assert(g64_audio_set_format(&audio, 32000, 2) == 1);
    assert(audio.resample_locked(output.data(), 512) == 512);
    assert(output[2] == 9 && output[3] == -9);
    assert(output[1022] == 4866 && output[1023] == -4866);
    assert(audio.ring_count == (2048 - 487) * 2);
    assert(g64_audio_set_format(&audio, 0, 2) == 0 && audio.freq == 32000);
    assert(g64_audio_set_format(&audio, 48000, 1) == 0 && audio.freq == 32000);

    audio.ring_head = audio.ring_tail = audio.ring_count = 0;
    audio.resample_pos = 0;
    ring_push(&audio, input.data(), input.size());
    assert(g64_audio_set_format(&audio, 48000, 2) == 1);
    assert(audio.resample_locked(output.data(), 512) == 512);
    assert(output[2] == 14 && output[3] == -14);
    assert(audio.ring_count == (2048 - 731) * 2);

    audio.ring_head = audio.ring_tail = audio.ring_count = 0;
    audio.resample_pos = 0;
    assert(audio.resample_locked(output.data(), 512) == 0);
    assert(audio.underrun_frames == 512 && output[0] > 0 && output[1] < 0);
    assert(audio.last_l == 0 && output[126] == 0 && output.back() == 0);

    audio.underrun_frames = 0;
    audio.resample_pos = 0;
    audio.freq_ratio = 1.005f;
    assert(g64_audio_set_format(&audio, 33600, 2) == 1);
    ring_push(&audio, input.data(), input.size());
    assert(audio.resample_locked(output.data(), 512) == 512);
    assert(audio.ring_count == (2048 - 514) * 2);

    G64Audio full;
    full.ring.assign(kRingCap, 0);
    for (size_t i = 0; i < kRingCap / input.size(); ++i)
        ring_push(&full, input.data(), input.size());
    ring_push(&full, input.data(), 4);
    assert(full.overflow_samples == 4 && full.ring_count == kRingCap);

    G64Audio exact;
    exact.ring.assign(kRingCap, 0);
    exact.freq = 22047;
    exact.output_freq = 33600;
    exact.freq_ratio = 1.0003f;
    assert(g64_audio_available(&exact) == 0);
    ring_push(&exact, input.data(), 336 * 2);
    assert(exact.resample_locked(output.data(), 512) == 512);
    assert(!exact.underrun_frames && g64_audio_queued(&exact) == 0);
    // queue_audio pads a 336-frame DMA to two VIs when available is zero.
    std::printf("Full refill, underrun=0; D-35 available=%d, padding=%d frames\n",
                g64_audio_queued(&exact), int(2 * 0.01672 * exact.freq) - 336);
    assert(g64_audio_available(&exact) == 2048 && exact.exact_drains == 1);
    ring_push(&exact, input.data(), 336 * 2);
    assert(exact.resample_locked(output.data(), 512) == 512);
    assert(!exact.underrun_frames && exact.exact_drains == 2);
    assert(exact.resample_locked(output.data(), 512) == 0);
    assert(!g64_audio_available(&exact) && exact.underrun_frames == 512);
    ring_push(&exact, input.data(), 336 * 2);
    g64_audio_clear(&exact);
    assert(!g64_audio_available(&exact) && exact.cleared_frames == 336);

    for (size_t gap : {0u, 1u, 32u, 64u, 96u, 128u, 129u, 512u}) {
        G64Audio stream;
        stream.ring.assign(kRingCap, 0);
        for (size_t f = 0; f < 512; ++f) {
            input[2 * f] = int16_t(1000 + (f % 32) * 500);
            input[2 * f + 1] = -input[2 * f];
        }
        ring_push(&stream, input.data(), (512 - gap) * 2);
        assert(stream.resample_locked(output.data(), 512) == 512 - gap);
        assert(stream.underrun_frames == gap && stream.exact_drains == (gap == 0));
        assert(stream.concealed_frames == (gap <= 128 ? gap : 0));
        if (gap <= 128) {
            assert(g64_audio_available(&stream) && output[0] == input[0]);
            assert(output.back() == input[2 * (512 - gap) - 1]);
            if (gap % 32 == 0) assert(!std::memcmp(input.data(), output.data(), 2048));
            for (size_t f = 0; f < 512; ++f)
                assert(output[2 * f] > 0 && output[2 * f + 1] == -output[2 * f]);
        } else {
            assert(!g64_audio_available(&stream) && output.back() == 0);
        }
    }

    // Synthetic constant-rate supply, without the host's DMA jitter or recovery padding.
    for (unsigned speed : {60u, 56u, 52u, 40u}) {
        G64Audio stream;
        stream.ring.assign(kRingCap, 0);
        stream.freq = 22018;
        stream.output_freq = 33600;
        size_t sent = 0;
        for (unsigned n = 1; n <= 300; ++n) {
            const size_t target = uint64_t(n) * 512 * stream.freq * speed / (60 * stream.output_freq);
            for (size_t i = 0; i < target - sent; ++i) {
                input[2 * i] = int16_t(15000 * std::sin(0.125 * (sent + i)));
                input[2 * i + 1] = -input[2 * i];
            }
            ring_push(&stream, input.data(), (target - sent) * 2);
            sent = target;
            stream.resample_locked(output.data(), 512);
        }
        std::printf("supply=%u/60 missing=%llu concealed=%llu\n", speed, stream.underrun_frames, stream.concealed_frames);
        if (speed == 52 || speed == 56) {
            assert(stream.underrun_frames && stream.concealed_frames == stream.underrun_frames);
        } else if (speed == 40) {
            assert(stream.underrun_frames && !stream.concealed_frames);
        }
    }

    // Same supply through the stretcher, in per-field DMA blocks that arrive with jitter.
    for (double tone : {0.03, 0.125, 0.4}) {
        for (unsigned speed : {60u, 56u, 52u, 48u, 44u, 40u}) {
            G64Audio stream;
            stream.ring.assign(kRingCap, 0);
            stream.freq = 22018;
            stream.output_freq = 33600;
            size_t sent = 0, crossings = 0, voiced = 0;
            uint64_t missing = 0;
            int previous = 0, jump = 0;
            double due = 0, clock = 0;
            for (unsigned n = 0; n < 600; ++n, clock += 512.0 / 33600) {
                while (due <= clock) {
                    for (size_t i = 0; i < 367; ++i, ++sent) {
                        input[2 * i] = int16_t(12000 * std::sin(tone * sent));
                        input[2 * i + 1] = input[2 * i];
                    }
                    ring_push(&stream, input.data(), 367 * 2);
                    due += (1.0 + (sent / 367 % 3 - 1.0) * 0.1) / speed;
                }
                const uint64_t before = stream.underrun_frames;
                stream.stretch_locked(512);
                assert(stream.ring_count % 2 == 0 && stream.ring_count < kRingCap / 4);
                stream.resample_locked(output.data(), 512);
                if (n < 8) {
                    previous = output[1022];
                    continue;
                }
                missing += stream.underrun_frames - before;
                for (size_t f = 0; f < 512; ++f) {
                    assert(output[2 * f] == output[2 * f + 1]);
                    jump = (std::max)(jump, std::abs(output[2 * f] - previous));
                    crossings += (output[2 * f] >= 0) != (previous >= 0);
                    previous = output[2 * f];
                    ++voiced;
                }
            }
            const double step = double(stream.freq) / stream.output_freq;
            const double pitch = crossings / (voiced * tone * step / 3.14159265358979);
            const int smooth = int(12000 * tone * step) + 1;
            std::printf("stretch tone=%.3f supply=%u/60 missing=%llu stretched=%llu pitch=%.4f jump=%d/%d\n",
                        tone, speed, missing, stream.stretched_frames, pitch, jump, smooth);
            assert(std::abs(pitch - 1) < 0.01);
            // Slower supply may still drain now and then, where the existing fade takes over.
            if (speed >= 52) assert(!missing && jump < smooth * 3 / 2);
            else assert(missing * 100 < voiced);
        }
    }
    {
        G64Audio idle;
        idle.ring.assign(kRingCap, 0);
        idle.freq = 22018;
        idle.output_freq = 33600;
        idle.stretch_locked(512);
        assert(!idle.ring_count && !idle.stretched_frames);
        ring_push(&idle, input.data(), 700 * 2);
        idle.stretch_locked(512);
        assert(idle.ring_count == 1400 && !idle.stretched_frames);
    }
}
