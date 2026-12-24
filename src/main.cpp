// RERev Photo Mode: RE5 Photo Mode's panel, cameras and photo pipeline on Resident Evil Revelations Steam 13298487
// (without portrait lighting and poses). This file is the glue: settings, keyboard, mouse and pad input, the game,
// free and fixed cameras, world freeze, HUD and character visibility, and the panel API the RE5 layer calls.
#include <windows.h>
#include <d3d9.h>
#include <dinput.h>
#include <xinput.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include "MinHook.h"
#include "camera_slots.h"
#include "engine.h"
#include "engine_filters.h"
#include "frame_input.h"
#include "game.h"
#include "grade_presets.h"
#include "ini_text.h"
#include "key_defaults.h"
#include "modes.h"
#include "panel.h"
#include "panel_internal.h"
#include "perf.h"

extern const char *const kVersion = "1.1.0";
static char iniPath[MAX_PATH], logPath[MAX_PATH];
static std::atomic<bool> verboseLog{};

static void log(const char *format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (FILE *f = fopen(logPath, "ab")) {
        fprintf(f, "[%lu] %s\r\n", GetTickCount(), line);
        fclose(f);
    }
}

// ---- Settings ----
static int keys[photo::keyCount];
static photo::Settings settings;
static bool showFrozenHud;

static int read_key(const char *name, int fallback) {
    char text[32];
    GetPrivateProfileStringA("Keys", name, "", text, sizeof text, iniPath);
    const int key = photo::parse_key(text);
    return key ? key : fallback;
}
// A [Keys] section from another layout (0.1.x of this mod, or none) is replaced once with the defaults.
static bool reset_old_key_layout() {
    char layout[24];
    GetPrivateProfileStringA("Keys", "Layout", "", layout, sizeof layout, iniPath);
    if (!strcmp(layout, photo::keyLayout)) return true;
    bool written = WritePrivateProfileStringA("Keys", nullptr, nullptr, iniPath) != FALSE;
    for (const auto &entry : photo::keyDefaults) {
        char text[24];
        written &= WritePrivateProfileStringA("Keys", entry.ini, photo::key_text(entry.key, text, sizeof text), iniPath) != FALSE;
    }
    written &= WritePrivateProfileStringA("Keys", "Layout", photo::keyLayout, iniPath) != FALSE;
    log(written ? "[Keys] layout '%s' replaced with the %s defaults" : "[Keys] layout '%s' could not be replaced; %s defaults used",
        layout, photo::keyLayout);
    return false;
}
static float read_setting(const char *name, float fallback, float min, float max, const char *section = "Camera") {
    char value[32], *end;
    GetPrivateProfileStringA(section, name, "", value, sizeof value, iniPath);
    const float n = strtof(value, &end);
    return end != value && *end == '\0' && n >= min && n <= max ? n : fallback;
}
static int read_int(const char *section, const char *name, int fallback, int min, int max) {
    return int(read_setting(name, float(fallback), float(min), float(max), section));
}
static photo::Grade read_grade(const char *section) {
    return photo::grade_from_ini([section](const char *name) {
        char value[32];
        GetPrivateProfileStringA(section, name, "", value, sizeof value, iniPath);
        return std::string(value);
    });
}
static void load_settings() {
    for (size_t i = 0; i < photo::keyCount; ++i) keys[i] = photo::keyDefaults[i].key;
    if (reset_old_key_layout())
        for (size_t i = 0; i < photo::keyCount; ++i) keys[i] = read_key(photo::keyDefaults[i].ini, keys[i]);
    settings.speed = read_setting("MoveSpeed", settings.speed, 1, 20000);
    settings.fast = read_setting("FastMultiplier", settings.fast, 1, 20);
    settings.sensitivity = read_setting("MouseDegreesPerUnit", settings.sensitivity, 0.001f, 2);
    settings.rollRate = read_setting("RollDegreesPerSecond", settings.rollRate, 1, 360);
    settings.fovRate = read_setting("FOVDegreesPerSecond", settings.fovRate, 1, 180);
    settings.zoomStep = read_setting("ZoomSpeed", settings.zoomStep, 0.02f, 0.8f);
    settings.zoomSmoothing = read_setting("ZoomSmoothing", settings.zoomSmoothing, 0.015f, 1.0f);
    settings.padDeadzone = read_setting("PadDeadzone", settings.padDeadzone, 0, 0.8f);
    settings.padSensitivity = read_setting("PadSensitivity", settings.padSensitivity, 15, 360);
    settings.invertPadY = read_setting("PadInvertY", 0, 0, 1) != 0;
    settings.initialFov = read_setting("InitialFOV", settings.initialFov, 0, 150);
    const float minFov = read_setting("MinFOV", settings.minFov, 5, 150), maxFov = read_setting("MaxFOV", settings.maxFov, 5, 150);
    if (minFov < maxFov) settings.minFov = minFov, settings.maxFov = maxFov;
    showFrozenHud = GetPrivateProfileIntA("UI", "ShowHUD", 0, iniPath) != 0;
#ifdef PHOTO_MODE_DEVELOPER
    verboseLog.store(GetPrivateProfileIntA("Debug", "VerboseLog", 0, iniPath) != 0);
    // [Debug] PerfLog=1: "perf" and "perf_state" lines every 10 s (perf.h).
    perf::enabled = GetPrivateProfileIntA("Debug", "PerfLog", 0, iniPath) != 0;
    if (perf::enabled) {
        HMODULE self = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&perf::moduleBase), &self))
            perf::moduleBase = uintptr_t(self);
    }
#endif
}
static photo::TileSettings read_capture_settings() {
    photo::TileSettings s;
    s.grid = unsigned(read_int("Capture", "Grid", 1, 1, 3)); // screen resolution unless chosen: a plain photo needs no freeze
    s.samples = unsigned(read_int("Capture", "Samples", int(s.samples), 1, 8));
    if (s.samples != 1 && s.samples != 4 && s.samples != 8) s.samples = 1;
    s.downsample = read_int("Capture", "Downsample", 0, 0, 1) != 0;
#ifdef PHOTO_MODE_DEVELOPER
    s.rawTiles = read_int("Capture", "RawTiles", 0, 0, 1) != 0;
    s.diagnostics = read_int("Capture", "Diagnostics", 0, 0, 1) != 0;
#endif
    s.lensMode = read_int("Capture", "LensMode", 0, 0, 2) == photo::TileSettings::Tiles ? photo::TileSettings::Tiles : photo::TileSettings::Fast;
    s.lensHighQuality = read_int("Capture", "LensHighQuality", 0, 0, 1) != 0;
    s.regionX = read_setting("RegionX", s.regionX, 0, 1, "Capture");
    s.regionY = read_setting("RegionY", s.regionY, 0, 1, "Capture");
    s.regionWidth = read_setting("RegionWidth", s.regionWidth, 0.05f, 1, "Capture");
    s.regionHeight = read_setting("RegionHeight", s.regionHeight, 0.05f, 1, "Capture");
    return s;
}
static panel::PanelLayout read_layout() {
    panel::PanelLayout l;
    l.x = read_int("UI", "WindowX", l.x, -10000, 10000);
    l.y = read_int("UI", "WindowY", l.y, -10000, 10000);
    l.width = read_int("UI", "WindowWidth", l.width, 300, 4000);
    l.height = read_int("UI", "WindowHeight", l.height, 200, 4000);
    l.collapsed = read_int("UI", "Collapsed", 0, 0, 1);
    l.tab = read_int("UI", "Tab", 0, 0, 1);
    l.fit = read_int("UI", "FitHeight", 1, 0, 1);
    l.right = read_int("UI", "RightEdge", 1, 0, 1);
    l.guide = read_int("UI", "Guide", 0, 0, 3);
    l.aspect = read_int("UI", "Aspect", 0, 0, 6);
    l.horizon = read_int("UI", "Horizon", 0, 0, 1);
    l.frameOffset = read_int("UI", "FrameOffset", 0, -100, 100);
    l.sections = read_int("UI", "Sections", l.sections, 0, 0xffff);
    l.status = read_int("UI", "Status", 1, 0, 1);
    l.statusCorner = read_int("UI", "StatusCorner", 0, 0, 3);
    l.statusAlpha = read_int("UI", "StatusAlpha", 70, 10, 100);
    l.liveDof = read_int("UI", "LiveDOF", 1, 0, 1);
    l.dofDelayMs = read_int("UI", "DOFPreviewDelayMs", 1000, 0, 3000);
    l.shutter = read_int("UI", "ShutterSound", 1, 0, 1);
    l.shutterVolume = read_int("UI", "ShutterVolume", 60, 0, 100);
    l.shutterKind = read_int("UI", "ShutterKind", 0, 0, 1);
    l.autoFreeze = read_int("UI", "AutoFreeze", 0, 0, 1);
    l.autoFree = read_int("UI", "AutoFreeCamera", 0, 0, 1);
    return l;
}
static photo::DofSettings read_dof() {
    photo::DofSettings d;
    d.focus = read_setting("Focus", d.focus, photo::minFocus, photo::maxFocus, "DOF");
    d.fNumber = read_setting("FNumber", d.fNumber, photo::minFNumber, photo::maxFNumber, "DOF");
    d.boost = read_setting("BlurMultiplier", d.boost, 0, photo::maxBoost, "DOF");
    d.focusMode = read_int("DOF", "FocusMode", d.focusMode, 0, 2);
    d.trackPoint = read_int("DOF", "TrackPoint", d.trackPoint, 0, 3);
    d.method = read_int("DOF", "Method", 0, 0, 2);
    d.bokeh.shape = read_int("DOF", "BokehShape", 0, 0, 7);
    d.bokeh.blades = read_int("DOF", "Blades", 5, 5, 9);
    d.bokeh.rotation = read_setting("BladeRotation", 0, 0, 360, "DOF");
    d.bokeh.roundness = read_setting("BladeRoundness", 0, 0, 1, "DOF");
    d.bokeh.squeeze = read_setting("Anamorphic", 1, 1, 2, "DOF");
    d.bokeh.squeezeAngle = read_setting("AnamorphicAngle", 0, 0, 180, "DOF");
    d.bokeh.fringe = read_setting("Fringe", 0, -1, 1, "DOF");
    d.bokeh.swirl = read_setting("Swirl", 0, 0, 1, "DOF");
    d.bokeh.highlight = read_setting("HighlightBoost", 0, 0, 1, "DOF");
    return d;
}

// ---- Input ----
static bool focused() { return panel::game_in_front(); }
static photo::KeySnapshot gameKeys;
static bool down(const char *name) {
    const int key = keys[photo::key_index(name)];
    const auto read = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    return photo::binding_down(key, gameKeys.down(key, read), gameKeys.down(VK_SHIFT, read),
                               photo::has_shift_variant(keys, photo::keyCount, key & 0xff));
}
static bool pressed(const char *name, bool allow) {
    static bool held[photo::keyCount];
    const size_t index = photo::key_index(name);
    const bool now = down(name);
    const bool edge = now && !held[index];
    held[index] = now;
    return edge && allow;
}

enum class ReleaseInput { None, Escape, FocusLost };
static std::atomic<ReleaseInput> releaseInput{};
static std::atomic<bool> captureInput{}, sessionClosing{};
static std::atomic<photo::View> view{photo::View::Native};
static std::atomic<int> mouseX{}, mouseY{}, wheelDelta{};

static bool input_captured(bool mouse) {
    if (!focused()) return false;
    if ((mouse ? panel::holds_mouse() : panel::holds_keyboard()) || panel::hold_capture_pose()) return true;
    return captureInput.load() && view.load() == photo::View::Free;
}

// The game reads keyboard and mouse through DirectInput 8. The free camera takes them; the open panel takes them
// while the cursor is over it or a text field is typed in. Windows shares one device vtable; Wine gives the keyboard
// and the mouse their own, so each distinct GetDeviceState / GetDeviceData is hooked with its own original.
typedef HRESULT(WINAPI *StateFn)(IDirectInputDevice8A *, DWORD, LPVOID);
typedef HRESULT(WINAPI *DataFn)(IDirectInputDevice8A *, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
static StateFn originalState[2];
static DataFn originalData[2];
static bool is_mouse(IDirectInputDevice8A *device) {
    static IDirectInputDevice8A *known[8];
    static bool mouse[8];
    static unsigned count;
    for (unsigned i = 0; i < count; ++i)
        if (known[i] == device) return mouse[i];
    DIDEVCAPS caps{};
    caps.dwSize = sizeof caps;
    const bool result = SUCCEEDED(device->GetCapabilities(&caps)) && GET_DIDEVICE_TYPE(caps.dwDevType) == DI8DEVTYPE_MOUSE;
    if (count < 8) known[count] = device, mouse[count++] = result;
    return result;
}
static void add_mouse(LONG x, LONG y, LONG z) {
    if (!captureInput.load() || view.load() != photo::View::Free || !focused()) return;
    const auto route = panel::camera_route(true);
    if (route.look) mouseX += std::clamp<LONG>(x, -2048, 2048), mouseY += std::clamp<LONG>(y, -2048, 2048);
    if (route.wheel) wheelDelta += std::clamp<LONG>(z, -1200, 1200);
}
template<unsigned I> HRESULT WINAPI input_state(IDirectInputDevice8A *d, DWORD size, LPVOID data) {
    const HRESULT hr = originalState[I](d, size, data);
    if (FAILED(hr) || !data) return hr;
    const bool mouse = size != 256 && is_mouse(d); // 256 bytes: a keyboard; DIMOUSESTATE(2) is 16 or 20
    if (mouse && size >= sizeof(DIMOUSESTATE)) {
        const auto *m = (const DIMOUSESTATE *)data;
        add_mouse(m->lX, m->lY, m->lZ);
    }
    if (input_captured(mouse)) memset(data, 0, size);
    return hr;
}
template<unsigned I>
HRESULT WINAPI input_data(IDirectInputDevice8A *d, DWORD size, LPDIDEVICEOBJECTDATA data, LPDWORD count, DWORD flags) {
    const HRESULT hr = originalData[I](d, size, data, count, flags);
    if (FAILED(hr) || !count) return hr;
    const bool mouse = is_mouse(d);
    if (mouse && data && size >= sizeof(DIDEVICEOBJECTDATA) && !(flags & DIGDD_PEEK))
        for (DWORD i = 0; i < *count; ++i) {
            const auto &e = *(const DIDEVICEOBJECTDATA *)((const BYTE *)data + i * size);
            const LONG v = (LONG)e.dwData;
            add_mouse(e.dwOfs == DIMOFS_X ? v : 0, e.dwOfs == DIMOFS_Y ? v : 0, e.dwOfs == DIMOFS_Z ? v : 0);
        }
    if (input_captured(mouse)) *count = 0;
    return hr;
}
static bool install_input() {
    IDirectInput8A *di = nullptr;
    if (FAILED(DirectInput8Create(GetModuleHandle(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A, (void **)&di, nullptr)))
        return false;
    IDirectInputDevice8A *keyboard = nullptr, *mouse = nullptr;
    bool okay = SUCCEEDED(di->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr)) && SUCCEEDED(di->CreateDevice(GUID_SysMouse, &mouse, nullptr));
    if (okay) {
        void **k = *(void ***)keyboard, **m = *(void ***)mouse;
        const bool shared = k[9] == m[9] && k[10] == m[10];
        okay = MH_CreateHook(k[9], (void *)input_state<0>, (void **)&originalState[0]) == MH_OK &&
               MH_CreateHook(k[10], (void *)input_data<0>, (void **)&originalData[0]) == MH_OK &&
               MH_QueueEnableHook(k[9]) == MH_OK && MH_QueueEnableHook(k[10]) == MH_OK;
        if (okay && !shared)
            okay = (m[9] == k[9] || (MH_CreateHook(m[9], (void *)input_state<1>, (void **)&originalState[1]) == MH_OK &&
                                     MH_QueueEnableHook(m[9]) == MH_OK)) &&
                   (m[10] == k[10] || (MH_CreateHook(m[10], (void *)input_data<1>, (void **)&originalData[1]) == MH_OK &&
                                       MH_QueueEnableHook(m[10]) == MH_OK));
        log("DirectInput keyboard and mouse %s", shared ? "share their functions" : "have their own functions (both hooked)");
    }
    if (keyboard) keyboard->Release();
    if (mouse) mouse->Release();
    di->Release();
    return okay && MH_ApplyQueued() == MH_OK;
}

// The pad: XInputGetState of the game's XINPUT1_3 is hooked. The photo mode reads player 1 there and the game gets
// an idle pad while the free camera, a Back chord or a photo holds it (Intel Map's own hook may sit below this one).
typedef DWORD(WINAPI *XInputStateFn)(DWORD, XINPUT_STATE *);
static XInputStateFn originalXInput;
static SRWLOCK padLock = SRWLOCK_INIT;
static XINPUT_GAMEPAD padSeen{};
static DWORD padSeenAt;
static std::atomic<bool> padHeld{}; // the photo mode has the pad this frame
static DWORD WINAPI xinput_state(DWORD user, XINPUT_STATE *state) {
    const DWORD result = originalXInput(user, state);
    if (user != 0 || result != ERROR_SUCCESS || !state) return result;
    AcquireSRWLockExclusive(&padLock);
    padSeen = state->Gamepad;
    padSeenAt = GetTickCount();
    ReleaseSRWLockExclusive(&padLock);
    if (padHeld.load() && focused()) state->Gamepad = {};
    return result;
}
static bool install_pad() {
    HMODULE xinput = GetModuleHandleA("xinput1_3.dll");
    void *target = xinput ? (void *)GetProcAddress(xinput, "XInputGetState") : nullptr;
    return target && MH_CreateHook(target, (void *)xinput_state, (void **)&originalXInput) == MH_OK &&
           MH_EnableHook(target) == MH_OK;
}
static XINPUT_GAMEPAD photoPad{};
static WORD padChordHeld;
static bool padConnected, padChordActive, padBackOnly;
static unsigned poll_pad(bool allow) {
    AcquireSRWLockShared(&padLock);
    const XINPUT_GAMEPAD state = padSeen;
    const bool connected = padSeenAt && GetTickCount() - padSeenAt < 500;
    ReleaseSRWLockShared(&padLock);
    if (connected != padConnected) {
        log(connected ? "XInput player 1 seen" : "XInput player 1 not seen");
        padConnected = connected;
    }
    photoPad = allow && connected ? state : XINPUT_GAMEPAD{};
    const WORD buttons = connected ? photo::pad::with_triggers(state.wButtons, state.bLeftTrigger, state.bRightTrigger) : 0;
    const bool freeCamera = view.load() == photo::View::Free && captureInput.load();
    const unsigned actions = photo::pad_actions(padChordHeld, buttons, allow && connected, freeCamera);
    const bool preview = photo::pad_preview(buttons, allow && connected, freeCamera);
    panel::pad_preview(preview);
    padChordHeld = buttons;
    padChordActive = allow && connected &&
                     photo::pad_chord_active(padChordActive, buttons, actions | preview | photo::pad_layer_held(buttons));
    padBackOnly = allow && connected && photo::pad_map_only(padChordActive, buttons);
    padHeld.store(allow && ((freeCamera && !padBackOnly) || padChordActive || panel::hold_capture_pose()));
    static constexpr struct { unsigned pad; panel::Action panel; } map[] = {
        {photo::PadCycle, panel::CycleCamera}, {photo::PadRelease, panel::ReleaseCamera}, {photo::PadFreeze, panel::Freeze},
        {photo::PadHud, panel::Hud}, {photo::PadReset, panel::PadReset}, {photo::PadShutter, panel::Shutter},
        {photo::PadTab, panel::SwitchTab}, {photo::PadCollapse, panel::Collapse}, {photo::PadCameraNext, panel::CameraNext},
        {photo::PadCameraPrevious, panel::CameraPrevious}, {photo::PadHideSelf, panel::HideSelf},
        {photo::PadHidePartner, panel::HidePartner}, {photo::PadPanel, panel::Panel}, {photo::PadCameraSave, panel::CameraSave}};
    unsigned out = 0;
    for (const auto &entry : map)
        if (actions & entry.pad) out |= entry.panel;
    return out;
}

// ---- Cameras, freeze, HUD and characters (render thread, once a frame before the panel) ----
static photo::Camera camera;
static bool activeCamera, frozen;
static photo::Pose currentGameplayPose{}, frozenGameplayPose{};
static std::atomic<unsigned> panelActions{};
static bool liveHudHidden;
static std::atomic<bool> hudHidden{}, selfHidden{}, partnerHidden{}, selfWeaponHidden{}, partnerWeaponHidden{}, lightHidden{};
static SRWLOCK panelLock = SRWLOCK_INIT;
static panel::State panelState{};
static photo::Settings panelSettings;
static bool pendingSettings, pendingFovApply;
static std::atomic<bool> settingsQueued{}, slotPending{};
static photo::Pose slotPose;
static float slotFov, slotReference;
static double lastCameraTime;

static void change_view(photo::View next, const char *reason) {
    const photo::View previous = view.exchange(next);
    if (previous == next) return;
    if (next == photo::View::Native) activeCamera = false;
    captureInput.store(next == photo::View::Free);
    mouseX = mouseY = wheelDelta = 0;
    game::set_override(next != photo::View::Native);
    const char *names[] = {"game", "free", "fixed"};
    log("Camera view %s -> %s (%s)", names[int(previous)], names[int(next)], reason);
}
static bool photo_feature_active() {
    return view.load() != photo::View::Native || frozen || hudHidden.load();
}
static void clear_character_hiding(const char *reason) {
    if (selfHidden.exchange(false) | partnerHidden.exchange(false) | selfWeaponHidden.exchange(false) |
        partnerWeaponHidden.exchange(false) | lightHidden.exchange(false))
        log("Character visibility restored (%s)", reason);
}

static void apply_pending_settings() {
    if (!settingsQueued.load(std::memory_order_acquire)) return;
    AcquireSRWLockExclusive(&panelLock);
    settingsQueued.store(false, std::memory_order_relaxed);
    if (pendingSettings) {
        const bool fovEdited = pendingFovApply || panelSettings.initialFov != settings.initialFov;
        pendingFovApply = false;
        settings = panelSettings;
        if (activeCamera) {
            if (fovEdited && settings.initialFov > 0) camera.set_fov(settings.initialFov);
            const float minimum = panel::zoom_fov_limit(settings);
            camera.fov = std::clamp(camera.fov, minimum, settings.maxFov);
            camera.targetFov = std::clamp(camera.targetFov, minimum, settings.maxFov);
        }
        pendingSettings = false;
    }
    ReleaseSRWLockExclusive(&panelLock);
}

static void update_camera(bool gameplay, bool focus) {
    auto cameraSettings = settings;
    cameraSettings.minFov = panel::zoom_fov_limit(settings);
    photo::Pose enginePose{};
    const bool engineValid = gameplay && game::game_pose(enginePose);
    if (engineValid && !frozen) currentGameplayPose = enginePose;
    constexpr unsigned mask = panel::Free | panel::Fixed | panel::ResetCamera | panel::PadReset | panel::CycleCamera | panel::ReleaseCamera;
    const unsigned ui = panelActions.fetch_and(~mask);
    const bool typing = panel::typing();
    const bool freeKey = pressed("FreeCamera", focus), fixedKey = pressed("FixedCamera", focus);
    const bool resetKey = pressed("ResetCamera", focus && !typing); // Home also moves a text cursor
    const bool hold = panel::hold_capture_pose();
    const bool resetRequested = !hold && (resetKey || (ui & (panel::ResetCamera | panel::PadReset)));
    const bool cycleKey = pressed("CameraCycle", focus && !typing), releaseKey = pressed("CameraRelease", focus && !typing);
    static bool rightHeld; // a right-button press outside the open panel starts looking around: the free camera
    const bool rightDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    const bool rightDrag = rightDown && !rightHeld && focus && panel::capturing() && panel::camera_route(focus).look;
    rightHeld = rightDown;
    const auto command = photo::camera_command_for(releaseKey || (ui & panel::ReleaseCamera), cycleKey || (ui & panel::CycleCamera),
                                                   freeKey || (ui & panel::Free), fixedKey || (ui & panel::Fixed), rightDrag);
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    const double time = double(counter.QuadPart) / double(frequency.QuadPart);
    const float seconds = lastCameraTime ? float(time - lastCameraTime) : 0;
    lastCameraTime = time;

    if (activeCamera && !gameplay) change_view(photo::View::Native, "gameplay camera gone");
    const auto next = hold ? view.load() : photo::camera_command(view, command);
    if (next != view.load()) {
        if (next == photo::View::Native) change_view(next, "release");
        else if (activeCamera || (engineValid && camera.seed(enginePose, cameraSettings))) {
            activeCamera = true;
            change_view(next, command == photo::CameraCommand::RightDrag ? "right drag" : "camera command");
        } else {
            log("Camera mode unavailable: %s", gameplay ? "the game view is not a look-at" : "no gameplay camera");
        }
    }
    if (slotPending.load() && !hold && gameplay) {
        // A saved camera: switch to the free camera (also while the world is frozen) and take its pose.
        slotPending.store(false);
        if (view.load() != photo::View::Free && (activeCamera || (engineValid && camera.seed(enginePose, cameraSettings)))) {
            activeCamera = true;
            change_view(photo::View::Free, "saved camera");
        }
        auto exact = cameraSettings;
        exact.initialFov = 0;
        if (activeCamera && view.load() == photo::View::Free && camera.seed(slotPose, exact)) {
            camera.set_fov(std::clamp(slotFov, cameraSettings.minFov, cameraSettings.maxFov));
            camera.referenceFov = std::clamp(slotReference, cameraSettings.minFov, cameraSettings.maxFov);
            log("Camera slot applied (eye %.1f %.1f %.1f, FOV %.1f)", slotPose.eye.x, slotPose.eye.y, slotPose.eye.z, camera.fov);
        } else log("Camera slot could not be applied");
    }
    if (!activeCamera) return;
    if (!hold) {
        camera.fov = std::max(camera.fov, cameraSettings.minFov);
        camera.targetFov = std::max(camera.targetFov, cameraSettings.minFov);
    }
    const int x = mouseX.exchange(0), y = mouseY.exchange(0), wheel = wheelDelta.exchange(0);
    if (resetRequested) {
        const bool reset = engineValid && camera.reset(enginePose, frozen ? &frozenGameplayPose : nullptr, cameraSettings);
        log("Camera reset %s", reset ? "applied" : "rejected");
    }
    const auto route = panel::camera_route(focus);
    if (view.load() == photo::View::Free && route.movement && command == photo::CameraCommand::None && !resetRequested && !hold) {
        photo::Input input{float(down("Forward") - down("Back")), float(down("Right") - down("Left")), float(down("Up") - down("Down")),
                           float(down("RollRight") - down("RollLeft")), float(down("WiderFOV") - down("NarrowerFOV")),
                           route.look ? std::clamp(x, -2048, 2048) : 0, route.look ? std::clamp(y, -2048, 2048) : 0, down("Fast")};
        input.wheel = route.wheel ? wheel / 120.0f : 0;
        if (route.pad && !(photoPad.wButtons & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_LEFT_SHOULDER))) { // Back or LB: chords
            input.forward += photo::stick_axis(photoPad.sThumbLY, settings.padDeadzone);
            input.right += photo::stick_axis(photoPad.sThumbLX, settings.padDeadzone);
            input.up += photo::pad_rise(photoPad.wButtons);
            input.roll += photo::pad_roll(photoPad.wButtons);
            input.fast |= (photoPad.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
            input.padX = photo::stick_axis(photoPad.sThumbRX, settings.padDeadzone);
            input.padY = photo::stick_axis(photoPad.sThumbRY, settings.padDeadzone);
            input.padZoom = (photoPad.bRightTrigger - photoPad.bLeftTrigger) / 255.0f;
        }
        camera.step(input, seconds, cameraSettings);
    }
    game::set_pose(camera.pose());
}

static photo::Unavailable camera_reason(bool gameplay) {
    if (!game::status().cameraHooks) return photo::Unavailable::Hooks;
    return gameplay ? photo::Unavailable::None : photo::Unavailable::NoCamera;
}
static photo::Unavailable freeze_reason(bool gameplay, bool online) {
    if (!game::status().tickHook) return photo::Unavailable::Hooks;
    if (!gameplay) return photo::Unavailable::NoCamera;
    return online ? photo::Unavailable::SoloOnly : photo::Unavailable::None;
}

// What the unit render call skips; again right after the panel's Present work, which starts and ends photos.
static void publish_hidden() {
    engine::set_hidden({selfHidden.load(), selfWeaponHidden.load(), partnerHidden.load(), partnerWeaponHidden.load(),
                        hudHidden.load() || panel::suppress_capture_hud(),
                        // No motion blur in any photo: the free / fixed camera or the frozen world, and every render of a capture.
                        view.load() != photo::View::Native || frozen || panel::capture_skips_motion_blur(), lightHidden.load()});
}

static void frame_update() {
    gameKeys.next_frame();
    apply_pending_settings();
    const bool focus = focused();
    if (!focus) panel::release_camera_input(true);
    else if (!panel::capturing() && (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) panel::release_camera_input(false);
    const auto released = releaseInput.exchange(ReleaseInput::None);
    // Escape releases the camera; losing focus keeps the framing as the fixed camera.
    if (released == ReleaseInput::Escape && view.load() == photo::View::Free) change_view(photo::View::Native, "Escape released input");
    if (released == ReleaseInput::FocusLost && view.load() == photo::View::Free)
        change_view(photo::camera_command(view, photo::CameraCommand::FocusLost), "focus loss kept the framing");
    if (released == ReleaseInput::Escape && frozen) {
        frozen = false;
        game::request_freeze(false);
        log("World freeze OFF (Escape)");
    }
    const auto st = game::status();
    const bool gameplay = st.gameplay && !sessionClosing.load();
    const bool solo = !st.online;
    // Pad chords also work while the panel has the input (Back+LB switches its tab).
    const unsigned pad = poll_pad(gameplay && solo && (panel::camera_route(focus).pad || panel::capturing()));
    if (pad & panel::panelShortcuts) panel::shortcut(pad & panel::panelShortcuts);
    if (pad) panelActions.fetch_or(pad & ~panel::panelShortcuts);
    constexpr unsigned visibilityActions = panel::HideSelf | panel::HidePartner | panel::HideSelfWeapon | panel::HidePartnerWeapon | panel::HideLight;
    constexpr unsigned uiMask = panel::Freeze | panel::Hud | visibilityActions;
    const unsigned ui = panelActions.fetch_and(~uiMask);
    const bool shotReady = !panel::hold_capture_pose();
    const bool freezePressed = pressed("WorldFreeze", focus && shotReady) || (shotReady && (ui & panel::Freeze));
    const bool hudPressed = pressed("HideHUD", focus && shotReady) || (shotReady && (ui & panel::Hud));
    const auto freezeReason = freeze_reason(gameplay, st.online);
    const bool nextFrozen = freezeReason == photo::Unavailable::None && (frozen != freezePressed);
    if (nextFrozen != frozen) {
        frozen = nextFrozen;
        if (frozen) frozenGameplayPose = currentGameplayPose;
        game::request_freeze(frozen);
        log("World freeze %s (%s)", frozen ? "ON" : "OFF", freezePressed ? "toggle" : "online or outside gameplay");
    } else if (freezePressed && freezeReason != photo::Unavailable::None) {
        log("World freeze unavailable (gameplay=%d online=%d)", gameplay, st.online);
    }
    const bool controlsAvailable = gameplay;
    if (!controlsAvailable) liveHudHidden = false;
    if (hudPressed && controlsAvailable) {
        if (frozen) {
            showFrozenHud = !showFrozenHud;
            WritePrivateProfileStringA("UI", "ShowHUD", showFrozenHud ? "1" : "0", iniPath);
        } else {
            liveHudHidden = !liveHudHidden;
        }
    }
    const bool nextHide = photo::hud_hidden(controlsAvailable, frozen, liveHudHidden, showFrozenHud);
    if (nextHide != hudHidden.exchange(nextHide)) log("HUD %s", nextHide ? "OFF" : "ON");
    if (shotReady && controlsAvailable && photo_feature_active() && (ui & visibilityActions)) {
        const auto toggle = [&](unsigned action, bool available, std::atomic<bool> &hidden, const char *name) {
            if (!(ui & action)) return;
            if (available || hidden.load()) {
                hidden.store(!hidden.load());
                log("Character visibility: %s %s", name, hidden.load() ? "hidden" : "restored");
            } else log("Character visibility: %s unavailable", name);
        };
        toggle(panel::HideSelf, true, selfHidden, "self");
        toggle(panel::HidePartner, engine::partner_available(), partnerHidden, "partner");
        toggle(panel::HideSelfWeapon, true, selfWeaponHidden, "self weapon");
        toggle(panel::HidePartnerWeapon, engine::partner_available(), partnerWeaponHidden, "partner weapon");
        toggle(panel::HideLight, true, lightHidden, "camera-relative character light");
    }
    if (!controlsAvailable || !photo_feature_active()) clear_character_hiding(controlsAvailable ? "photo features off" : "gameplay ended");
    update_camera(gameplay, focus);
    publish_hidden();
    AcquireSRWLockExclusive(&panelLock);
    panelState = {settings, activeCamera ? camera.fov : settings.initialFov,
                  activeCamera ? photo::zoom_ratio(camera.referenceFov, camera.fov) : 1.0f, view.load(), frozen, hudHidden.load(),
                  camera_reason(gameplay), freezeReason, activeCamera ? camera.pose() : currentGameplayPose,
                  activeCamera ? st.camera : nullptr, selfHidden.load(), partnerHidden.load(), engine::partner_available(),
                  selfWeaponHidden.load(), partnerWeaponHidden.load(), lightHidden.load()};
    ReleaseSRWLockExclusive(&panelLock);
}

// Optional interface for Intel Map: bit 0 world frozen or photo in progress, 1 HUD hidden, 2 HUD hidden for a photo,
// 3 photo screen active (as RE5 Photo Mode's RE5PhotoModeHudState).
extern "C" __declspec(dllexport) unsigned RERevPhotoModeHudState() {
    const bool preserveMap = frozen || panel::hold_capture_pose();
    return unsigned(preserveMap) | (hudHidden.load() ? 2u : 0u) | (panel::suppress_capture_hud() ? 4u : 0u) |
           (panel::capture_screen_active() ? 8u : 0u);
}

// ---- Panel API (RE5 layer) ----
namespace panel {
void game_window_closed() {
    sessionClosing.store(true);
    clear_character_hiding("game shutdown");
    invalidate_capture();
    captureInput.store(false);
}
void release_camera_input(bool focusLost) {
    if (captureInput.exchange(false)) releaseInput.store(focusLost ? ReleaseInput::FocusLost : ReleaseInput::Escape);
}
State snapshot() {
    AcquireSRWLockShared(&panelLock);
    State state = panelState;
    if (pendingSettings) {
        if (state.settings.initialFov != panelSettings.initialFov) state.fov = panelSettings.initialFov;
        state.settings = panelSettings;
    }
    ReleaseSRWLockShared(&panelLock);
    return state;
}
void request(Action action) { panelActions.fetch_or(action); }
void update_settings(const photo::Settings &newSettings, bool applyFov) {
    AcquireSRWLockExclusive(&panelLock);
    panelSettings = newSettings;
    pendingSettings = true;
    pendingFovApply |= applyFov;
    settingsQueued.store(true, std::memory_order_release);
    ReleaseSRWLockExclusive(&panelLock);
}
static void write_float(const char *section, const char *key, float value) {
    char text[32];
    snprintf(text, sizeof text, "%.6g", value);
    WritePrivateProfileStringA(section, key, text, iniPath);
}
bool save_settings(const photo::Settings &s) {
    const struct { const char *name; float value; } values[] = {
        {"MoveSpeed", s.speed}, {"FastMultiplier", s.fast}, {"MouseDegreesPerUnit", s.sensitivity},
        {"RollDegreesPerSecond", s.rollRate}, {"FOVDegreesPerSecond", s.fovRate}, {"InitialFOV", s.initialFov},
        {"MinFOV", s.minFov}, {"MaxFOV", s.maxFov}, {"ZoomSpeed", s.zoomStep}, {"ZoomSmoothing", s.zoomSmoothing},
        {"PadDeadzone", s.padDeadzone}, {"PadSensitivity", s.padSensitivity}, {"PadInvertY", float(s.invertPadY)},
    };
    bool saved = true;
    for (const auto &entry : values) {
        char value[32];
        snprintf(value, sizeof value, "%.6g", entry.value);
        saved &= WritePrivateProfileStringA("Camera", entry.name, value, iniPath) != FALSE;
    }
    log(saved ? "Photo settings saved to INI" : "Photo settings INI write failed");
    return saved;
}
bool save_language(bool korean) { return WritePrivateProfileStringA("UI", "Language", korean ? "ko" : "en", iniPath) != FALSE; }
bool save_grade(const photo::Grade &grade, const char *section) {
    bool saved = true;
    for (const auto &[name, number] : photo::grade_to_ini(grade)) {
        char value[32];
        snprintf(value, sizeof value, "%.6g", number);
        saved &= WritePrivateProfileStringA(section, name, value, iniPath) != FALSE;
    }
    return saved;
}
bool load_grade(photo::Grade &grade, const char *section) {
    if (!GetPrivateProfileIntA(section, "Present", 0, iniPath) && int(GetPrivateProfileIntA(section, "Enabled", -1, iniPath)) == -1)
        return false;
    grade = read_grade(section);
    return true;
}
void save_panel_layout(const PanelLayout &layout) {
    const struct { const char *key; int value; } entries[] = {
        {"WindowX", layout.x}, {"WindowY", layout.y}, {"WindowWidth", layout.width}, {"WindowHeight", layout.height},
        {"Collapsed", layout.collapsed}, {"Tab", layout.tab}, {"FitHeight", layout.fit}, {"RightEdge", layout.right},
        {"Guide", layout.guide}, {"Aspect", layout.aspect}, {"Horizon", layout.horizon}, {"FrameOffset", layout.frameOffset},
        {"Sections", layout.sections}, {"Status", layout.status}, {"StatusCorner", layout.statusCorner},
        {"StatusAlpha", layout.statusAlpha}, {"LiveDOF", layout.liveDof}, {"DOFPreviewDelayMs", layout.dofDelayMs},
        {"ShutterSound", layout.shutter}, {"ShutterVolume", layout.shutterVolume}, {"ShutterKind", layout.shutterKind},
        {"AutoFreeze", layout.autoFreeze}, {"AutoFreeCamera", layout.autoFree},
    };
    // Only keys whose value changed since the last successful write (each write rewrites the whole INI).
    static int written[std::size(entries)];
    static bool known[std::size(entries)];
    for (size_t i = 0; i < std::size(entries); ++i) {
        if (known[i] && written[i] == entries[i].value) continue;
        char value[24];
        snprintf(value, sizeof value, "%d", entries[i].value);
        if (WritePrivateProfileStringA("UI", entries[i].key, value, iniPath)) written[i] = entries[i].value, known[i] = true;
    }
}
bool save_capture_settings(const photo::TileSettings &s) {
    const struct { const char *key; float value; } entries[] = {
        {"Grid", float(s.grid)}, {"Samples", float(s.samples)}, {"Downsample", float(s.downsample)}, {"LensMode", float(s.lensMode)}, {"LensHighQuality", float(s.lensHighQuality)},
#ifdef PHOTO_MODE_DEVELOPER
        {"RawTiles", float(s.rawTiles)}, {"Diagnostics", float(s.diagnostics)},
#endif
    };
    bool saved = true;
    for (const auto &entry : entries) {
        char value[24];
        snprintf(value, sizeof value, "%.6g", entry.value);
        saved &= WritePrivateProfileStringA("Capture", entry.key, value, iniPath) != FALSE;
    }
    return saved;
}
bool save_dof(const photo::DofSettings &d) {
    const struct { const char *key; float value; } entries[] = {
        {"Focus", d.focus}, {"FNumber", d.fNumber}, {"BlurMultiplier", d.boost},
        {"FocusMode", float(d.focusMode)}, {"TrackPoint", float(d.trackPoint)},
        {"Method", float(d.method)}, {"BokehShape", float(d.bokeh.shape)}, {"Blades", float(d.bokeh.blades)},
        {"BladeRotation", d.bokeh.rotation}, {"BladeRoundness", d.bokeh.roundness}, {"Anamorphic", d.bokeh.squeeze},
        {"AnamorphicAngle", d.bokeh.squeezeAngle}, {"Fringe", d.bokeh.fringe}, {"Swirl", d.bokeh.swirl},
        {"HighlightBoost", d.bokeh.highlight},
    };
    for (const auto &entry : entries) write_float("DOF", entry.key, entry.value);
    return true;
}
// The native DOF units' draw switch (the lens preview turns the game's own DOF off while it runs).
unsigned set_native_dof_units(bool enable) { return engine::set_native_dof_units(enable); }
int current_stage(int *chapter) { return engine::current_stage(chapter); }

namespace {
void now_text(char *out, size_t size) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(out, size, "%04u-%02u-%02u %02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
}
void write_name(const char *section, const char *name) {
    WritePrivateProfileStringA(section, "Name", photo::encode_ini_text(name).c_str(), iniPath);
}
bool read_name(const char *section, char *out, size_t size) {
    char raw[256];
    GetPrivateProfileStringA(section, "Name", "", raw, sizeof raw, iniPath);
    const auto decoded = photo::decode_ini_text(raw, [](const std::string &) { return std::string(); });
    snprintf(out, size, "%s", decoded.utf8.c_str());
    return decoded.status == photo::IniText::Lost;
}
void write_vec(const char *section, const char *key, const photo::Vec &v) {
    char text[96];
    snprintf(text, sizeof text, "%.6g,%.6g,%.6g", v.x, v.y, v.z);
    WritePrivateProfileStringA(section, key, text, iniPath);
}
bool read_vec(const char *section, const char *key, photo::Vec &v) {
    char text[96];
    GetPrivateProfileStringA(section, key, "", text, sizeof text, iniPath);
    return sscanf(text, "%f,%f,%f", &v.x, &v.y, &v.z) == 3 && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
}

bool read_camera_slot(int slot, CameraSlot &out) {
    char section[16];
    snprintf(section, sizeof section, "Camera%d", slot);
    out = {};
    photo::Vec eye;
    if (!read_vec(section, "Eye", eye)) return false;
    out.present = true;
    out.nameLost = read_name(section, out.name, sizeof out.name);
    GetPrivateProfileStringA(section, "Saved", "", out.saved, sizeof out.saved, iniPath);
    out.stage = int(GetPrivateProfileIntA(section, "Stage", -1, iniPath));
    out.chapter = int(GetPrivateProfileIntA(section, "Chapter", -1, iniPath));
    out.extras.lens = GetPrivateProfileIntA(section, "Lens", 0, iniPath) != 0;
    out.extras.focus = read_setting("Focus", 400, photo::minFocus, photo::maxFocus, section);
    out.extras.fNumber = read_setting("FNumber", 2.8f, photo::minFNumber, photo::maxFNumber, section);
    out.extras.boost = read_setting("BlurMultiplier", 4, 1, photo::maxBoost, section);
    out.extras.aspect = std::clamp(int(GetPrivateProfileIntA(section, "Aspect", 0, iniPath)), 0, 6);
    out.extras.frameOffset = std::clamp(int(read_setting("FrameOffset", 0, -100, 100, section)), -100, 100);
    return true;
}
bool save_camera_slot(int slot, const char *name, const CameraExtras &extras) {
    if (!activeCamera) return false;
    char section[16], saved[24], number[16];
    snprintf(section, sizeof section, "Camera%d", slot);
    const auto pose = camera.pose();
    int chapter = -1;
    const int stage = current_stage(&chapter);
    now_text(saved, sizeof saved);
    write_name(section, name);
    WritePrivateProfileStringA(section, "Saved", saved, iniPath);
    snprintf(number, sizeof number, "%d", stage);
    WritePrivateProfileStringA(section, "Stage", number, iniPath);
    snprintf(number, sizeof number, "%d", chapter);
    WritePrivateProfileStringA(section, "Chapter", number, iniPath);
    write_vec(section, "Eye", pose.eye);
    write_vec(section, "Target", pose.target);
    write_vec(section, "Up", pose.up);
    write_float(section, "FOV", camera.fov);
    write_float(section, "ReferenceFOV", camera.referenceFov);
    WritePrivateProfileStringA(section, "Lens", extras.lens ? "1" : "0", iniPath);
    write_float(section, "Focus", extras.focus);
    write_float(section, "FNumber", extras.fNumber);
    write_float(section, "BlurMultiplier", extras.boost);
    snprintf(number, sizeof number, "%d", extras.aspect);
    WritePrivateProfileStringA(section, "Aspect", number, iniPath);
    write_float(section, "FrameOffset", float(extras.frameOffset));
    log("Camera slot %d saved (stage %d, chapter %d, FOV %.1f)", slot, stage, chapter, camera.fov);
    return true;
}
bool load_camera_slot(int slot, CameraExtras &extras, const char *&reason) {
    char section[16];
    snprintf(section, sizeof section, "Camera%d", slot);
    CameraSlot info;
    photo::Pose pose{};
    if (!read_camera_slot(slot, info) || !read_vec(section, "Eye", pose.eye) || !read_vec(section, "Target", pose.target) ||
        !read_vec(section, "Up", pose.up)) {
        reason = "empty";
        return false;
    }
    if (!photo::same_stage(info.stage, current_stage(nullptr))) {
        reason = "stage";
        return false;
    }
    slotFov = read_setting("FOV", 60, 0.1f, settings.maxFov, section);
    slotReference = read_setting("ReferenceFOV", slotFov, 0.1f, 150, section);
    pose.fov = slotFov;
    slotPose = pose;
    slotPending.store(true);
    extras = info.extras;
    reason = nullptr;
    return true;
}
bool read_preset(int slot, PresetInfo &out) {
    char section[16];
    snprintf(section, sizeof section, "Preset%d", slot);
    out = {};
    if (int(GetPrivateProfileIntA(section, "Enabled", -1, iniPath)) == -1) return false;
    out.present = true;
    out.nameLost = read_name(section, out.name, sizeof out.name);
    GetPrivateProfileStringA(section, "Saved", "", out.saved, sizeof out.saved, iniPath);
    out.grade = read_grade(section);
    out.fNumber = read_setting("FNumber", 0, 0, photo::maxFNumber, section);
    out.boost = read_setting("BlurMultiplier", 0, 0, photo::maxBoost, section);
    return true;
}
bool save_grade_presets(const std::vector<photo::NamedGrade> &list) {
    std::string data = "Count=" + std::to_string(list.size());
    for (size_t i = 0; i < list.size(); ++i) {
        data += '\0' + std::string("Name") + std::to_string(i + 1) + "=" + photo::encode_ini_text(list[i].name);
        data += '\0' + std::string("Values") + std::to_string(i + 1) + "=" + photo::encode_grade_preset(list[i]);
    }
    data.push_back('\0');
    return WritePrivateProfileSectionA("GradePresets", data.c_str(), iniPath) != FALSE;
}
std::vector<photo::NamedGrade> read_grade_presets() {
    const unsigned count = GetPrivateProfileIntA("GradePresets", "Count", ~0u, iniPath);
    if (count == ~0u) { // first run: the default looks
        auto list = photo::seed_grade_presets({});
        save_grade_presets(list);
        return list;
    }
    std::vector<photo::NamedGrade> list;
    for (unsigned i = 1; i <= std::min(count, 200u); ++i) {
        char key[24], raw[256], values[2048];
        snprintf(key, sizeof key, "Name%u", i);
        GetPrivateProfileStringA("GradePresets", key, "", raw, sizeof raw, iniPath);
        snprintf(key, sizeof key, "Values%u", i);
        GetPrivateProfileStringA("GradePresets", key, "", values, sizeof values, iniPath);
        photo::NamedGrade preset;
        preset.name = photo::decode_ini_text(raw, [](const std::string &) { return std::string(); }).utf8;
        if (preset.name.empty() || !photo::decode_grade_preset(values, preset) || photo::find_grade(list, preset.name) >= 0) continue;
        list.push_back(preset);
    }
    if (photo::upgrade_default_grades(list)) save_grade_presets(list);
    return list;
}
void rename_slot(const char *kind, int slot, const char *name) {
    char section[16];
    snprintf(section, sizeof section, "%s%d", kind, slot);
    write_name(section, name);
}
unsigned engine_filters(EngineFilter *out, unsigned max) {
    engine::FilterUnit units[24];
    const unsigned count = engine::filter_units(units, std::min(max, 24u));
    for (unsigned i = 0; i < count; ++i) out[i] = {units[i].unit, units[i].name};
    return count;
}
bool set_unit_drawn(void *unit, bool drawn) { return engine::set_unit_drawn(unit, drawn); }
photo::Placement placement(bool partner) { return engine::placement(partner); }
void request_placement(bool partner, const photo::Placement &p) { engine::set_placement(partner, p); }
// ponytail: RE Revelations plays its story cutscenes as WMV movies (nativePC/demo/d3); the event schedulers found in
// stages only loop scenery (2026-12-10 log), so the RE5 cutscene player, widening and black line probe stay inert.
void cutscene_seek(float) {}
void cutscene_speed(float) {}
bool scene_in_cutscene() { return false; }
bool cutscene_widened() { return false; }
unsigned probe_classes(ProbeClass *, unsigned) { return 0; }
void keep_hidden_while_widened(void *) {}
void set_probe_hide_layouts(bool, bool) {}
// Depth in the view the game renders with (the photo camera's while it drives the viewport). Clip W is +-view z.
bool rendered_view_depth(const float *world, float &depth) {
    float m[16];
    if (!game::rendered_view(m)) return false;
    depth = std::fabs(world[0] * m[2] + world[1] * m[6] + world[2] * m[10] + m[14]);
    return std::isfinite(depth);
}
bool character_point(bool partner, bool eyes, float *out, float *facingYaw) {
    return engine::character_point(partner, eyes, out, facingYaw);
}
// Units are checked several times a frame (render skips, Lock-On joints, placement). A VirtualQuery each time is what
// took RE5 Photo Mode from 120 to 7 fps with the HUD hidden; a guarded read (IsBadReadPtr: touch each page, catch the
// fault) costs nanoseconds when it succeeds. No region cache: the game frees memory between checks. The game image is
// only asked about, never touched.
static bool readable_unchecked(const void *p, size_t size) {
    constexpr uintptr_t exeBegin = 0x400000, exeEnd = 0x400000 + 0xe1a000;
    const uintptr_t at = uintptr_t(p);
    if (at < 0x10000 || at + size < at) return false;
    if (at >= exeEnd || at + size <= exeBegin) return !IsBadReadPtr(p, size);
    MEMORY_BASIC_INFORMATION info;
    const auto *begin = static_cast<const BYTE *>(p);
    while (size) {
        if (!VirtualQuery(begin, &info, sizeof info) || info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
            return false;
        const size_t span = size_t(static_cast<const BYTE *>(info.BaseAddress) + info.RegionSize - begin);
        if (span >= size) return true;
        begin += span;
        size -= span;
    }
    return true;
}
// Not inlined, so that the return address names the call site ([Debug] PerfLog counts calls by site).
__attribute__((noinline)) bool memory_readable(const void *p, size_t size) {
    const bool ok = readable_unchecked(p, size);
    if (perf::enabled) {
        ++perf::counters.reads;
        perf::counters.fails += !ok;
        perf::readableCallers.add(uint32_t(uintptr_t(__builtin_return_address(0)) - perf::moduleBase));
    }
    return ok;
}
void device_reset() {}
void log_line(const char *message) { log("%s", message); }
bool verbose_log() { return verboseLog.load(std::memory_order_relaxed); }
}

// ---- D3D9 Present and Reset ----
// sRender calls Present through `mov ecx,[eax]; mov edx,[ecx+0x44]; ... call edx` at 0xb6c2ce. Each RERev mod
// replaces the first five bytes with `mov edx, its present` and calls the target that was there before, so the
// mod patched last runs first. The photo mode reads the back buffer before other overlays draw: when another mod
// takes the site after it, it takes the site back and that mod's entry is called after it.
typedef HRESULT(WINAPI *PresentFn)(IDirect3DDevice9 *, const RECT *, const RECT *, HWND, const RGNDATA *);
static PresentFn innerNext, outerNext;
static BYTE *const kPresentSite = (BYTE *)0xb6c2ce;
static HRESULT WINAPI present(IDirect3DDevice9 *, const RECT *, const RECT *, HWND, const RGNDATA *);
static bool write_site(PresentFn target) {
    BYTE patch[5] = {0xba};
    const uintptr_t address = (uintptr_t)target;
    memcpy(patch + 1, &address, 4);
    DWORD old, ignored;
    if (!VirtualProtect(kPresentSite, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(kPresentSite, patch, 5);
    FlushInstructionCache(GetCurrentProcess(), kPresentSite, 5);
    VirtualProtect(kPresentSite, 5, old, &ignored);
    return true;
}
static void retake_site() {
    PresentFn current;
    memcpy(&current, kPresentSite + 1, 4);
    if (outerNext || kPresentSite[0] != 0xba || current == present) return;
    outerNext = current;
    if (write_site(present)) log("Present site retaken from a later mod; its overlay now draws after the photo is read");
    else outerNext = nullptr;
}
static HRESULT call(PresentFn next, IDirect3DDevice9 *device, const RECT *src, const RECT *dst, HWND window, const RGNDATA *dirty) {
    return next ? next(device, src, dst, window, dirty) : device->Present(src, dst, window, dirty);
}
typedef HRESULT(WINAPI *ResetFn)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);
static ResetFn originalReset;
static HRESULT WINAPI reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *p) { return panel::reset_device(device, p, originalReset); }
static bool replace_slot(void **slot, void *expected, void *next) {
    DWORD old, ignored;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) return false;
    const bool okay = InterlockedCompareExchangePointer(slot, next, expected) == expected;
    VirtualProtect(slot, sizeof(void *), old, &ignored);
    return okay;
}
// [Debug] PerfLog: one frame of the 10 s window and the two report lines when it is over (render thread, at Present).
static void perf_frame() {
    const int64_t now = perf::now(), hz = perf::hz();
    perf::frames.tick(now, hz);
    perf::states.add({frozen, hudHidden.load(), selfHidden.load(), partnerHidden.load(),
                      selfWeaponHidden.load() || partnerWeaponHidden.load(), false, false, panel::panel_open(),
                      unsigned(view.load())});
    if (!perf::frames.due(now, hz)) return;
    const auto &p = perf::parts;
    const perf::NamedPart parts[] = {{"game_tick", &p.pose},        {"render_skip", &p.renderUnits},
                                     {"frame_update", &p.frame},    {"before_present", &p.beforePresent},
                                     {"capture", &p.capture},       {"grade", &p.grade},
                                     {"lens", &p.lens},             {"present", &p.present},
                                     {"panel_draw", &p.panelDraw}};
    static char line[2600], state[400];
    size_t at = perf::format_perf(line, sizeof line, perf::frames, now, hz, parts, std::size(parts), {"native", &p.native},
                                  nullptr, 0, 0, perf::counters.reads, perf::counters.fails);
    const double span = perf::frames.seconds(now, hz);
    perf::format_callers(line + at, sizeof line - at, perf::readableCallers, 8, span);
    perf::format_state(state, sizeof state, perf::states, span);
    log("%s", line);
    log("%s", state);
    perf::parts = {};
    perf::counters = {};
    perf::readableCallers.reset();
    perf::states = {};
    perf::frames = {};
    perf::frames.tick(now, hz);
}
static bool calling, deviceReady;
static wchar_t captureFolder[MAX_PATH];
static HRESULT WINAPI present(IDirect3DDevice9 *device, const RECT *src, const RECT *dst, HWND window, const RGNDATA *dirty) {
    if (calling) return call(innerNext, device, src, dst, window, dirty); // reached again through the later mod
    calling = true;
    retake_site();
    if (!deviceReady) {
        deviceReady = true;
        void **table = *(void ***)device;
        originalReset = (ResetFn)table[16];
        log(replace_slot(&table[16], (void *)originalReset, (void *)reset) ? "D3D9 Reset chained" : "D3D9 Reset chain failed");
        log(install_input() ? "DirectInput capture ready" : "DirectInput capture unavailable");
        log(install_pad() ? "XInput pad hook ready" : "XInput pad hook unavailable");
        // The Pictures folder lookup calls the shell: here, not under the loader lock of DllMain.
        panel::configure_capture(keys[photo::key_index("Capture")], captureFolder, read_capture_settings(), read_layout());
    }
    if (perf::enabled) perf_frame();
    {
        PERF_SCOPE(perf::parts.frame);
        frame_update();
    }
    panel::present_frame(device);
    publish_hidden();
    const HRESULT hr = call(outerNext ? outerNext : innerNext, device, src, dst, window, dirty);
    calling = false;
    return hr;
}
static bool install_present() {
    // Original call: mov eax,[esi+98h] | mov ecx,[eax]; mov edx,[ecx+44h] (the site) | push ebx x4; push eax; call edx.
    // Another mod's jump replaces only the site, so the bytes around it identify the call on any build.
    static const BYTE before[] = {0x8b, 0x86, 0x98, 0x00, 0x00, 0x00}, after[] = {0x53, 0x53, 0x53, 0x53, 0x50, 0xff, 0xd2};
    if (!game::image_has(uintptr_t(kPresentSite) - sizeof before, sizeof before + 5 + sizeof after) ||
        memcmp(kPresentSite - sizeof before, before, sizeof before) || memcmp(kPresentSite + 5, after, sizeof after))
        return false;
    static const BYTE original[] = {0x8b, 0x08, 0x8b, 0x51, 0x44};
    if (kPresentSite[0] == 0xba) memcpy(&innerNext, kPresentSite + 1, sizeof innerNext);
    else if (memcmp(kPresentSite, original, sizeof original)) return false;
    return write_site(present);
}

static bool korean_default() {
    char language[8];
    GetPrivateProfileStringA("UI", "Language", "", language, sizeof language, iniPath);
    if (!strcmp(language, "ko")) return true;
    if (!strcmp(language, "en")) return false;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(instance);
    const DWORD len = GetModuleFileNameA(instance, iniPath, MAX_PATH);
    char *slash = strrchr(iniPath, '\\');
    if (!len || len >= MAX_PATH || !slash || slash - iniPath + 24 >= MAX_PATH) return TRUE;
    strcpy(slash + 1, "RERev.PhotoMode.ini");
    strcpy(logPath, iniPath);
    strcpy(strrchr(logPath, '\\') + 1, "RERev.PhotoMode.log");
    DeleteFileA(logPath);
    log("RERev Photo Mode %s", kVersion);
    load_settings();
    panel::set_version(kVersion);
    panel::install(keys[photo::key_index("Panel")], keys, photo::keyCount, korean_default());
    panel::configure_tab_keys(keys[photo::key_index("NextTab")], keys[photo::key_index("PreviousTab")]);
    panel::configure_preview_key(keys[photo::key_index("Preview")]);
    photo::Grade grade;
    if (!panel::load_grade(grade, "Grade")) grade = photo::Grade{};
    panel::configure_grade(grade);
    panel::configure_dof(read_dof());
    char folder[MAX_PATH];
    GetPrivateProfileStringA("Capture", "Directory", "", folder, sizeof folder, iniPath);
    if (!MultiByteToWideChar(CP_UTF8, 0, folder, -1, captureFolder, MAX_PATH)) captureFolder[0] = 0;
    if (!install_present()) return log("Present site differs (other game build or another mod patched it); disabled"), TRUE;
    log("Present hook ready");
    if (MH_Initialize() != MH_OK) return log("MinHook unavailable; engine features and input capture disabled"), TRUE;
    game::install();
    return TRUE;
}
