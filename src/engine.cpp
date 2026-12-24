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
#include "placement.h"
#include "tracking.h"
#include <vector>

namespace engine {
namespace {
constexpr uintptr_t kUnits = 0x11e0184;
constexpr uintptr_t kCoordDti = 0x11e0668, kPlayerDti = 0x117b498, kWeaponDti = 0x1173c70, kFilterDti = 0x11e162c,
                    kToneDti = 0x11e140c, kBloomDti = 0x11e150c, kDofDti = 0x11e156c, kMotionBlurDti = 0x11e15ec;
// The GUI system (*0x1182ca4, DTI 0x1182ca8) also reaches two HUD texts directly; the HUD hide closes them through it
// as well as skipping their draw. +0x104: uGUI_TelopChangeControl ("Controller" / "Keyboard/Mouse"), shown by 0x827a20
// and hidden by 0x827a90. +0x780: the rt_subtitles uScheduler; its tracks (0x9b77d0: array +0x4c, count +0x50, unit
// at +8) hold uGUISubtitles units, which the game hides by clearing 0xf0000 in their +0xc flags (0x8453bf).
constexpr uintptr_t kGuiSystem = 0x1182ca4, kGuiSystemDti = 0x1182ca8, kSchedulerDti = 0x11e02b4;
constexpr uintptr_t kSubtitlesDti = 0x11e1ec0, kInputNoticeDti = 0x11828e0, kInputNoticeHide = 0x827a90;
constexpr unsigned kSubtitlesShowBits = 0xf0000;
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
bool in_image(uintptr_t address) { return game::image_has(address, 1); }

// Another mod (a dinput8.dll menu watcher) replaces every slot of most uGUI vtables in place with its own thunks, so a
// vtable in the image whose getter is not `mov eax, imm32; ret` is looked up again in rerev.exe's .rdata on disk,
// read once on first use.
std::vector<BYTE> rdataBytes;
uintptr_t rdataVa;
BOOL CALLBACK read_disk_rdata(PINIT_ONCE, PVOID, PVOID *) {
    std::vector<BYTE> &bytes = rdataBytes;
    uintptr_t &va = rdataVa;
    const auto *dos = (const IMAGE_DOS_HEADER *)0x400000;
    const auto *nt = (const IMAGE_NT_HEADERS32 *)(0x400000 + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (memcmp(section->Name, ".rdata", 6)) continue;
        char path[MAX_PATH];
        if (!GetModuleFileNameA(nullptr, path, sizeof path)) break;
        HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) break;
        std::vector<BYTE> data(section->SizeOfRawData);
        DWORD got = 0;
        if (SetFilePointer(file, section->PointerToRawData, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
            ReadFile(file, data.data(), (DWORD)data.size(), &got, nullptr) && got == data.size())
            bytes.swap(data), va = 0x400000 + section->VirtualAddress;
        CloseHandle(file);
        break;
    }
    panel::log_line(bytes.empty() ? "rerev.exe .rdata not read: patched vtables stay unknown"
                                  : "rerev.exe .rdata read for vtables another mod patched");
    return TRUE;
}
const BYTE *disk_rdata(uintptr_t &begin, uintptr_t &end) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, read_disk_rdata, nullptr, nullptr);
    begin = rdataVa, end = rdataVa + rdataBytes.size();
    return rdataBytes.data();
}
uintptr_t getter_dti(uintptr_t getter) {
    if (!in_image(getter) || at<BYTE>((const void *)getter, 0) != 0xb8 || at<BYTE>((const void *)getter, 5) != 0xc3) return 0;
    return at<uintptr_t>((const void *)getter, 1);
}
uintptr_t dti_of(const void *object) {
    const uintptr_t vtable = at<uintptr_t>(object, 0);
    if (!in_image(vtable)) return 0;
    if (const uintptr_t type = getter_dti(at<uintptr_t>((const void *)vtable, 0x10))) return type;
    uintptr_t begin, end;
    const BYTE *rdata = disk_rdata(begin, end);
    if (vtable + 0x14 > end || vtable + 0x10 < begin) return 0;
    return getter_dti(at<uintptr_t>(rdata, vtable + 0x10 - begin));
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
SRWLOCK placeLock = SRWLOCK_INIT; // character placement wanted by the panel (see place_characters)
photo::Placement placeWanted[2];
std::atomic<bool> hide[7]{}; // self, self weapon, partner, partner weapon, hud, motion blur, camera-relative lights
enum { HideSelf, HideSelfWeapon, HidePartner, HidePartnerWeapon, HideHud, HideBlur, HideLight };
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
// The photo mode is on (panel open, photo camera, world freeze or a capture): only then is game memory read for
// characters and filters. Set on the game thread each tick.
std::atomic<bool> photoOn{};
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

BYTE *subtitlesHidden[4]; // game thread only: subtitle units whose show bits the HUD hide cleared

// Clears or sets again the subtitles' show bits; a unit no longer in the scheduler is forgotten (it may be freed).
void hide_subtitles(BYTE *unit, bool want, bool seen[4]) {
    unsigned slot = 0;
    while (slot < 4 && subtitlesHidden[slot] != unit) ++slot;
    const unsigned flags = at<unsigned>(unit, 0xc);
    if (slot < 4) {
        seen[slot] = true;
        if (!want) put(unit, 0xc, flags | kSubtitlesShowBits), subtitlesHidden[slot] = nullptr;
    } else if (want && (flags & kSubtitlesShowBits)) {
        for (slot = 0; slot < 4 && subtitlesHidden[slot]; ++slot) {}
        if (slot < 4) put(unit, 0xc, flags & ~kSubtitlesShowBits), subtitlesHidden[slot] = unit, seen[slot] = true;
    }
}

void gui_overlays() {
    const bool hideHud = photoOn.load() && hide[HideHud].load();
    bool seen[4] = {};
    BYTE *gui = va<BYTE *>(kGuiSystem);
    if (gui && dti_of(gui) == kGuiSystemDti) {
        BYTE *notice = at<BYTE *>(gui, 0x104);
        const uintptr_t noticeType = notice ? dti_of(notice) : 0;
        static const unsigned char hideBytes[] = {0x56, 0x8b, 0xf1, 0x8b, 0x86, 0x78, 0x02, 0x00, 0x00};
        static const bool hideMatches = game::image_has(kInputNoticeHide, sizeof hideBytes) && !memcmp((const void *)kInputNoticeHide, hideBytes, sizeof hideBytes);
        if (hideMatches && hideHud && noticeType == kInputNoticeDti && at<int>(notice, 0x274))
            ((void(__attribute__((thiscall)) *)(void *))kInputNoticeHide)(notice);
        BYTE *subtitles = at<BYTE *>(gui, 0x780);
        const uintptr_t schedulerType = subtitles ? dti_of(subtitles) : 0;
        if (derives(schedulerType, kSchedulerDti)) {
            BYTE *const *tracks = at<BYTE *const *>(subtitles, 0x4c);
            const unsigned count = std::min(at<unsigned>(subtitles, 0x50), 100u);
            for (unsigned i = 0; tracks && i < count; ++i) {
                BYTE *unit = tracks[i] ? at<BYTE *>(tracks[i], 8) : nullptr;
                if (!unit || !derives(dti_of(unit), kSubtitlesDti)) continue;
                hide_subtitles(unit, hideHud, seen);
            }
        }
    }
    for (unsigned i = 0; i < 4; ++i)
        if (!seen[i]) subtitlesHidden[i] = nullptr;
}

// uGameInfiniteLight's move (vtable slot 9, 0xa9dd60) turns a light with flag 0x10 (+0x30) into a camera-relative
// one: it rotates the light's direction (+0x230) by the view of sCamera's first viewport camera every frame. The
// paused engine skips moves, so a frozen world kept the direction of the game camera at the freeze and lit the
// characters from wherever that was: while frozen the photo mode runs the same move for those lights.
constexpr uintptr_t kInfiniteLightMove = 0xa9dd60;
bool camera_light_move_known() {
    static const bool known = [] {
        constexpr unsigned char bytes[] = {0xf6, 0x46, 0x30, 0x10, 0x0f, 0x84, 0x0a, 0x01, 0x00, 0x00, 0x8b, 0x15, 0xb8, 0x00, 0x1e, 0x01};
        return game::image_has(kInfiniteLightMove + 0xa0, sizeof bytes) && !memcmp((const void *)(kInfiniteLightMove + 0xa0), bytes, sizeof bytes);
    }();
    return known;
}
bool camera_light(const void *unit) {
    const uintptr_t vtable = at<uintptr_t>(unit, 0);
    return in_image(vtable) && at<uintptr_t>((const void *)vtable, 9 * 4) == kInfiniteLightMove && (at<unsigned>(unit, 0x30) & 0x10);
}
void follow_camera(BYTE *unit) {
    const unsigned flags = at<unsigned>(unit, 0xc); // the move pass condition (0x9b4b16): state 2 with 0x400 set
    if ((flags & 7) != 2 || !(flags & 0x400) || !camera_light(unit)) return;
    ((void(__attribute__((thiscall)) *)(BYTE *))kInfiniteLightMove)(unit);
}

// A model's own detail level, bits 9..12 of uModel +0x108: 1 finest, 2, 4 coarsest, all set = by distance to the
// camera (the model draw at 0xc7a8fa). While the photo mode is on, playable characters, other NPCs and weapons keep
// the finest; only models on automatic are changed, and they are given back in the scan after it ends. Enemies are
// left alone: their manager (0x579bf0) writes this level itself.
constexpr uintptr_t kModelDti = 0x11e0e64, kNpcDti = 0x117b4b8, kActorModelDti = 0x11e2024, kAttachModelDti = 0x11853c4;
constexpr LONG kDetailBits = 0x1e00, kDetailFinest = 0x200;
std::vector<const BYTE *> detailed; // game thread only
bool detail_known() {
    static const bool known = [] {
        constexpr unsigned char bytes[] = {0x8b, 0x83, 0x08, 0x01, 0x00, 0x00, 0xc1, 0xe0, 0x13, 0xc1, 0xf8, 0x1c};
        return game::image_has(0xc7a8fa, sizeof bytes) && !memcmp((const void *)0xc7a8fa, bytes, sizeof bytes);
    }();
    return known;
}
void keep_detail(BYTE *unit, uintptr_t type, bool on) {
    auto *flags = (volatile LONG *)(unit + 0x108);
    if (!on) {
        if (std::find(detailed.begin(), detailed.end(), unit) != detailed.end() && derives(type, kModelDti) &&
            (*flags & kDetailBits) == kDetailFinest)
            InterlockedOr(flags, kDetailBits);
        return;
    }
    if (!derives(type, kNpcDti) && !derives(type, kWeaponDti) && !derives(type, kActorModelDti) && !derives(type, kAttachModelDti)) return;
    if ((*flags & kDetailBits) != kDetailBits) return;
    InterlockedAnd(flags, ~(kDetailBits & ~kDetailFinest));
    if (detailed.empty()) panel::log_line("Full model detail for characters and weapons on");
    if (std::find(detailed.begin(), detailed.end(), unit) == detailed.end()) detailed.push_back(unit);
}

void scan(bool frozen) {
    const BYTE *found[2] = {};
    Filters f{};
    const bool lights = frozen && camera_light_move_known();
    const bool detail = photoOn.load(), details = detail_known() && (detail || !detailed.empty());
    each_unit([&](BYTE *unit) {
        if (lights) follow_camera(unit);
        const uintptr_t type = dti_of(unit);
        if (!type) return;
        if (details) keep_detail(unit, type, detail);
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
    if (!detail && !detailed.empty()) {
        detailed.clear();
        panel::log_line("Full model detail off");
    }
    gui_overlays();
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
    // Its render call (slot 11, 0xa9bdc0) hands the light to its light group: skipped, it lights nothing this frame.
    if (hide[HideLight].load() && camera_light_move_known() && camera_light(unit)) return true;
    if (!photoOn.load()) return false; // characters and filter units are read only while the photo mode is on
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
    const bool values[7] = {h.self, h.selfWeapon, h.partner, h.partnerWeapon, h.hud, h.motionBlur, h.cameraLights};
    for (unsigned i = 0; i < 7; ++i) hide[i].store(values[i]);
    refresh_skips();
}
bool partner_available() { return actors[1].load() != nullptr; }
photo::Placement placement(bool partner) {
    AcquireSRWLockShared(&placeLock);
    const photo::Placement p = placeWanted[partner];
    ReleaseSRWLockShared(&placeLock);
    return p;
}
void set_placement(bool partner, const photo::Placement &placement) {
    AcquireSRWLockExclusive(&placeLock);
    placeWanted[partner] = placement;
    ReleaseSRWLockExclusive(&placeLock);
}

bool character_point(bool partner, bool eyes, float *out, float *facingYaw) {
    if (!photoOn.load()) return false;
    const BYTE *unit = actors[partner ? 1 : 0].load();
    // Scanned on the game thread: still the same player unit (it may have been freed with the stage since)?
    if (!unit || !panel::memory_readable(unit, 0xe34) || !derives(dti_of(unit), kPlayerDti) || at<int>(unit, 0xe30) != (partner ? 2 : 1))
        return false;
    const BYTE *map = at<const BYTE *>(unit, 0x2b8), *joints = at<const BYTE *>(unit, 0x2b4);
    if (!map || !joints || !panel::memory_readable(map, 256)) return false;
    const float ox = at<float>(unit, 0xe0), oy = at<float>(unit, 0xe4), oz = at<float>(unit, 0xe8);
    unsigned jointCount = 0;
    for (unsigned id = 0; id < 256; ++id)
        if (map[id] != 0xff) jointCount = std::max(jointCount, map[id] + 1u);
    if (!jointCount || !panel::memory_readable(joints, jointCount * 0xa0)) return false; // one check, not one a joint
    float up[256], axis[256], pos[256][3];
    int count = 0;
    for (unsigned id = 0; id < 256; ++id) {
        const unsigned index = map[id];
        if (index == 0xff) continue;
        const BYTE *joint = joints + index * 0xa0;
        pos[count][0] = at<float>(joint, 0x40), pos[count][1] = at<float>(joint, 0x44), pos[count][2] = at<float>(joint, 0x48);
        up[count] = pos[count][1] - oy;
        axis[count] = std::hypot(pos[count][0] - ox, pos[count][2] - oz);
        if (std::isfinite(up[count]) && std::isfinite(axis[count])) ++count;
    }
    const int pick = photo::pick_track_joint(up, axis, count, eyes);
    if (pick < 0) return false;
    for (int c = 0; c < 3; ++c) out[c] = pos[pick][c];
    const float fx = at<float>(unit, 0xd0), fz = at<float>(unit, 0xd8); // the world matrix's Z row: the body faces it
    if (facingYaw) *facingYaw = std::atan2(fx, fz);
    const float flat = std::hypot(fx, fz);
    if (eyes && flat > 1e-3f && std::isfinite(flat)) {
        // ponytail: the top joint sits behind and above the eyes; a fixed offset along the body's facing (user
        // measurement 2026-12-10: Lock-On 342 vs manual focus on the eyes 329). Per-joint eye ids would be exact.
        constexpr float kEyeForward = 12, kEyeDown = 6;
        out[0] += fx / flat * kEyeForward;
        out[1] -= kEyeDown;
        out[2] += fz / flat * kEyeForward;
    }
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
// Raw bits: mBlurCount is an int.
constexpr size_t kDofFieldCount = 8;
struct DofSaved { BYTE *unit; uint32_t values[kDofFieldCount], written[kDofFieldCount]; };
ToneSaved tones[4];
BloomSaved blooms[4];
DofSaved dofs[4];
// uDOFFilter (property table 0xacfda0): +0x40 mBlurCount (int, setter 0xac6640), +0x60 mBlurSize, +0x6c mAperture,
// +0x80 mFarBlurLimit, +0x84 mNearBlurLimit, +0x88 mNear, +0x8c mFar, +0x90 mFocal: RE5's fields 0x20 further on.
constexpr uintptr_t kBlurCount = 0x40, kBlurSize = 0x60, kAperture = 0x6c, kFarLimit = 0x80, kNearLimit = 0x84,
                    kNear = 0x88, kFar = 0x8c, kFocal = 0x90;
constexpr uintptr_t kDofFields[kDofFieldCount] = {kBlurCount, kBlurSize, kAperture, kFarLimit, kNearLimit, kNear, kFar, kFocal};
static_assert(std::size(kDofFields) == kDofFieldCount);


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
// Once per filter: what the game set, to calibrate the photo lens mapping from a game log.
void log_dof_fields(const BYTE *unit, const char *when) {
    char line[260];
    snprintf(line, sizeof line, "DOF filter %p %s: type %d blurType %d count %d size %g aperture %g focalLength %g "
             "limits %g/%g near %g far %g focal %g", static_cast<const void *>(unit), when, at<int>(unit, 0x44), at<int>(unit, 0x48),
             at<int>(unit, kBlurCount), at<float>(unit, kBlurSize), at<float>(unit, kAperture), at<float>(unit, 0x70),
             at<float>(unit, kFarLimit), at<float>(unit, kNearLimit), at<float>(unit, kNear), at<float>(unit, kFar), at<float>(unit, kFocal));
    panel::log_line(line);
}
}

// Game thread: the current unit list, then the wanted values written (or the found ones restored).
void apply(BYTE *const *toneUnits, unsigned toneCount, BYTE *const *bloomUnits, unsigned bloomCount, BYTE *const *dofUnits,
           unsigned dofCount, unsigned drawnDofs, bool allowed) {
    AcquireSRWLockShared(&wantLock);
    const Want w = allowed ? want : Want{}; // photo mode off: everything written is given back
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
                for (size_t f = 0; f < kDofFieldCount; ++f)
                    if (at<uint32_t>(d.unit, kDofFields[f]) == d.written[f]) put(d.unit, kDofFields[f], d.values[f]);
            d = {};
        }
    }
    if (w.dofOverride)
        for (unsigned i = 0; i < dofCount; ++i) {
            BYTE *unit = dofUnits[i];
            DofSaved *saved = slot(dofs, unit);
            if (!saved && (saved = free_slot(dofs))) {
                saved->unit = unit;
                for (size_t f = 0; f < kDofFieldCount; ++f) saved->values[f] = at<uint32_t>(unit, kDofFields[f]);
                log_dof_fields(unit, "before the photo lens");
            } else if (saved) {
                // A field the engine changed since our last write is its new value to restore later.
                for (size_t f = 0; f < kDofFieldCount; ++f)
                    if (at<uint32_t>(unit, kDofFields[f]) != saved->written[f]) saved->values[f] = at<uint32_t>(unit, kDofFields[f]);
            }
            const auto &s = w.dof;
            // RE5 Photo Mode 1.1.0's thin-lens mapping (calibrated on RE5's uDOFFilter draw).
            // ponytail: not calibrated against RE Revelations' draw yet; the "DOF filter" log lines carry the game's values.
            const auto strength = photo::engine_dof_strength(s.fNumber, s.boost);
            const auto range = photo::engine_dof_range(s.focus);
            put(unit, kFocal, s.focus);
            put(unit, kNear, range.nearDistance);
            put(unit, kFar, range.farDistance);
            put(unit, kNearLimit, strength.limit);
            put(unit, kFarLimit, strength.limit);
            put(unit, kAperture, strength.aperture);
            put(unit, kBlurSize, strength.blurSize);
            put(unit, kBlurCount, strength.passes);
            if (saved)
                for (size_t f = 0; f < kDofFieldCount; ++f) saved->written[f] = at<uint32_t>(unit, kDofFields[f]);
        }
}

// A filter value written by the photo mode is still to be given back.
bool holding() {
    for (const auto &t : tones) if (t.unit) return true;
    for (const auto &b : blooms) if (b.unit) return true;
    for (const auto &d : dofs) if (d.unit) return true;
    return false;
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
// Ready means a uDOFFilter is listed: RE Revelations keeps one in gameplay that Photo Mode switches on itself, so
// Auto uses the engine wherever a filter exists (testing "drawn" would only see our own switch and latch Auto).
NativeDof native_dof() { return {dofSeen.load() > 0, dofDrawn.load(), 1}; }
void set_dof_override(bool enabled, const photo::DofSettings &dof, float) {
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
    bool any = hide[HideHud].load() || hide[HideBlur].load() || hide[HideLight].load();
    if (photoOn.load()) {
        for (unsigned i = HideSelf; i <= HidePartnerWeapon; ++i) any |= hide[i].load();
        for (const auto &s : skipped) any |= s.load() != nullptr;
    }
    game::set_render_skips(any);
}
}
// ---- Character placement (game thread, world frozen) ----
// The frozen engine draws from the world matrices its last move left: a model's at +0xb0 and its joints' at
// joint +0x10 (0xa41e60; 0xa0-byte joints at +0x2b4, id map at +0x2b8), attached uCoord units' at +0xb0. Each one
// gets the same rigid move about the character; the value the engine had is kept and written back when the move
// ends, and a value the engine wrote meanwhile becomes the new original (so it does not matter whether a pass
// rebuilds joints from the model matrix).
struct Placed { float *m; float original[16], written[16]; };
std::vector<Placed> placed[2];
const BYTE *placedActor[2];

void add_matrices(BYTE *unit, std::vector<float *> &out) {
    out.push_back((float *)(unit + 0xb0));
    if (!derives(dti_of(unit), kModelDti)) return;
    const BYTE *map = at<const BYTE *>(unit, 0x2b8);
    BYTE *joints = at<BYTE *>(unit, 0x2b4);
    if (!map || !joints || !panel::memory_readable(map, 256)) return;
    unsigned count = 0;
    for (unsigned id = 0; id < 256; ++id)
        if (map[id] != 0xff) count = std::max(count, map[id] + 1u);
    if (count && panel::memory_readable(joints, count * 0xa0))
        for (unsigned i = 0; i < count; ++i) out.push_back((float *)(joints + i * 0xa0 + 0x10));
}
bool attached_to(const BYTE *unit, const BYTE *actor) {
    if (!derives(dti_of(unit), kCoordDti)) return false;
    const BYTE *parent = unit;
    for (unsigned depth = 0; depth < 6; ++depth) {
        parent = at<const BYTE *>(parent, 0x30);
        if (!parent || !panel::memory_readable(parent, 0x38)) return false;
        if (parent == actor) return true;
    }
    return false;
}
void restore_placed(unsigned i) {
    for (const auto &p : placed[i])
        if (!memcmp(p.m, p.written, sizeof p.written)) memcpy(p.m, p.original, sizeof p.original);
    if (!placed[i].empty()) panel::log_line(i ? "Placement: partner given back" : "Placement: player given back");
    placed[i].clear();
    placedActor[i] = nullptr;
}
void place_characters(bool frozen) {
    AcquireSRWLockExclusive(&placeLock);
    if (!frozen) placeWanted[0] = placeWanted[1] = {}; // a placement lasts one freeze
    const photo::Placement wanted[2] = {placeWanted[0], placeWanted[1]};
    ReleaseSRWLockExclusive(&placeLock);
    for (unsigned i = 0; i < 2; ++i) {
        BYTE *actor = (BYTE *)actors[i].load();
        if (!frozen || !actor || photo::placement_zero(wanted[i]) || (placedActor[i] && placedActor[i] != actor)) {
            // Only a still-scanned actor is written back; one that left the lists may be freed.
            if (actor && placedActor[i] == actor) restore_placed(i);
            else placed[i].clear(), placedActor[i] = nullptr;
            continue;
        }
        // The matrices of this tick (units can leave the lists while frozen only with the stage).
        std::vector<float *> now;
        add_matrices(actor, now);
        each_unit([&](BYTE *unit) {
            if (unit != actor && attached_to(unit, actor)) add_matrices(unit, now);
        });
        std::vector<Placed> next;
        next.reserve(now.size());
        for (float *m : now) {
            Placed p{m, {}, {}};
            const auto old = std::find_if(placed[i].begin(), placed[i].end(), [&](const Placed &q) { return q.m == m; });
            if (old != placed[i].end() && !memcmp(m, old->written, sizeof old->written)) memcpy(p.original, old->original, sizeof p.original);
            else memcpy(p.original, m, sizeof p.original); // new, or the engine wrote it meanwhile
            next.push_back(p);
        }
        if (next.empty()) continue;
        const auto move = photo::placement_move(next[0].original, wanted[i]);
        for (auto &p : next) {
            photo::apply_move(move, p.original, p.written);
            memcpy(p.m, p.written, sizeof p.written);
        }
        if (!placedActor[i]) {
            char line[160];
            snprintf(line, sizeof line, "Placement: %s %p moved with %u matrices", i ? "partner" : "player", (void *)actor, unsigned(next.size()));
            panel::log_line(line);
        }
        placed[i] = std::move(next);
        placedActor[i] = actor;
    }
}

// A unit activated with flag 0x400 gets vtable slot 10 from the move pass (0x9b4b14); for uDOFFilter (vtable
// 0x10ca228) that is 0xac6550, which makes its two half-size targets (+0x64, +0x68). The stage's DOF filter is
// registered without it, so its draw (0xacd4d0) leaves at once (+0x64 null): the photo mode makes them on the game
// thread, as the engine would.
void make_dof_targets(BYTE *unit) {
    constexpr uintptr_t kDofVtable = 0x10ca228, kMakeTargets = 0xac6550;
    if (at<void *>(unit, 0x64) && at<void *>(unit, 0x68)) return;
    if (at<uintptr_t>(unit, 0) != kDofVtable || at<uintptr_t>((const void *)kDofVtable, 10 * 4) != kMakeTargets) return;
    ((void(__attribute__((thiscall)) *)(BYTE *))kMakeTargets)(unit);
    const BYTE *render = va<BYTE *>(0x11e1b9c);
    char line[160];
    snprintf(line, sizeof line, "DOF filter %p targets made: %p %p (render off flag %d)", (void *)unit, at<void *>(unit, 0x64),
             at<void *>(unit, 0x68), render ? render[0x433e61] : -1);
    panel::log_line(line);
}

// The unit list is walked only while the photo mode is on, and once after it ends to give back what it still holds
// (filter values, the engine DOF draw bits, a placement). Play without the photo mode reads nothing.
bool tick_needed(bool photo) {
    if (photo || placedActor[0] || placedActor[1] || !detailed.empty()) return true;
    for (const auto &d : drawnByUs)
        if (d.unit) return true;
    for (const BYTE *unit : subtitlesHidden)
        if (unit) return true;
    return filters::holding();
}

void game_tick(bool frozen, bool photo) {
    if (photo != photoOn.exchange(photo)) refresh_skips();
    static bool idle;
    if (!tick_needed(photo)) {
        if (!idle) { // nothing is held: forget the list (its units may be freed before the next use)
            idle = true;
            for (auto &a : actors) a.store(nullptr);
            AcquireSRWLockExclusive(&scanLock);
            scanned = {};
            ReleaseSRWLockExclusive(&scanLock);
            filters::apply(nullptr, 0, nullptr, 0, nullptr, 0, 0, false);
        }
        return;
    }
    idle = false;
    scan(frozen);
    place_characters(frozen);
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
    const bool wantDof = photo && dofUnitsWanted.load();
    for (auto &d : drawnByUs)
        if (d.unit && (!listed(f.dof, f.dofs, d.unit) || !wantDof)) {
            if (listed(f.dof, f.dofs, d.unit)) put(d.unit, 0xc, at<unsigned>(d.unit, 0xc) & ~d.bits);
            d = {};
        }
    if (wantDof)
        for (unsigned i = 0; i < f.dofs; ++i) {
            BYTE *unit = f.dof[i];
            make_dof_targets(unit);
            const unsigned missing = kDrawBits & ~at<unsigned>(unit, 0xc);
            if (!missing) continue;
            for (auto &d : drawnByUs)
                if (!d.unit) {
                    d = {unit, missing};
                    put(unit, 0xc, at<unsigned>(unit, 0xc) | missing);
                    break;
                }
        }
    filters::apply(f.tone, f.tones, f.bloom, f.blooms, f.dof, f.dofs, f.dofDrawn, photo);
}
}
