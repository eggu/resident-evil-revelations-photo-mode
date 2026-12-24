#pragma once
#include <cstdint>
#include <cstring>

// The pause byte stops every unit, but not the engine clock: clouds, foliage, scrolling materials and linked lights keep
// running on it. sMain's move (first in the frame) sets +0x30, the clock, and +0x68, the frame time, which it multiplies
// by the time scale +0x74. While frozen the camera tick puts the held clock back and the scale is next to nothing.
namespace photo {
struct ClockHold {
    static constexpr unsigned clock = 0x30, delta = 0x68, scale = 0x74;
    static constexpr float heldScale = 1e-4f; // not zero: some systems divide by the frame time
    bool on = false;
    uint32_t heldClock = 0;
    float gameScale = 1;

    void hold(unsigned char *main) {
        const float now = get<float>(main, scale);
        if (!on) heldClock = get<uint32_t>(main, clock);
        if (!on || now != heldScale) set_scale(main, now, heldScale); // the game may set its own scale meanwhile
        put(main, clock, heldClock);
        on = true;
    }
    void release(unsigned char *main) {
        if (!on) return;
        on = false;
        const float now = get<float>(main, scale);
        if (now == heldScale) set_scale(main, now, gameScale);
    }

private:
    template <class T> static T get(const unsigned char *p, unsigned offset) {
        T value;
        memcpy(&value, p + offset, sizeof value);
        return value;
    }
    template <class T> static void put(unsigned char *p, unsigned offset, T value) { memcpy(p + offset, &value, sizeof value); }
    // This frame's time was already scaled by `from`.
    void set_scale(unsigned char *main, float from, float to) {
        if (to == heldScale) gameScale = from;
        // The frame time first: a release from another thread must not multiply a frame time that is already full.
        if (from > 0) put(main, delta, get<float>(main, delta) / from * to);
        put(main, scale, to);
    }
};
}
