// Engine hooks for RERev Photo Mode. Addresses are for rerev.exe Steam 13298487; every site is byte-checked first.
//
// Camera: sCamera (*0x11e00b8, vtable 0x10c2a14) slot 6 = 0x9ae590 runs once a frame on the game thread and fills
//   each of its 8 viewports (sCamera + 0x30 + i * 0x190: +4 camera, +0x90 view, +0xd0 projection, +0x110 previous
//   view) through the camera's view (vtable +0x48) and projection (+0x4c) getters. Other code calls the same
//   getters directly, so the photo camera overrides the getters of every uCamera class for the main viewport's
//   camera (viewport index *0x116c3e4, as Intel Map) and leaves every other camera alone. The projection getter
//   also carries the photo's tile, lens and sub-pixel changes (panel::jitter_projection).
// Freeze: sMain (*0x11e0534) +0x64 is the engine pause byte; with +0x60 (step count) zero it stops every sUnit move
//   line (0x9b4a50, 0x9b5070) while drawing continues. Only the engine's own capture tool sets it in retail code.
// Unit render: the sUnit draw pass (0x9b4760) queues {unit, 0x4b7360}; 0x4b7360 is `mov eax,[ecx]; jmp [eax+0x2c]`,
//   the unit render call. While a skip is wanted it asks engine::skip_unit (HUD, characters, filters).
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "MinHook.h"
#include "clock_hold.h"
#include "engine.h"
#include "perf.h"
#include "game.h"
#include "panel.h"
#include "view_math.h"

#define THISCALL __attribute__((thiscall))

namespace game {
namespace {
constexpr uintptr_t kCameraSystem = 0x11e00b8, kViewportIndex = 0x116c3e4, kMain = 0x11e0534;
constexpr uintptr_t kCameraTick = 0x9ae590, kCameraVtable = 0x10c2a14, kLookAt = 0x8f1f60, kUnitRender = 0x4b7360;
constexpr uintptr_t kNetSystem = 0x1169398, kSessionOwner = 0x11e0510, kSessionActive = 0x881cf0;

struct GetterPair {
    const char *name;
    uintptr_t vtable, view, proj;
    unsigned char viewBytes[8], projBytes[8];
};
// uCamera (DTI 0x11e0d84) classes with their own getters; uOrthoCamera (2D) is left alone.
const GetterPair kGetters[] = {
    {"uCameraManage", 0xff6c00, 0x495d80, 0x495e00, {0x53, 0x56, 0x8b, 0xf1, 0x57, 0x8b, 0xbe, 0xcc}, {0x53, 0x56, 0x8b, 0xf1, 0x57, 0x8b, 0xbe, 0xcc}},
    {"uCameraOffset", 0xff6e70, 0x4985f0, 0x498610, {0x56, 0x8b, 0x74, 0x24, 0x08, 0x8d, 0x41, 0x50}, {0xf3, 0x0f, 0x10, 0x41, 0x38, 0x56, 0x8b, 0x74}},
    {"uMotionCamera", 0x10c5c98, 0x9ebdf0, 0x9ecbc0, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0, 0x81, 0xec}, {0xf3, 0x0f, 0x10, 0x0d, 0x80, 0x5d, 0xff, 0x00}},
    {"uFreeCamera", 0x10c74c8, 0xa0e360, 0xa0e6d0, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0, 0x83, 0xec}, {0xf3, 0x0f, 0x10, 0x41, 0x38, 0x56, 0x8b, 0x74}},
};
constexpr unsigned kGetterCount = sizeof kGetters / sizeof kGetters[0];

template<class T> T at(const void *base, uintptr_t offset) {
    T value;
    memcpy(&value, (const BYTE *)base + offset, sizeof value);
    return value;
}
template<class T> T va(uintptr_t address) { return *(volatile T *)address; }
} // namespace
bool image_has(uintptr_t address, size_t size) {
    static const uintptr_t end = []() -> uintptr_t {
        const auto *base = (const BYTE *)GetModuleHandle(nullptr);
        if (base != (const BYTE *)0x400000) return uintptr_t(0);
        const auto *pe = (const IMAGE_NT_HEADERS32 *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
        return uintptr_t(base) + pe->OptionalHeader.SizeOfImage;
    }();
    return address >= 0x401000 && address + size >= address && address + size <= end;
}
namespace {
bool bytes_match(uintptr_t address, const unsigned char *bytes, size_t count) {
    return image_has(address, count) && !memcmp((const void *)address, bytes, count);
}

// ---- Shared state ----
SRWLOCK lock = SRWLOCK_INIT;
struct Shared {
    float gameView[16], gameProj[16]; // the getters' own output for the main camera, before any override
    bool haveView, haveProj;
    float photoView[16], photoFov;
    bool photoValid;
} shared{};
std::atomic<void *> target{};
std::atomic<bool> overrideOn{}, freezeWanted{}, frozenHeld{}, onlineNow{}, gameplayNow{};
std::atomic<unsigned> ticks{}, viewHits{}, projHits{};
std::atomic<const char *> cameraClass{""};
SRWLOCK freezeLock = SRWLOCK_INIT; // savedPause, clockHold, frozenHeld and the pause byte
BYTE savedPause;
photo::ClockHold clockHold;
bool cameraHooks, tickHook, renderHook;

// ---- Getter hooks ----
typedef float *(THISCALL *Getter)(void *, float *);
Getter originalView[kGetterCount], originalProj[kGetterCount];

void on_view(float *m) {
    AcquireSRWLockExclusive(&lock);
    memcpy(shared.gameView, m, sizeof shared.gameView);
    shared.haveView = true;
    const bool use = overrideOn.load() && shared.photoValid;
    if (use) memcpy(m, shared.photoView, sizeof shared.photoView);
    ReleaseSRWLockExclusive(&lock);
    if (use) ++viewHits;
}
void on_proj(void *camera, float *m) {
    AcquireSRWLockExclusive(&lock);
    memcpy(shared.gameProj, m, sizeof shared.gameProj);
    shared.haveProj = true;
    const bool use = overrideOn.load() && shared.photoValid;
    const float fov = shared.photoFov;
    ReleaseSRWLockExclusive(&lock);
    if (use && photo::projection_with_fov(m, fov)) ++projHits;
    // Tiles, lens samples and sub-pixel jitter of a photo in progress, for the photo camera only.
    if (use) panel::jitter_projection(camera, m, 0);
}
template<unsigned I> float *__fastcall view_hook(void *camera, void *, float *out) {
    float *result = originalView[I](camera, out);
    if (camera == target.load() && result) on_view(result);
    return result;
}
template<unsigned I> float *__fastcall proj_hook(void *camera, void *, float *out) {
    float *result = originalProj[I](camera, out);
    if (camera == target.load() && result) on_proj(camera, result);
    return result;
}
template<unsigned I> bool hook_pair() {
    const GetterPair &g = kGetters[I];
    if (!image_has(g.vtable + 0x48, 8) || at<uintptr_t>((const void *)g.vtable, 0x48) != g.view || at<uintptr_t>((const void *)g.vtable, 0x4c) != g.proj ||
        !bytes_match(g.view, g.viewBytes, 8) || !bytes_match(g.proj, g.projBytes, 8))
        return false;
    return MH_CreateHook((void *)g.view, (void *)view_hook<I>, (void **)&originalView[I]) == MH_OK &&
           MH_CreateHook((void *)g.proj, (void *)proj_hook<I>, (void **)&originalProj[I]) == MH_OK &&
           MH_QueueEnableHook((void *)g.view) == MH_OK && MH_QueueEnableHook((void *)g.proj) == MH_OK;
}

// ---- sCamera tick (game thread) ----
typedef void(THISCALL *Tick)(void *);
Tick originalTick;

bool online() {
    const uintptr_t net = va<uintptr_t>(kNetSystem), session = va<uintptr_t>(kSessionOwner);
    if (net && at<int>((const void *)net, 0xf4) == 2) return true;
    return session && ((unsigned char(THISCALL *)(void *))kSessionActive)((void *)session) != 0;
}
BYTE *viewport(void *cameras) {
    const unsigned index = va<unsigned>(kViewportIndex);
    return cameras && index < 8 ? (BYTE *)cameras + 0x30 + index * 0x190 : nullptr;
}
void apply_freeze(bool allowed) {
    BYTE *main = va<BYTE *>(kMain);
    if (!main) return;
    AcquireSRWLockExclusive(&freezeLock);
    const bool want = freezeWanted.load() && allowed;
    if (want && !frozenHeld.load()) {
        savedPause = main[0x64];
        frozenHeld.store(true);
        panel::log_line("World freeze on (engine pause byte and clock)");
    }
    if (want) {
        main[0x64] = 1;
        clockHold.hold(main);
    } else if (frozenHeld.exchange(false)) {
        main[0x64] = savedPause;
        clockHold.release(main);
        panel::log_line(freezeWanted.load() ? "World freeze released: online or outside gameplay" : "World freeze off");
        if (!allowed) freezeWanted.store(false);
    }
    ReleaseSRWLockExclusive(&freezeLock);
}
void __fastcall camera_tick(void *cameras, void *) {
    ++ticks;
    panel::game_frame();
    BYTE *vp = viewport(cameras);
    void *camera = vp ? at<void *>(vp, 4) : nullptr;
    if (camera != target.load()) {
        target.store(camera);
        cameraClass.store(camera ? engine::class_name(camera) : "");
        AcquireSRWLockExclusive(&lock);
        shared.haveView = shared.haveProj = false;
        ReleaseSRWLockExclusive(&lock);
    }
    gameplayNow.store(camera != nullptr);
    const bool isOnline = online();
    onlineNow.store(isOnline);
    apply_freeze(camera && !isOnline);
    {
        PERF_SCOPE(perf::parts.pose); // "game_tick" in the perf line
        engine::game_tick(frozenHeld.load(), frozenHeld.load() || overrideOn.load() || panel::panel_open() || panel::capture_screen_active()); // characters, filters and placement, on the game thread
    }
    originalTick(cameras);
    // While the engine is paused 0x9ae590 keeps the previous view (0x9ae696); motion blur would read the photo
    // camera's moves as motion, so the previous view follows the current one.
    if (vp && overrideOn.load() && at<void *>(vp, 4)) memcpy(vp + 0x110, vp + 0x90, 64);
}

// ---- Unit render ----
extern "C" {
volatile LONG rerev_photo_render_skips;
bool rerev_photo_skip_unit(const void *unit) {
    PERF_SCOPE(perf::parts.renderUnits); // "render_skip"
    return engine::skip_unit(unit);
}
}
// Replaces 0x4b7360 (`mov eax,[ecx]; jmp [eax+0x2c]`); render slots take one argument (ret 4, 0xba0914).
__asm__(R"(
.text
.globl _rerev_photo_unit_render
_rerev_photo_unit_render:
    cmpl $0, _rerev_photo_render_skips
    je 1f
    pushl %ecx
    pushl %edx
    pushl %ecx
    call _rerev_photo_skip_unit
    addl $4, %esp
    popl %edx
    popl %ecx
    testb %al, %al
    jz 1f
    ret $4
1:
    movl (%ecx), %eax
    jmp *0x2c(%eax)
)");
extern "C" void rerev_photo_unit_render();


bool patch_jump(uintptr_t site, const void *destination) {
    BYTE patch[5] = {0xe9};
    const int32_t rel = int32_t((uintptr_t)destination - (site + 5));
    memcpy(patch + 1, &rel, 4);
    DWORD old, ignored;
    if (!VirtualProtect((void *)site, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void *)site, patch, 5);
    FlushInstructionCache(GetCurrentProcess(), (void *)site, 5);
    VirtualProtect((void *)site, 5, old, &ignored);
    return true;
}

typedef float *(THISCALL *LookAt)(float *, const float *, const float *, const float *);
void engine_look_at(float *out, const photo::Pose &pose) {
    const float eye[4] = {pose.eye.x, pose.eye.y, pose.eye.z, 0}, at[4] = {pose.target.x, pose.target.y, pose.target.z, 0},
                up[4] = {pose.up.x, pose.up.y, pose.up.z, 0};
    ((LookAt)kLookAt)(out, eye, at, up);
}
}

void install() {
    static const unsigned char tickBytes[] = {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0, 0x81, 0xec, 0x04, 0x01, 0x00, 0x00};
    static const unsigned char lookAtBytes[] = {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0, 0x83, 0xec, 0x40, 0x8b, 0x45, 0x08};
    static const unsigned char renderBytes[] = {0x8b, 0x01, 0xff, 0x60, 0x2c, 0xcc};
    tickHook = image_has(kCameraVtable + 6 * 4, 4) && at<uintptr_t>((const void *)kCameraVtable, 6 * 4) == kCameraTick && bytes_match(kCameraTick, tickBytes, sizeof tickBytes) &&
               MH_CreateHook((void *)kCameraTick, (void *)camera_tick, (void **)&originalTick) == MH_OK &&
               MH_QueueEnableHook((void *)kCameraTick) == MH_OK;
    // The photo camera needs the tick (target camera) and the game's look-at.
    cameraHooks = tickHook && bytes_match(kLookAt, lookAtBytes, sizeof lookAtBytes) && hook_pair<0>() && hook_pair<1>() &&
                  hook_pair<2>() && hook_pair<3>();
    if (MH_ApplyQueued() != MH_OK) tickHook = cameraHooks = false;
    renderHook = bytes_match(kUnitRender, renderBytes, sizeof renderBytes) && patch_jump(kUnitRender, (void *)rerev_photo_unit_render);
    panel::log_line(tickHook ? "Camera system hook ready" : "Camera system site differs; freeze and photo camera disabled");
    panel::log_line(cameraHooks ? "Camera getter hooks ready" : "Camera getter sites differ; photo camera disabled");
    panel::log_line(renderHook ? "Unit render hook ready" : "Unit render site differs; HUD and character hiding disabled");
}


Status status() {
    return {cameraHooks, tickHook, renderHook, gameplayNow.load(), onlineNow.load(), frozenHeld.load(), overrideOn.load(),
            ticks.load(), viewHits.load(), projHits.load(), target.load(), cameraClass.load()};
}

void request_freeze(bool on) {
    freezeWanted.store(on && tickHook);
    // Release at once from any thread, in case the camera tick does not run while the engine is paused.
    BYTE *main = va<BYTE *>(kMain);
    if (on || !main) return;
    AcquireSRWLockExclusive(&freezeLock);
    if (frozenHeld.exchange(false)) {
        main[0x64] = savedPause;
        clockHold.release(main);
        panel::log_line("World freeze off");
    }
    ReleaseSRWLockExclusive(&freezeLock);
}

bool game_pose(photo::Pose &out) {
    if (!cameraHooks || !gameplayNow.load()) return false;
    float view[16], proj[16];
    AcquireSRWLockShared(&lock);
    const bool have = shared.haveView && shared.haveProj;
    memcpy(view, shared.gameView, sizeof view);
    memcpy(proj, shared.gameProj, sizeof proj);
    ReleaseSRWLockShared(&lock);
    float rebuilt[16];
    if (!have || !photo::pose_from_matrices(view, proj, 100, out)) return false;
    // The decode assumes the right-handed row-vector look-at; the game's own look-at must give the view back.
    engine_look_at(rebuilt, out);
    return photo::matrices_close(rebuilt, view, 1e-3f);
}

void set_override(bool on) {
    if (overrideOn.exchange(on && cameraHooks) == (on && cameraHooks)) return;
    char line[128];
    snprintf(line, sizeof line, "Photo camera %s: camera ticks %u, view overrides %u, projection overrides %u", on ? "on" : "off",
             ticks.load(), viewHits.load(), projHits.load());
    panel::log_line(line);
    if (!on) {
        AcquireSRWLockExclusive(&lock);
        shared.photoValid = false;
        ReleaseSRWLockExclusive(&lock);
    }
}

bool rendered_view(float *out) {
    AcquireSRWLockShared(&lock);
    const bool photo = overrideOn.load() && shared.photoValid, have = photo || shared.haveView;
    if (have) memcpy(out, photo ? shared.photoView : shared.gameView, sizeof shared.gameView);
    ReleaseSRWLockShared(&lock);
    return have;
}

void set_pose(const photo::Pose &pose) {
    float view[16];
    engine_look_at(view, pose);
    AcquireSRWLockExclusive(&lock);
    memcpy(shared.photoView, view, sizeof view);
    shared.photoFov = pose.fov;
    shared.photoValid = true;
    ReleaseSRWLockExclusive(&lock);
}

void set_render_skips(bool any) { InterlockedExchange(&rerev_photo_render_skips, any && renderHook); }
}
