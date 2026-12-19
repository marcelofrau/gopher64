#pragma once
#include <cstdint>
#include <windows.h>

namespace G64Video {
// Only the emulator thread publishes samples. Worker waits must not inflate frame costs.
enum Stage { Other, Commands, Scanout, Begin, End };
struct Sample {
    uint64_t waits[5] = {};
    uint64_t begin = 0, end = 0, acquire = 0, present = 0, images = 0, image_ticks = 0;
    uint64_t words = 0, single = 0, reused = 0;
    uint64_t context = 0, recycle = 0, input = 0;
    uint64_t pools = 0, views = 0, images_freed = 0, memory = 0;
    uint64_t cmd_submit = 0, cmd_submissions = 0;
    uint64_t command_pools = 0, query_pools = 0, indirect = 0;
};
inline thread_local Sample current;
inline thread_local Stage stage = Other;
inline thread_local int present_mode = -1;

inline uint64_t ticks() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return uint64_t(value.QuadPart);
}

struct StageInterval {
    uint64_t &total;
    uint64_t start;
    explicit StageInterval(uint64_t &counter, Stage expected = Begin)
        : total(counter), start(stage == expected ? ticks() : 0) {}
    void finish() {
        if (start) total += ticks() - start;
        start = 0;
    }
    ~StageInterval() { finish(); }
};
using BeginInterval = StageInterval;

struct Scope {
    Stage previous = stage;
    explicit Scope(Stage next) { stage = next; }
    ~Scope() { stage = previous; }
};
} // namespace G64Video
