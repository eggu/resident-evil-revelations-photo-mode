#include "../src/filter_rules.h"
#include <cstdio>
#include <cstdlib>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    check(adapt_luminance(.2f, .8f, .05f, .5f, .01f, 2) > .2f && adapt_luminance(.8f, .2f, .05f, .5f, .01f, 2) < .8f,
          "native adaptation moves toward the metered target");
    const auto held = heldExposure;
    check(adapt_luminance(.2f, .9f, held.bright, held.dark, .01f, 2) == .2f &&
          adapt_luminance(.7f, .1f, held.bright, held.dark, .01f, 2) == .7f,
          "zero sensitivities hold the reference exposure for every tile");
    check(adapt_luminance(5, 5, 1, 1, .01f, 2) == 2, "the luminance clamp still applies");
    check(bloomDisabled.r == 0 && bloomDisabled.g == 0 && bloomDisabled.b == 0, "bloom off zeroes the bloom color constant");
    const BloomValues engine{.576f, .872f, .983f, 10, 1};
    const auto same = [](const BloomValues &a, const BloomValues &b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.spread == b.spread && a.threshold == b.threshold;
    };
    BloomUser user{false, 2, 2, 2, 1};
    check(same(bloom_target(engine, user, false), engine), "with the effect off the engine values are written back");
    auto locked = bloom_target(engine, user, true);
    check(locked.r == 0 && locked.g == 0 && locked.b == 0 && locked.spread == 10 && locked.threshold == 1,
          "the tile lock zeroes only the colour");
    user = {true, 1, 1, 1, 0};
    check(same(bloom_target(engine, user, false), engine), "neutral multipliers keep the engine look");
    user = {true, 2, 2, .5f, 0};
    auto v = bloom_target(engine, user, false);
    check(v.r == engine.r * 2 && v.b == engine.b * 2 && v.spread == 5 && v.threshold == 2, "multipliers scale the engine values");
    locked = bloom_target(engine, user, true);
    check(locked.r == 0 && locked.spread == 5 && locked.threshold == 2,
          "under the tile lock the user's spread and threshold stay, so the layer and the tiles agree");
    check(same(bloom_target(engine, user, false), v), "releasing the lock gives the user's values, not the engine's");
    user = {true, 100, 100, 100, 5};
    v = bloom_target(engine, user, false);
    check(v.r <= maxBloomColor && v.r == engine.r * maxBloomIntensity * 1.25f && v.spread == engine.spread * maxBloomScale &&
          v.threshold == engine.threshold * maxBloomScale, "user values are clamped to the safe ranges");
    v = bloom_target({50, 50, 50, 1000, 1000}, {true, 3, 4, 4, 0}, false);
    check(v.r == maxBloomColor && v.spread == maxBloomSpread && v.threshold == maxBloomThreshold, "absolute caps bound extreme areas");
    v = bloom_target(engine, {true, 1, 1, 1, 1}, false);
    check(v.r > engine.r && v.b < engine.b && v.g == engine.g, "a warm tint raises red and lowers blue");
    check(bloom_target(engine, {true, 0, 1, 1, 0}, false).g == 0, "zero intensity removes the bloom");
    {
        const BloomUser twice{true, 2, 1, 1, 0};
        const auto written = bloom_target(engine, twice, false);
        auto current = written;
        current.threshold = 3; // the engine rewrote only the threshold
        const auto next = bloom_engine_changes(engine, written, current);
        check(next.r == engine.r && next.threshold == 3 && bloom_target(next, twice, false).r == written.r,
              "a partial engine write updates only its fields, so the user's scale never compounds");
    }
    std::puts("15 checks passed");
}
