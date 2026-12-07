// Units of the running stage: characters, post filters and screen UI, for RERev Photo Mode (Steam 13298487).
//
// sUnit (*0x11e0184) keeps its units in move lines: line i starts at +0x2c + i * 0x18 (count at +0x620) and each
// unit links the next at +0x14 (0x9b3ba0, 0x9b5280). A unit's class is the DTI its vtable slot 4 returns
// (`mov eax, imm32; ret`), parents at DTI +0x10. uCoord (DTI 0x11e0668) units hang off a parent at +0x30 (joint at
// +0x34, set by vtable slot 17 = 0x4bba60) and keep their world matrix at +0xb0 (translation +0xe0). Models map a
// joint id to its index in the byte table at +0x2b8 (0xff: none) and keep 0xa0-byte joints at +0x2b4 with the world
// matrix at +0x10 (0xa41e60). uPlayer units (0x117b498) are the local player (+0xe30 == 1) and the AI partner (2).
#include "engine.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "engine_filters.h"
#include "game.h"
#include "panel.h"
#include "tracking.h"

namespace engine {
namespace {
constexpr uintptr_t kImageBegin = 0x401000, kImageEnd = 0x400000 + 0xe1a000;
constexpr uintptr_t kUnits = 0x11e0184;
constexpr uintptr_t kCoordDti = 0x11e0668, kPlayerDti = 0x117b498, kWeaponDti = 0x1173c70, kFilterDti = 0x11e162c,
                    kToneDti = 0x11e140c, kBloomDti = 0x11e150c, kDofDti = 0x11e156c, kMotionBlurDti = 0x11e15ec;
constexpr uintptr_t kGameSystem = 0x1169108, kCoopManager = 0x1169398, kCoopVtable = 0x1092d08, kRankManager = 0x116a7e4,
                    kRankRecordVtable = 0x1095120;
// Screen UI drawn through the unit render call: uGUI and its 90 subclasses, the cockpit manager, and the
// minimap and button prompts, which are plain cUnit classes (uMiniMapManager, uMapIcon, uMapModel drawn through
// uMapScreenSpace, the world map model, the key item viewer, action icons and the mouse cursor).
constexpr uintptr_t kHudDtis[] = {
    0x11e1ee0,  // uGUI
    0x11819e8,  // uCockpitManagerMain
    0x1181c78,  // uMiniMapManager
    0x1181c4c,  // uMapIcon
    0x1185494,  // uMapModel
    0x11854b4,  // uMapScreenSpace
    0x11854e0,  // uWorldMapModel
    0x1185474,  // uKeyItemScreenSpace
    0x11696a0,  // uActionIcon (2D and 3D button prompts)
    0x1169658,  // sActionCommand::uIconDrawer
    0x11e229c,  // uMouseCursor
};

template<class T> T at(const void *base, uintptr_t offset) {
    T value;
    memcpy(&value, (const BYTE *)base + offset, sizeof value);
    return value;
}
template<class T> void put(void *base, uintptr_t offset, T value) { memcpy((BYTE *)base + offset, &value, sizeof value); }
template<class T> T va(uintptr_t address) { return *(volatile T *)address; }
bool in_image(uintptr_t address) { return address >= kImageBegin && address < kImageEnd; }

uintptr_t dti_of(const void *object) {
    const uintptr_t vtable = at<uintptr_t>(object, 0);
    if (!in_image(vtable)) return 0;
    const uintptr_t getter = at<uintptr_t>((const void *)vtable, 0x10);
    if (!in_image(getter) || at<BYTE>((const void *)getter, 0) != 0xb8 || at<BYTE>((const void *)getter, 5) != 0xc3) return 0;
    return at<uintptr_t>((const void *)getter, 1);
}
bool derives(uintptr_t type, uintptr_t base) {
    for (unsigned depth = 0; in_image(type) && depth < 16; ++depth, type = at<uintptr_t>((const void *)type, 0x10))
        if (type == base) return true;
    return false;
}
bool drawn(const BYTE *unit) { // the sUnit draw pass condition (0x9b485c): state 2 with 0x4800 set
    const unsigned flags = at<unsigned>(unit, 0xc);
    return (flags & 7) == 2 && (flags & 0x4800) == 0x4800;
}

// ---- Scan (game thread) and what the render call reads (any thread) ----
std::atomic<const BYTE *> actors[2]{};
std::atomic<bool> hide[6]{}; // self, self weapon, partner, partner weapon, hud, motion blur
enum { HideSelf, HideSelfWeapon, HidePartner, HidePartnerWeapon, HideHud, HideBlur };
constexpr unsigned kMaxSkipped = 16;
std::atomic<const void *> skipped[kMaxSkipped]{};
constexpr unsigned kMaxFilters = 24;
struct Filters {
    BYTE *tone[4], *bloom[4], *dof[4], *all[kMaxFilters];
    const char *names[kMaxFilters];
    unsigned tones, blooms, dofs, count, dofDrawn;
};
// The lens preview turns the game's own DOF units on while it runs (RE5 toggle_dof_units): the draw bits this mod set
// are remembered so only those are cleared again.
constexpr unsigned kDrawBits = 0x4800;
std::atomic<bool> dofUnitsWanted{};
struct DrawnByUs { BYTE *unit; unsigned bits; };
DrawnByUs drawnByUs[4];
Filters scanned{};
SRWLOCK scanLock = SRWLOCK_INIT;

void refresh_skips();
bool listed_skip(const void *unit);

}
const char *class_name(const void *object);
namespace {
template<class Visit> void each_unit(Visit visit) {
    BYTE *units = va<BYTE *>(kUnits);
    if (!units) return;
    const unsigned lines = std::min(at<unsigned>(units, 0x620), 64u);
    for (unsigned line = 0; line < lines; ++line) {
        unsigned guard = 0;
        for (BYTE *unit = at<BYTE *>(units, 0x2c + line * 0x18); unit && guard < 20000; unit = at<BYTE *>(unit, 0x14), ++guard)
            visit(unit);
    }
}

void scan() {
    const BYTE *found[2] = {};
    Filters f{};
    each_unit([&](BYTE *unit) {
        const uintptr_t type = dti_of(unit);
        if (!type) return;
        if (derives(type, kPlayerDti)) {
            const int role = at<int>(unit, 0xe30);
            if ((role == 1 || role == 2) && !found[role - 1]) found[role - 1] = unit;
        } else if (derives(type, kFilterDti)) {
            if (f.count < kMaxFilters) f.names[f.count] = class_name(unit), f.all[f.count++] = unit;
            if (derives(type, kToneDti) && f.tones < 4) f.tone[f.tones++] = unit;
            if (derives(type, kBloomDti) && f.blooms < 4) f.bloom[f.blooms++] = unit;
            if (derives(type, kDofDti) && f.dofs < 4) {
                f.dof[f.dofs++] = unit;
                f.dofDrawn += drawn(unit) && !listed_skip(unit);
            }
        }
    });
    for (unsigned i = 0; i < 2; ++i) actors[i].store(found[i]);
    // One line whenever what the scan finds changes: tells from one session whether characters and filters are reachable.
    static unsigned last = ~0u;
    const unsigned summary = (found[0] ? 1u : 0u) | (found[1] ? 2u : 0u) | f.tones << 2 | f.blooms << 5 | f.dofs << 8 | f.count << 11;
    if (summary != last) {
        last = summary;
        char line[160];
        snprintf(line, sizeof line, "Units: self %s, partner %s, tone %u, bloom %u, DOF %u (drawn %u), filters %u",
                 found[0] ? "found" : "none", found[1] ? "found" : "none", f.tones, f.blooms, f.dofs, f.dofDrawn, f.count);
        panel::log_line(line);
    }
    AcquireSRWLockExclusive(&scanLock);
    scanned = f;
    ReleaseSRWLockExclusive(&scanLock);
}

bool listed_skip(const void *unit) {
    for (const auto &s : skipped)
        if (s.load() == unit) return true;
    return false;
}
bool listed(BYTE *const *list, unsigned count, const BYTE *unit) {
    for (unsigned i = 0; i < count; ++i)
        if (list[i] == unit) return true;
    return false;
}
}

const char *class_name(const void *object) {
    const uintptr_t type = dti_of(object);
    const uintptr_t name = type ? at<uintptr_t>((const void *)type, 4) : 0;
    return in_image(name) ? (const char *)name : "?";
}

bool skip_unit(const void *unit) {
    const uintptr_t type = dti_of(unit);
    if (!type) return false;
    if (hide[HideHud].load())
        for (uintptr_t base : kHudDtis)
            if (derives(type, base)) return true;
    if (hide[HideBlur].load() && derives(type, kMotionBlurDti)) return true;
    for (const auto &s : skipped)
        if (s.load() == unit) return true;
    // A character, or a unit attached to one (weapon, laser, flashlight model): walk the uCoord parents.
    const bool self = hide[HideSelf].load() || hide[HideSelfWeapon].load(), partner = hide[HidePartner].load() || hide[HidePartnerWeapon].load();
    if (!self && !partner) return false;
    const BYTE *a[2] = {actors[0].load(), actors[1].load()};
    if (unit == a[0]) return hide[HideSelf].load();
    if (unit == a[1]) return hide[HidePartner].load();
    if (!derives(type, kCoordDti)) return false;
    const bool weapon = derives(type, kWeaponDti);
    const BYTE *parent = (const BYTE *)unit;
    for (unsigned depth = 0; depth < 6; ++depth) {
        parent = at<const BYTE *>(parent, 0x30);
        if (!parent || !panel::memory_readable(parent, 0x38)) return false;
        for (unsigned i = 0; i < 2; ++i)
            if (parent == a[i]) return hide[(i ? HidePartner : HideSelf) + (weapon ? 1 : 0)].load();
        if (!derives(dti_of(parent), kCoordDti)) return false;
    }
    return false;
}

void set_hidden(const Hidden &h) {
    const bool values[6] = {h.self, h.selfWeapon, h.partner, h.partnerWeapon, h.hud, h.motionBlur};
    for (unsigned i = 0; i < 6; ++i) hide[i].store(values[i]);
    refresh_skips();
}
bool partner_available() { return actors[1].load() != nullptr; }

bool character_point(bool partner, bool eyes, float *out, float *facingYaw) {
    const BYTE *unit = actors[partner ? 1 : 0].load();
    // Scanned on the game thread: still the same player unit (it may have been freed with the stage since)?
    if (!unit || !panel::memory_readable(unit, 0xe34) || !derives(dti_of(unit), kPlayerDti) || at<int>(unit, 0xe30) != (partner ? 2 : 1))
        return false;
    const BYTE *map = at<const BYTE *>(unit, 0x2b8), *joints = at<const BYTE *>(unit, 0x2b4);
    if (!map || !joints || !panel::memory_readable(map, 256)) return false;
    const float ox = at<float>(unit, 0xe0), oy = at<float>(unit, 0xe4), oz = at<float>(unit, 0xe8);
    float up[256], axis[256], pos[256][3];
    int count = 0;
    for (unsigned id = 0; id < 256; ++id) {
        const unsigned index = map[id];
        if (index == 0xff) continue;
        const BYTE *joint = joints + index * 0xa0;
        if (!panel::memory_readable(joint + 0x40, 12)) continue;
        pos[count][0] = at<float>(joint, 0x40), pos[count][1] = at<float>(joint, 0x44), pos[count][2] = at<float>(joint, 0x48);
        up[count] = pos[count][1] - oy;
        axis[count] = std::hypot(pos[count][0] - ox, pos[count][2] - oz);
        if (std::isfinite(up[count]) && std::isfinite(axis[count])) ++count;
    }
    const int pick = photo::pick_track_joint(up, axis, count, eyes);
    if (pick < 0) return false;
    for (int c = 0; c < 3; ++c) out[c] = pos[pick][c];
    if (facingYaw) *facingYaw = std::atan2(at<float>(unit, 0xd0), at<float>(unit, 0xd8)); // the world matrix's Z row
    return true;
}

int current_stage(int *chapter) {
    if (chapter) *chapter = -1;
    BYTE *mode = va<BYTE *>(kGameSystem), *game = mode ? at<BYTE *>(mode, 0x24) : nullptr;
    if (!game) return -1;
    if (at<unsigned>(game, 0x20) == 1) { // Raid: sCoopManager +0xfc, from 0 (as Intel Map)
        BYTE *coop = va<BYTE *>(kCoopManager);
        if (!coop || at<uintptr_t>(coop, 0) != kCoopVtable || at<unsigned>(coop, 0xfc) > 20) return -1;
        return 1000 + int(at<unsigned>(coop, 0xfc)) + 1;
    }
    BYTE *rank = va<BYTE *>(kRankManager); // campaign: sRankManager +0x6d0 episode, +0x6d4 part, both from 1
    if (!rank || !at<BYTE *>(rank, 0x28) || at<uintptr_t>(at<BYTE *>(rank, 0x28), 0) != kRankRecordVtable) return -1;
    const int episode = int(at<unsigned>(rank, 0x6d0)), part = int(at<unsigned>(rank, 0x6d4));
    if (episode < 1 || episode > 12 || part < 1 || part > 9) return -1;
    if (chapter) *chapter = episode;
    return episode * 10 + part;
}

unsigned filter_units(FilterUnit *out, unsigned max) {
    AcquireSRWLockShared(&scanLock);
    const unsigned count = std::min(scanned.count, max);
    for (unsigned i = 0; i < count; ++i) out[i] = {scanned.all[i], scanned.names[i]};
    ReleaseSRWLockShared(&scanLock);
    return count;
}
unsigned set_native_dof_units(bool enable) {
    dofUnitsWanted.store(enable);
    AcquireSRWLockShared(&scanLock);
    const unsigned found = scanned.dofs;
    ReleaseSRWLockShared(&scanLock);
    return found;
}
bool set_unit_drawn(void *unit, bool shown) {
    for (auto &s : skipped) {
        const void *current = s.load();
        if (shown && current == unit) {
            s.store(nullptr);
            refresh_skips();
            return true;
        }
        if (!shown && current == unit) return true;
    }
    if (shown) return true;
    for (auto &s : skipped) {
        const void *expected = nullptr;
        if (s.compare_exchange_strong(expected, unit)) {
            refresh_skips();
            return true;
        }
    }
    return false;
}
}

// ---- Post filters ----
namespace filters {
namespace {
SRWLOCK wantLock = SRWLOCK_INIT;
struct Want {
    bool holdExposure, bloomOff, dofOverride;
    photo::BloomUser bloomUser;
    photo::DofSettings dof;
} want{};
struct ToneSaved { BYTE *unit; float bright, dark; };
constexpr float kHeldBright = photo::heldExposure.bright, kHeldDark = photo::heldExposure.dark;
struct BloomSaved { BYTE *unit; photo::BloomValues original, written; bool wrote; };
struct DofSaved { BYTE *unit; float values[5], written[5]; };
ToneSaved tones[4];
BloomSaved blooms[4];
DofSaved dofs[4];
constexpr uintptr_t kDofFields[5] = {0x80, 0x84, 0x88, 0x8c, 0x90}; // far limit, near limit, near, far, focal

template<class T> T at(const void *base, uintptr_t offset) {
    T value;
    memcpy(&value, (const BYTE *)base + offset, sizeof value);
    return value;
}
template<class T> void put(void *base, uintptr_t offset, T value) { memcpy((BYTE *)base + offset, &value, sizeof value); }
photo::BloomValues read_bloom(const BYTE *o) {
    return {at<float>(o, 0x60), at<float>(o, 0x64), at<float>(o, 0x68), at<float>(o, 0x70), at<float>(o, 0x74)};
}
void write_bloom(BYTE *o, const photo::BloomValues &v) {
    put(o, 0x60, v.r), put(o, 0x64, v.g), put(o, 0x68, v.b), put(o, 0x70, v.spread), put(o, 0x74, v.threshold);
}
bool same(const photo::BloomValues &a, const photo::BloomValues &b) { return !memcmp(&a, &b, sizeof a); }
template<class Saved> Saved *slot(Saved (&list)[4], BYTE *unit) {
    for (auto &s : list)
        if (s.unit == unit) return &s;
    return nullptr;
}
template<class Saved> Saved *free_slot(Saved (&list)[4]) {
    for (auto &s : list)
        if (!s.unit) return &s;
    return nullptr;
}
std::atomic<unsigned> dofSeen{}, dofDrawn{};
}

// Game thread: the current unit list, then the wanted values written (or the found ones restored).
void apply(BYTE *const *toneUnits, unsigned toneCount, BYTE *const *bloomUnits, unsigned bloomCount, BYTE *const *dofUnits,
           unsigned dofCount, unsigned drawnDofs) {
    AcquireSRWLockShared(&wantLock);
    const Want w = want;
    ReleaseSRWLockShared(&wantLock);
    dofSeen.store(dofCount);
    dofDrawn.store(drawnDofs);
    const auto gone = [](BYTE *unit, BYTE *const *list, unsigned count) { return !engine::listed(list, count, unit); };
    for (auto &t : tones) {
        if (t.unit && (gone(t.unit, toneUnits, toneCount) || !w.holdExposure)) {
            // Only fields that still hold our value: the engine may have set new ones meanwhile.
            if (!gone(t.unit, toneUnits, toneCount)) {
                if (at<float>(t.unit, 0xdc) == kHeldBright) put(t.unit, 0xdc, t.bright);
                if (at<float>(t.unit, 0xe0) == kHeldDark) put(t.unit, 0xe0, t.dark);
            }
            t = {};
        }
    }
    if (w.holdExposure)
        for (unsigned i = 0; i < toneCount; ++i) {
            BYTE *unit = toneUnits[i];
            if (!slot(tones, unit))
                if (auto *s = free_slot(tones)) *s = {unit, at<float>(unit, 0xdc), at<float>(unit, 0xe0)};
            put(unit, 0xdc, photo::heldExposure.bright), put(unit, 0xe0, photo::heldExposure.dark);
        }
    const bool bloomWanted = w.bloomOff || w.bloomUser.on;
    for (auto &b : blooms) {
        if (b.unit && (gone(b.unit, bloomUnits, bloomCount) || !bloomWanted)) {
            if (!gone(b.unit, bloomUnits, bloomCount)) write_bloom(b.unit, b.original);
            b = {};
        }
    }
    if (bloomWanted)
        for (unsigned i = 0; i < bloomCount; ++i) {
            BYTE *unit = bloomUnits[i];
            BloomSaved *s = slot(blooms, unit);
            if (!s && (s = free_slot(blooms))) *s = {unit, read_bloom(unit), {}, false};
            if (!s) continue;
            if (s->wrote && !same(read_bloom(unit), s->written))
                s->original = photo::bloom_engine_changes(s->original, s->written, read_bloom(unit));
            const auto target = photo::bloom_target(s->original, w.bloomUser, w.bloomOff);
            write_bloom(unit, target);
            s->written = target;
            s->wrote = true;
        }
    for (auto &d : dofs) {
        if (d.unit && (gone(d.unit, dofUnits, dofCount) || !w.dofOverride)) {
            if (!gone(d.unit, dofUnits, dofCount))
                for (unsigned f = 0; f < 5; ++f)
                    if (at<float>(d.unit, kDofFields[f]) == d.written[f]) put(d.unit, kDofFields[f], d.values[f]);
            d = {};
        }
    }
    if (w.dofOverride)
        for (unsigned i = 0; i < dofCount; ++i) {
            BYTE *unit = dofUnits[i];
            DofSaved *saved = slot(dofs, unit);
            if (!saved && (saved = free_slot(dofs))) {
                saved->unit = unit;
                for (unsigned f = 0; f < 5; ++f) saved->values[f] = at<float>(unit, kDofFields[f]);
            }
            const auto &s = w.dof;
            // ponytail: the native near/far blur limits are uncalibrated; the ranges map to focus -/+ range and the
            // limits to the aperture as a 0..1 strength, as in RE5 Photo Mode.
            const float strength = std::clamp(1.4f / s.fNumber * s.boost / 4.f, 0.f, 1.f);
            put(unit, 0x90, s.focus);
            put(unit, 0x88, std::max(1.f, s.focus - s.nearRange));
            put(unit, 0x8c, s.focus + s.farRange);
            put(unit, 0x84, strength);
            put(unit, 0x80, strength);
            if (saved)
                for (unsigned f = 0; f < 5; ++f) saved->written[f] = at<float>(unit, kDofFields[f]);
        }
}

void set_capture_lock(bool holdExposure, bool bloomOff) {
    AcquireSRWLockExclusive(&wantLock);
    want.holdExposure = holdExposure;
    want.bloomOff = bloomOff;
    ReleaseSRWLockExclusive(&wantLock);
}
void set_bloom_user(const photo::BloomUser &user) {
    AcquireSRWLockExclusive(&wantLock);
    if (user.on != want.bloomUser.on) panel::log_line(user.on ? "Bloom effect ON" : "Bloom effect OFF");
    want.bloomUser = user;
    ReleaseSRWLockExclusive(&wantLock);
}
NativeDof native_dof() { return {dofDrawn.load() > 0, dofSeen.load(), 1}; }
void set_dof_override(bool enabled, const photo::DofSettings &dof) {
    AcquireSRWLockExclusive(&wantLock);
    if (enabled != want.dofOverride && panel::verbose_log()) panel::log_line(enabled ? "DOF native override ON" : "DOF native override OFF");
    want.dofOverride = enabled;
    want.dof = dof;
    ReleaseSRWLockExclusive(&wantLock);
}
void report_native_dof(const char *reason) {
    char line[128];
    snprintf(line, sizeof line, "DOF native probe (%s): uDOFFilter units %u, drawn %u", reason, dofSeen.load(), dofDrawn.load());
    panel::log_line(line);
}
}

namespace engine {
namespace {
void refresh_skips() {
    bool any = false;
    for (const auto &h : hide) any |= h.load();
    for (const auto &s : skipped) any |= s.load() != nullptr;
    game::set_render_skips(any);
}
}
void game_tick() {
    scan();
    AcquireSRWLockShared(&scanLock);
    const Filters f = scanned;
    ReleaseSRWLockShared(&scanLock);
    // Skipped filter units that left the unit list: their address may be reused by another unit.
    bool purged = false;
    for (auto &s : skipped) {
        const void *unit = s.load();
        if (unit && !listed(f.all, f.count, (const BYTE *)unit)) s.store(nullptr), purged = true;
    }
    if (purged) refresh_skips();
    const bool wantDof = dofUnitsWanted.load();
    for (auto &d : drawnByUs)
        if (d.unit && (!listed(f.dof, f.dofs, d.unit) || !wantDof)) {
            if (listed(f.dof, f.dofs, d.unit)) put(d.unit, 0xc, at<unsigned>(d.unit, 0xc) & ~d.bits);
            d = {};
        }
    if (wantDof)
        for (unsigned i = 0; i < f.dofs; ++i) {
            BYTE *unit = f.dof[i];
            const unsigned missing = kDrawBits & ~at<unsigned>(unit, 0xc);
            if (!missing) continue;
            for (auto &d : drawnByUs)
                if (!d.unit) {
                    d = {unit, missing};
                    put(unit, 0xc, at<unsigned>(unit, 0xc) | missing);
                    break;
                }
        }
    filters::apply(f.tone, f.tones, f.bloom, f.blooms, f.dof, f.dofs, f.dofDrawn);
}
}
