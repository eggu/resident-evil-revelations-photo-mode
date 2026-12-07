#pragma once
#include <windows.h>
#include "perf_report.h"

// [Debug] PerfLog=1: one "perf" and one "perf_state" line in the log every 10 s with the time the mod spends in each part
// (ported from Battle Buddy). Off, a timed block costs one flag test and nothing is counted. Shared by every source file
// (inline variables). Plain counters: threads may race on a sum, fine for a diagnostic.
namespace perf {
inline bool enabled; // read once at startup, before the hooks are installed

// Self times: a part nested in another (on the same thread) is not counted twice.
struct Parts {
    Part renderUnits, lightsBase, lightsBio, pose, frame, beforePresent, capture, grade, lens, present, panelDraw;
    Part native; // the game's own functions that the timed hooks call (not the mod's cost)
};
inline Parts parts;
struct Counters {
    uint32_t reads = 0, fails = 0; // readable() calls and false results
    uint32_t imageSkips = 0;       // game-image addresses answered without a call (image_readable)
};
inline Counters counters;
inline CallerCounts<512> readableCallers; // readable() calls by call site, reset with each window
inline uintptr_t moduleBase;              // this ASI's base: the call sites are offsets from it
inline Frames frames;
inline StateCounts states;

// Self time of the other hooks, by name (PERF_HOOK at a detour's entry).
struct Hook {
    const char *name;
    Part part;
};
constexpr LONG maxHooks = 32;
inline Hook hooks[maxHooks];
inline LONG hookCount;
inline Part spareHook;
inline Part &hook_part(const char *name) {
    const LONG i = InterlockedIncrement(&hookCount) - 1;
    if (i >= maxHooks) return spareHook;
    hooks[i].name = name;
    return hooks[i].part;
}

// A call that left at its idle check: counted, not timed (two counter reads would cost more than the call).
inline void count_call(Part &p) {
    if (enabled) ++p.calls;
}

inline int64_t now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
inline int64_t hz() {
    static const int64_t frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    return frequency;
}

// Adds a block's own time to one part: time in a SelfScope nested inside (on this thread) goes to that one instead.
struct SelfScope;
inline thread_local SelfScope *top;
struct SelfScope {
    Part *part;
    SelfScope *parent = nullptr;
    int64_t begin = 0, inner = 0;
    explicit SelfScope(Part &p) : part(enabled ? &p : nullptr) {
        if (!part) return;
        parent = top;
        top = this;
        begin = now();
    }
    ~SelfScope() {
        if (!part) return;
        const int64_t t = now() - begin;
        part->add(t - inner);
        top = parent;
        if (parent) parent->inner += t;
    }
    SelfScope(const SelfScope &) = delete;
    SelfScope &operator=(const SelfScope &) = delete;
};

}

// A call into the game from a timed hook, counted as the game's (native) part. A macro, not a template: the call keeps
// the original pointer's calling convention (thiscall, stdcall) exactly as written.
#define PERF_NATIVE(...)                                                                                                        \
    [&] {                                                                                                                       \
        perf::SelfScope perfNative(perf::parts.native);                                                                       \
        return __VA_ARGS__;                                                                                                        \
    }()

#define PERF_SCOPE(part) perf::SelfScope perfScope(part)
// A hook with an idle exit: PERF_HOOK_PART names its part, PERF_IDLE counts an idle call, PERF_HOOK_SCOPE times the rest.
#define PERF_HOOK_PART(name) static perf::Part &perfHookPart = perf::hook_part(name)
#define PERF_IDLE() perf::count_call(perfHookPart)
#define PERF_HOOK_SCOPE() perf::SelfScope perfHookScope(perfHookPart)
#define PERF_HOOK(name)                                                                                                         \
    static perf::Part &perfHookPart = perf::hook_part(name);                                                                  \
    perf::SelfScope perfHookScope(perfHookPart)
