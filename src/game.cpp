// Engine hooks for RERev Photo Mode. Addresses are for rerev.exe Steam 13298487; every site is byte-checked first.
//
// Camera: sCamera (*0x11e00b8, vtable 0x10c2a14) slot 6 = 0x9ae590 runs once a frame on the game thread and fills
//   each of its 8 viewports (sCamera + 0x30 + i * 0x190: +4 camera, +0x90 view, +0xd0 projection, +0x110 previous
//   view) through the camera's view (vtable +0x48) and projection (+0x4c) getters. Other code calls the same
//   getters directly, so the free camera overrides the getters of every uCamera class for the main viewport's
//   camera (viewport index *0x116c3e4, as Intel Map) and leaves every other camera alone.
// Freeze: sMain (*0x11e0534) +0x64 is the engine pause byte; with +0x60 (step count) zero it stops every sUnit move
//   line (0x9b4a50, 0x9b5070) while drawing continues. Only the engine's own capture tool sets it in retail code.
// HUD: the sUnit draw pass (0x9b4760) queues {unit, 0x4b7360}; 0x4b7360 is `mov eax,[ecx]; jmp [eax+0x2c]`, the
//   unit render call. While the HUD is hidden it returns at once for the screen UI classes in kHudDtis.
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "MinHook.h"
#include "game.h"
#include "lens.h"
#include "panel.h"
#include "view_math.h"

#define THISCALL __attribute__((thiscall))

namespace game {
namespace {
constexpr uintptr_t kImageBegin = 0x401000, kImageEnd = 0x400000 + 0xe1a000;
constexpr uintptr_t kCameraSystem = 0x11e00b8, kViewportIndex = 0x116c3e4, kMain = 0x11e0534;
constexpr uintptr_t kCameraTick = 0x9ae590, kCameraVtable = 0x10c2a14, kLookAt = 0x8f1f60, kUnitRender = 0x4b7360;
constexpr uintptr_t kGameSystem = 0x1169108, kNetSystem = 0x1169398, kSessionOwner = 0x11e0510, kSessionActive = 0x881cf0;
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
bool bytes_match(uintptr_t address, const unsigned char *bytes, size_t count) { return !memcmp((const void *)address, bytes, count); }
bool in_image(uintptr_t address) { return address >= kImageBegin && address < kImageEnd; }

// The DTI a class's vtable slot 4 returns (`mov eax, imm32; ret`), or 0.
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

// ---- Shared state ----
SRWLOCK lock = SRWLOCK_INIT;
struct Shared {
    float gameView[16], gameProj[16];
    bool haveGame;
    float freeView[16], freeFov;
    bool freeValid;
    Shot shot;
} shared{};
std::atomic<void *> target{};
std::atomic<bool> freeOn{}, freezeWanted{}, hideHud{}, frozenHeld{}, onlineNow{}, gameplayNow{}, decodeFailed{};
std::atomic<unsigned> ticks{}, viewHits{}, projHits{}, appliedShot{};
std::atomic<float> p00{};
std::atomic<const char *> cameraClass{""};
BYTE savedPause;
bool cameraHooks, tickHook, hudHook;

// ---- Getter hooks ----
typedef float *(THISCALL *Getter)(void *, float *);
Getter originalView[kGetterCount], originalProj[kGetterCount];

void on_view(float *m) {
    AcquireSRWLockExclusive(&lock);
    if (freeOn.load() && shared.freeValid) {
        memcpy(m, shared.freeView, sizeof shared.freeView);
        ++viewHits;
    } else {
        memcpy(shared.gameView, m, sizeof shared.gameView);
    }
    ReleaseSRWLockExclusive(&lock);
}
void on_proj(float *m) {
    AcquireSRWLockExclusive(&lock);
    if (freeOn.load() && shared.freeValid) {
        float shaped[16];
        memcpy(shaped, m, sizeof shaped);
        if (photo::projection_with_fov(shaped, shared.freeFov)) {
            p00.store(std::fabs(shaped[0]));
            const Shot s = shared.shot;
            bool okay = true;
            if (s.id) {
                okay = photo::aperture_projection(shaped, s.lensX, s.lensY, s.focusW);
                if (okay && s.grid > 1) okay = photo::tile_projection(shaped, photo::plain_grid(s.width, s.height, s.grid), s.tile, 0, 1, s.flipY);
                if (okay && s.width && s.height) photo::pixel_jitter(shaped, s.jitterX, s.jitterY, s.width, s.height);
                if (okay) appliedShot.store(s.id);
            }
            if (okay) {
                memcpy(m, shaped, sizeof shaped);
                ++projHits;
            }
        }
    } else {
        memcpy(shared.gameProj, m, sizeof shared.gameProj);
        shared.haveGame = true;
        p00.store(std::fabs(m[0]));
    }
    ReleaseSRWLockExclusive(&lock);
}
template<unsigned I> float *__fastcall view_hook(void *camera, void *, float *out) {
    float *result = originalView[I](camera, out);
    if (camera == target.load() && result) on_view(result);
    return result;
}
template<unsigned I> float *__fastcall proj_hook(void *camera, void *, float *out) {
    float *result = originalProj[I](camera, out);
    if (camera == target.load() && result) on_proj(result);
    return result;
}
template<unsigned I> bool hook_pair() {
    const GetterPair &g = kGetters[I];
    if (at<uintptr_t>((const void *)g.vtable, 0x48) != g.view || at<uintptr_t>((const void *)g.vtable, 0x4c) != g.proj ||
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
const char *class_name(const void *object) {
    const uintptr_t type = dti_of(object);
    const uintptr_t name = type ? at<uintptr_t>((const void *)type, 4) : 0;
    return in_image(name) ? (const char *)name : "?";
}
void apply_freeze(bool allowed) {
    BYTE *main = va<BYTE *>(kMain);
    if (!main) return;
    const bool want = freezeWanted.load() && allowed;
    if (want && !frozenHeld.load()) {
        savedPause = main[0x64];
        frozenHeld.store(true);
        panel::log_line("World freeze on (engine pause byte)");
    }
    if (want && main[0x64] != 1) main[0x64] = 1;
    if (!want && frozenHeld.load()) {
        main[0x64] = savedPause;
        frozenHeld.store(false);
        panel::log_line(freezeWanted.load() ? "World freeze released: online or outside gameplay" : "World freeze off");
        if (!allowed) freezeWanted.store(false);
    }
}
void __fastcall camera_tick(void *cameras, void *) {
    ++ticks;
    BYTE *vp = viewport(cameras);
    void *camera = vp ? at<void *>(vp, 4) : nullptr;
    if (camera != target.load()) {
        target.store(camera);
        cameraClass.store(camera ? class_name(camera) : "");
        if (!camera && freeOn.load()) stop_free_camera();
    }
    gameplayNow.store(camera != nullptr);
    const bool isOnline = online();
    onlineNow.store(isOnline);
    apply_freeze(camera && !isOnline);
    originalTick(cameras);
    // While the engine is paused 0x9ae590 keeps the previous view (0x9ae696); motion blur would read the free
    // camera's moves as motion, so the previous view follows the current one.
    if (vp && freeOn.load() && at<void *>(vp, 4)) memcpy(vp + 0x110, vp + 0x90, 64);
}

// ---- HUD ----
extern "C" {
volatile LONG rerev_photo_hide_hud;
bool rerev_photo_is_hud(const void *unit) {
    const uintptr_t type = dti_of(unit);
    if (!type) return false;
    for (uintptr_t base : kHudDtis)
        if (derives(type, base)) return true;
    return false;
}
}
// Replaces 0x4b7360 (`mov eax,[ecx]; jmp [eax+0x2c]`); render slots take one argument (ret 4, 0xba0914).
__asm__(R"(
.text
.globl _rerev_photo_unit_render
_rerev_photo_unit_render:
    cmpl $0, _rerev_photo_hide_hud
    je 1f
    pushl %ecx
    pushl %edx
    pushl %ecx
    call _rerev_photo_is_hud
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
}

void install() {
    static const unsigned char tickBytes[] = {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0, 0x81, 0xec, 0x04, 0x01, 0x00, 0x00};
    static const unsigned char lookAtBytes[] = {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0, 0x83, 0xec, 0x40, 0x8b, 0x45, 0x08};
    static const unsigned char renderBytes[] = {0x8b, 0x01, 0xff, 0x60, 0x2c, 0xcc};
    tickHook = at<uintptr_t>((const void *)kCameraVtable, 6 * 4) == kCameraTick && bytes_match(kCameraTick, tickBytes, sizeof tickBytes) &&
               MH_CreateHook((void *)kCameraTick, (void *)camera_tick, (void **)&originalTick) == MH_OK &&
               MH_QueueEnableHook((void *)kCameraTick) == MH_OK;
    // The free camera needs the tick (target camera) and the game's look-at.
    cameraHooks = tickHook && bytes_match(kLookAt, lookAtBytes, sizeof lookAtBytes) && hook_pair<0>() && hook_pair<1>() &&
                  hook_pair<2>() && hook_pair<3>();
    if (MH_ApplyQueued() != MH_OK) tickHook = cameraHooks = false;
    hudHook = bytes_match(kUnitRender, renderBytes, sizeof renderBytes) && patch_jump(kUnitRender, (void *)rerev_photo_unit_render);
    panel::log_line(tickHook ? "Camera system hook ready" : "Camera system site differs; freeze and free camera disabled");
    panel::log_line(cameraHooks ? "Camera getter hooks ready" : "Camera getter sites differ; free camera disabled");
    panel::log_line(hudHook ? "HUD hook ready" : "Unit render site differs; HUD hiding disabled");
}

Status status() {
    return {cameraHooks, tickHook, hudHook, gameplayNow.load(), onlineNow.load(), frozenHeld.load(), freeOn.load(),
            decodeFailed.load(), ticks.load(), viewHits.load(), projHits.load(), cameraClass.load()};
}

void request_freeze(bool on) {
    freezeWanted.store(on && tickHook);
    // Release at once from any thread, in case the camera tick does not run while the engine is paused.
    BYTE *main = va<BYTE *>(kMain);
    if (!on && main && frozenHeld.exchange(false)) {
        main[0x64] = savedPause;
        panel::log_line("World freeze off");
    }
}
void set_hud_hidden(bool on) {
    hideHud.store(on && hudHook);
    InterlockedExchange(&rerev_photo_hide_hud, on && hudHook);
}
bool hud_hidden() { return hideHud.load(); }

typedef float *(THISCALL *LookAt)(float *, const float *, const float *, const float *);
static void engine_look_at(float *out, const photo::Pose &pose) {
    const float eye[4] = {pose.eye.x, pose.eye.y, pose.eye.z, 0}, at[4] = {pose.target.x, pose.target.y, pose.target.z, 0},
                up[4] = {pose.up.x, pose.up.y, pose.up.z, 0};
    ((LookAt)kLookAt)(out, eye, at, up);
}

bool start_free_camera(photo::Pose &seed) {
    if (!cameraHooks || !gameplayNow.load()) return false;
    float view[16], proj[16];
    AcquireSRWLockShared(&lock);
    const bool have = shared.haveGame;
    memcpy(view, shared.gameView, sizeof view);
    memcpy(proj, shared.gameProj, sizeof proj);
    ReleaseSRWLockShared(&lock);
    float rebuilt[16];
    const bool decoded = have && photo::pose_from_matrices(view, proj, 100, seed);
    if (decoded) engine_look_at(rebuilt, seed);
    // The decode assumes the right-handed row-vector look-at; the game's own look-at must give the view back.
    if (!decoded || !photo::matrices_close(rebuilt, view, 1e-3f)) {
        decodeFailed.store(true);
        panel::log_line("Free camera refused: the game view does not decode to a look-at pose");
        return false;
    }
    decodeFailed.store(false);
    set_free_pose(seed);
    freeOn.store(true);
    panel::log_line("Free camera on");
    return true;
}
void stop_free_camera() {
    if (!freeOn.exchange(false)) return;
    char line[128];
    snprintf(line, sizeof line, "Free camera off: camera ticks %u, view overrides %u, projection overrides %u",
             ticks.load(), viewHits.load(), projHits.load());
    panel::log_line(line);
    AcquireSRWLockExclusive(&lock);
    shared.freeValid = false;
    shared.shot = {};
    ReleaseSRWLockExclusive(&lock);
    panel::log_line("Free camera off");
}
void set_free_pose(const photo::Pose &pose) {
    float view[16];
    engine_look_at(view, pose);
    AcquireSRWLockExclusive(&lock);
    memcpy(shared.freeView, view, sizeof view);
    shared.freeFov = pose.fov;
    shared.freeValid = true;
    ReleaseSRWLockExclusive(&lock);
}

void set_shot(const Shot &shot) {
    AcquireSRWLockExclusive(&lock);
    shared.shot = shot;
    ReleaseSRWLockExclusive(&lock);
}
unsigned applied_shot() { return appliedShot.load(); }
float projection_p00() { return p00.load(); }
}
