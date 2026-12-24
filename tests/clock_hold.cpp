#include "../src/clock_hold.h"
#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    unsigned char main_[0x80] = {};
    const auto f = [&](unsigned at) { float v; memcpy(&v, main_ + at, 4); return v; };
    const auto clock = [&] { uint32_t v; memcpy(&v, main_ + 0x30, 4); return v; };
    // sMain's move: a new clock, the frame time times the scale
    const auto frame = [&](uint32_t ms) { memcpy(main_ + 0x30, &ms, 4); const float d = .5f * f(0x74); memcpy(main_ + 0x68, &d, 4); };
    const auto scale = [&](float v) { memcpy(main_ + 0x74, &v, 4); };
    photo::ClockHold h;
    scale(1);
    frame(100), h.release(main_);
    assert(f(0x74) == 1 && f(0x68) == .5f && clock() == 100); // never held: untouched
    h.hold(main_);
    assert(clock() == 100 && f(0x68) > 0 && f(0x68) < .001f); // holds in the same frame
    for (uint32_t t = 116; t < 1000; t += 16) {
        frame(t), h.hold(main_);
        assert(clock() == 100 && f(0x68) > 0 && f(0x68) < .001f);
    }
    h.release(main_);
    assert(f(0x74) == 1 && std::fabs(f(0x68) - .5f) < 1e-5f); // a jump step runs at full speed at once
    frame(1016);
    assert(clock() == 1016 && f(0x68) == .5f);
    // the game changes its slow motion during the freeze: the new scale comes back
    h.hold(main_), scale(.25f), frame(1032), h.hold(main_);
    assert(clock() == 1016 && f(0x68) < .001f);
    h.release(main_);
    assert(f(0x74) == .25f);
    h.hold(main_), scale(1), h.release(main_);
    assert(f(0x74) == 1);
    puts("clock hold checks passed");
}
