#pragma once
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <cstdio>

// [Debug] PerfLog: the 10 s window and its two log lines ("perf" and "perf_state"), without Windows (tests/perf_report.cpp).
// Times are performance counter ticks; hz is the counter frequency. Ported from Battle Buddy's perf.h.
namespace perf {
constexpr double windowSeconds = 10;
constexpr unsigned longFrameMs = 25;

struct Part {
    int64_t total = 0, worst = 0;
    uint32_t calls = 0;
    void add(int64_t t) {
        total += t;
        ++calls;
        if (t > worst) worst = t;
    }
};

// Gaps between frames (one tick a frame); due() once windowSeconds have passed since the window started.
struct Frames {
    int64_t start = 0, last = 0, worstGap = 0;
    uint32_t frames = 0, longFrames = 0;
    void tick(int64_t now, int64_t hz) {
        if (last) {
            const int64_t gap = now - last;
            ++frames;
            longFrames += gap * 1000 > int64_t(longFrameMs) * hz;
            if (gap > worstGap) worstGap = gap;
        }
        last = now;
        if (!start) start = now;
    }
    double seconds(int64_t now, int64_t hz) const { return start && hz ? double(now - start) / double(hz) : 0; }
    bool due(int64_t now, int64_t hz) const { return seconds(now, hz) >= windowSeconds; }
};

// What the mod was doing in each frame of the window.
struct StateSample {
    bool frozen, hudHidden, selfHidden, partnerHidden, weaponsHidden, poseActive, portrait, panelOpen;
    unsigned view; // photo::View: 0 game camera, 1 free, 2 fixed
};
struct StateCounts {
    uint32_t frames = 0, frozen = 0, hudHidden = 0, selfHidden = 0, partnerHidden = 0, weaponsHidden = 0, poseActive = 0,
             portrait = 0, panelOpen = 0;
    uint32_t view[3]{};
    void add(const StateSample &s) {
        ++frames;
        frozen += s.frozen;
        hudHidden += s.hudHidden;
        selfHidden += s.selfHidden;
        partnerHidden += s.partnerHidden;
        weaponsHidden += s.weaponsHidden;
        poseActive += s.poseActive;
        portrait += s.portrait;
        panelOpen += s.panelOpen;
        if (s.view < 3) ++view[s.view];
    }
};

struct NamedPart {
    const char *name;
    const Part *part;
};

// Appends to a fixed buffer; a full buffer keeps what fit (always terminated).
struct Line {
    char *out;
    size_t size, at = 0;
    Line(char *buffer, size_t bytes) : out(buffer), size(bytes) {
        if (size) out[0] = 0;
    }
    template <typename... A> void add(const char *format, A... args) {
        if (!size || at + 1 >= size) return;
        int n;
        if constexpr (sizeof...(A) == 0) n = snprintf(out + at, size - at, "%s", format);
        else n = snprintf(out + at, size - at, format, args...);
        if (n < 0) return;
        at = at + size_t(n) < size ? at + size_t(n) : size - 1;
    }
};

inline double ms(int64_t ticks, int64_t hz) { return hz ? 1000.0 * double(ticks) / double(hz) : 0; }

inline void add_part(Line &line, const char *name, const Part &p, double span, int64_t hz) {
    line.add(" %s=%.2fms/s(%u/s,max %.2fms)", name, ms(p.total, hz) / span, unsigned(p.calls / span + .5), ms(p.worst, hz));
}

// perf <span>s fps= long>25ms= worst= mod= readable= fails= <parts> [native=] hooks: <costliest hooks by self time>
// mod is the sum of the parts and hooks (each a self time, nothing counted twice); native is the game's own functions
// that the timed hooks call, shown apart.
inline size_t format_perf(char *out, size_t size, const Frames &f, int64_t now, int64_t hz, const NamedPart *parts,
                          size_t partCount, const NamedPart &native, const NamedPart *hooks, size_t hookCount, unsigned topHooks,
                          uint32_t reads, uint32_t fails) {
    Line line(out, size);
    double span = f.seconds(now, hz);
    if (span <= 0) span = 1;
    int64_t mod = 0;
    for (size_t i = 0; i < partCount; ++i) mod += parts[i].part->total;
    for (size_t i = 0; i < hookCount; ++i) mod += hooks[i].part->total;
    line.add("perf %.0fs fps=%.1f long>%ums=%u worst=%.1fms mod=%.2fms/s readable=%u/s fails=%u/s", span, f.frames / span,
             longFrameMs, f.longFrames, ms(f.worstGap, hz), ms(mod, hz) / span, unsigned(reads / span + .5),
             unsigned(fails / span + .5));
    for (size_t i = 0; i < partCount; ++i)
        if (parts[i].part->calls) add_part(line, parts[i].name, *parts[i].part, span, hz);
    add_part(line, native.name, *native.part, span, hz);
    bool shown[64]{};
    for (unsigned top = 0; top < topHooks; ++top) {
        size_t best = hookCount;
        for (size_t i = 0; i < hookCount && i < 64; ++i)
            if (!shown[i] && hooks[i].part->calls && (best == hookCount || hooks[i].part->total > hooks[best].part->total))
                best = i;
        if (best == hookCount) break;
        shown[best] = true;
        line.add(" %s%s=%.2fms/s(%u/s,max %.2fms)", top ? "" : "hooks: ", hooks[best].name, ms(hooks[best].part->total, hz) / span,
                 unsigned(hooks[best].part->calls / span + .5), ms(hooks[best].part->worst, hz));
    }
    return line.at;
}

// readable() calls by call site ([Debug] PerfLog): the return address minus the module base, counted in a fixed
// open-addressed table (a compare-and-swap claims a slot; a full probe run counts as "other"). Counts are relaxed
// load/store pairs, not locked increments: threads may lose an increment, fine for a diagnostic and much cheaper.
template <unsigned N> struct CallerCounts {
    static_assert(N && (N & (N - 1)) == 0, "a power of two");
    static constexpr unsigned probes = 16;
    std::atomic<uint32_t> keys[N]{};
    std::atomic<uint32_t> counts[N]{};
    std::atomic<uint32_t> other{};

    static void bump(std::atomic<uint32_t> &c) { c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
    void add(uint32_t key) {
        if (!key) key = 1; // 0 marks a free slot
        const uint32_t start = (key * 2654435761u) >> 8;
        for (unsigned probe = 0; probe < probes; ++probe) {
            const unsigned i = (start + probe) & (N - 1);
            uint32_t seen = keys[i].load(std::memory_order_relaxed);
            // A failed claim leaves the key another thread stored in seen.
            if (!seen && keys[i].compare_exchange_strong(seen, key, std::memory_order_relaxed)) seen = key;
            if (seen == key) return bump(counts[i]);
        }
        bump(other);
    }
    struct Top {
        uint32_t key, count;
    };
    // The largest counts, largest first; returns how many were written.
    unsigned top(Top *out, unsigned max) const {
        unsigned n = 0;
        for (unsigned i = 0; i < N; ++i) {
            const uint32_t key = keys[i].load(std::memory_order_relaxed), count = counts[i].load(std::memory_order_relaxed);
            if (!key || !count) continue;
            unsigned at = n < max ? n++ : max;
            if (at == max) {
                if (!max || out[max - 1].count >= count) continue;
                at = max - 1;
            }
            while (at && out[at - 1].count < count) {
                out[at] = out[at - 1];
                --at;
            }
            out[at] = {key, count};
        }
        return n;
    }
    void reset() {
        for (unsigned i = 0; i < N; ++i) {
            counts[i].store(0, std::memory_order_relaxed);
            keys[i].store(0, std::memory_order_relaxed);
        }
        other.store(0, std::memory_order_relaxed);
    }
};

// " callers:+off=N/s,+off=N/s,... other=N/s" (offsets in hex), nothing when no call was counted.
template <unsigned N>
inline size_t format_callers(char *out, size_t size, const CallerCounts<N> &callers, unsigned topCount, double span) {
    Line line(out, size);
    if (span <= 0) span = 1;
    typename CallerCounts<N>::Top top[16];
    const unsigned n = callers.top(top, topCount < 16 ? topCount : 16);
    for (unsigned i = 0; i < n; ++i)
        line.add("%s+%x=%u/s", i ? "," : " callers:", unsigned(top[i].key), unsigned(top[i].count / span + .5));
    const uint32_t other = callers.other.load(std::memory_order_relaxed);
    if (other) line.add(" other=%u/s", unsigned(other / span + .5));
    return line.at;
}

// " label:name=N/s name=N/s" for the counters that moved, nothing when none did.
struct NamedCount {
    const char *name;
    uint32_t count;
};
inline size_t format_rates(char *out, size_t size, const char *label, const NamedCount *counts, size_t n, double span) {
    Line line(out, size);
    if (span <= 0) span = 1;
    bool first = true;
    for (size_t i = 0; i < n; ++i) {
        if (!counts[i].count) continue;
        if (first) line.add(" %s:", label);
        line.add("%s%s=%u/s", first ? "" : " ", counts[i].name, unsigned(counts[i].count / span + .5));
        first = false;
    }
    return line.at;
}

inline unsigned percent(uint32_t count, uint32_t frames) {
    if (!frames) return 0;
    const uint32_t clamped = count < frames ? count : frames; // counters are racy across threads
    return unsigned((clamped * 100ull + frames / 2) / frames);
}

// perf_state <span>s frames= freeze= hud_off= self_off= partner_off= weapons_off= pose= portrait= panel= view=
// Each value is the share of the window's frames; view lists the camera modes that were used.
inline size_t format_state(char *out, size_t size, const StateCounts &s, double span) {
    Line line(out, size);
    line.add("perf_state %.0fs frames=%u", span, s.frames);
    const struct { const char *name; uint32_t count; } flags[] = {
        {"freeze", s.frozen},         {"hud_off", s.hudHidden},   {"self_off", s.selfHidden},
        {"partner_off", s.partnerHidden}, {"weapons_off", s.weaponsHidden}, {"pose", s.poseActive},
        {"portrait", s.portrait},     {"panel", s.panelOpen}};
    for (const auto &flag : flags) line.add(" %s=%u%%", flag.name, percent(flag.count, s.frames));
    static constexpr const char *views[] = {"game", "free", "fixed"};
    line.add(" view=");
    bool first = true;
    for (unsigned v = 0; v < 3; ++v) {
        if (!s.view[v]) continue;
        line.add("%s%s:%u%%", first ? "" : ",", views[v], percent(s.view[v], s.frames));
        first = false;
    }
    if (first) line.add("none");
    return line.at;
}
}
