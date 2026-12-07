#include "../src/perf_report.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace perf;
    constexpr int64_t hz = 1000000; // microsecond ticks
    Frames f;
    int64_t t = 5000000;
    f.tick(t, hz);
    check(f.frames == 0 && f.start == t, "the first frame only starts the window");
    for (int i = 0; i < 999; ++i) f.tick(t += 9000, hz); // 9 ms frames
    f.tick(t += 30000, hz);                                // one 30 ms frame
    check(f.frames == 1000 && f.longFrames == 1, "frames over 25 ms are counted");
    check(f.worstGap == 30000, "the worst gap is kept");
    check(!f.due(t, hz), "the window is not due before 10 s");
    f.tick(t += 0, hz);
    const int64_t end = 5000000 + 10 * hz;
    check(f.due(end, hz), "the window is due at 10 s");

    Part render, lights, native, idle;
    render.add(2000);
    render.add(8000);
    lights.add(500);
    native.add(40000);
    Part hookA, hookB, hookC;
    hookA.add(100);
    hookB.add(3000);
    const NamedPart parts[] = {{"render_units", &render}, {"lights_base", &lights}, {"pose", &idle}};
    const NamedPart hooks[] = {{"camera_update", &hookA}, {"layout_draw", &hookB}, {"pad_update", &hookC}};
    char line[1024];
    const size_t n = format_perf(line, sizeof line, f, end, hz, parts, 3, {"native", &native}, hooks, 3, 5, 12345, 20);
    std::puts(line);
    check(n == strlen(line), "the length returned matches the line");
    const char head[] = "perf 10s fps=100.1 long>25ms=1 worst=30.0ms mod=1.36ms/s readable=1235/s fails=2/s";
    check(!strncmp(line, head, sizeof head - 1),
          "the head has fps, long frames, worst gap, mod total and readable rates");
    check(strstr(line, " render_units=1.00ms/s(0/s,max 8.00ms)") != nullptr, "a part shows ms/s, calls/s and its max");
    check(strstr(line, " pose=") == nullptr, "a part that never ran is left out");
    check(strstr(line, " native=4.00ms/s") != nullptr, "native is shown apart from mod");
    const char *b = strstr(line, "hooks: layout_draw="), *a = strstr(line, " camera_update=");
    check(b && a && b < a, "the hooks are listed costliest first");
    check(strstr(line, "pad_update") == nullptr, "a hook that never ran is left out");
    check(hookB.calls == 1 && render.calls == 2, "formatting leaves the counters unchanged");

    char tiny[40];
    const size_t cut = format_perf(tiny, sizeof tiny, f, end, hz, parts, 3, {"native", &native}, hooks, 3, 5, 0, 0);
    check(cut == sizeof tiny - 1 && strlen(tiny) == sizeof tiny - 1, "a short buffer keeps what fits, terminated");

    StateCounts s;
    for (int i = 0; i < 100; ++i)
        s.add({true, i < 50, false, i < 25, i % 4 == 0, true, i < 10, false, unsigned(i < 80 ? 1 : 2)});
    s.weaponsHidden = 500; // a racy counter above the frame count
    char state[512];
    format_state(state, sizeof state, s, 10);
    std::puts(state);
    check(!strcmp(state, "perf_state 10s frames=100 freeze=100% hud_off=50% self_off=0% partner_off=25% weapons_off=100% "
                         "pose=100% portrait=10% panel=0% view=free:80%,fixed:20%"),
          "the state line shows each mode's share of frames and the camera modes used");
    StateCounts empty;
    format_state(state, sizeof state, empty, 10);
    check(strstr(state, "frames=0 freeze=0%") && strstr(state, "view=none"), "an empty window prints zeros");
    static CallerCounts<64> callers; // static: the atomics start at zero
    for (int i = 0; i < 300; ++i) callers.add(0x1a2b0);
    for (int i = 0; i < 100; ++i) callers.add(0x400);
    for (int i = 0; i < 200; ++i) callers.add(0x9f0);
    callers.add(0);
    CallerCounts<64>::Top top[4];
    const unsigned topCount = callers.top(top, 4);
    check(topCount == 4 && top[0].key == 0x1a2b0 && top[0].count == 300 && top[1].key == 0x9f0 && top[2].key == 0x400,
          "the call sites are listed by count, largest first");
    check(top[3].key == 1 && top[3].count == 1, "a zero key is kept apart from the free slots");
    CallerCounts<64>::Top two[2];
    check(callers.top(two, 2) == 2 && two[0].count == 300 && two[1].count == 200, "a short list keeps the largest");
    char sites[256];
    format_callers(sites, sizeof sites, callers, 3, 10);
    std::puts(sites);
    check(!strcmp(sites, " callers:+1a2b0=30/s,+9f0=20/s,+400=10/s"), "the callers print as hex offsets with rates");
    static CallerCounts<16> small;
    for (uint32_t key = 1; key <= 40; ++key) small.add(key * 0x40);
    CallerCounts<16>::Top all[16];
    const unsigned stored = small.top(all, 16);
    check(stored == 16 && small.other.load() == 24, "a full table counts the rest as other");
    format_callers(sites, sizeof sites, small, 1, 1);
    check(strstr(sites, " other=24/s") != nullptr, "other is printed after the callers");
    callers.reset();
    check(callers.top(top, 4) == 0 && format_callers(sites, sizeof sites, callers, 8, 10) == 0, "reset empties the table");

    const NamedCount rates[] = {{"snap", 200}, {"stale", 0}, {"lit", 50}};
    char rateLine[128];
    format_rates(rateLine, sizeof rateLine, "portrait", rates, 3, 10);
    check(!strcmp(rateLine, " portrait:snap=20/s lit=5/s"), "rates skip zero counters under one label");
    const NamedCount none[] = {{"snap", 0}};
    check(format_rates(rateLine, sizeof rateLine, "portrait", none, 1, 10) == 0, "no moving counter prints nothing");
    return 0;
}
