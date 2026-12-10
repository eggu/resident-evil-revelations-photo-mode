#pragma once
#include <cstdint>
#include <string_view>

// Shared with the x86 hook at the final write of sBioMain's mixed stop mask.
#define PHOTO_WORLD_STOP_MASK 0xF9E02000
#define PHOTO_KEEP_CAMERA_MASK 0xFBFFFFFF

namespace photo {
constexpr uint16_t chord_edge(uint16_t previous, uint16_t current, bool allow) {
    return allow ? uint16_t(current & ~previous) : 0;
}
enum class View { Native, Free, Fixed };

// Camera mode transitions. The cycle key toggles free <-> fixed (from the game camera it enters free). Turning the free camera off keeps its framing as the fixed camera (the
// character is controllable again); only Release returns to the game camera. A right-button drag
// outside the open panel continues from the current pose as the free camera. Losing focus while
// free keeps the framing too, so a photo session never snaps back to the start pose.
enum class CameraCommand { None, Free, Fixed, Cycle, Release, RightDrag, FocusLost };
inline View camera_command(View view, CameraCommand command) {
    switch (command) {
        case CameraCommand::Free: return view == View::Free ? View::Fixed : View::Free;
        case CameraCommand::Fixed: return view == View::Fixed ? View::Native : View::Fixed;
        case CameraCommand::Cycle: return view == View::Free ? View::Fixed : View::Free; // release is separate
        case CameraCommand::Release: return View::Native;
        case CameraCommand::RightDrag: return View::Free;
        case CameraCommand::FocusLost: return view == View::Free ? View::Fixed : view;
        case CameraCommand::None: break;
    }
    return view;
}
// [UI] AutoFreeze / AutoFreeCamera: opening the panel freezes the world and starts the free camera; closing it
// undoes only what the opening did. A freeze or photo camera already on stays as it is.
struct PanelAuto { bool froze = false, freed = false; };
struct PanelAutoRequest { bool freeze = false, free = false, release = false; };
inline PanelAutoRequest panel_auto(bool opening, bool autoFreeze, bool autoFree, bool frozen, View view, PanelAuto &state) {
    if (opening) {
        state = {autoFreeze && !frozen, autoFree && view == View::Native};
        return {state.froze, state.freed, false};
    }
    // Release outranks a still pending free request, so the camera cannot start after the panel closed.
    const PanelAutoRequest close{state.froze && frozen, false, state.freed};
    state = {};
    return close;
}
// Inputs of one camera update, first match wins (keys, panel, pad).
inline CameraCommand camera_command_for(bool release, bool cycle, bool freePressed, bool fixedPressed, bool rightDrag) {
    if (release) return CameraCommand::Release;
    if (cycle) return CameraCommand::Cycle;
    if (freePressed) return CameraCommand::Free;
    if (fixedPressed) return CameraCommand::Fixed;
    if (rightDrag) return CameraCommand::RightDrag;
    return CameraCommand::None;
}


inline bool captures_input(View view) { return view == View::Free; }

// When the HUD is enabled during a freeze, the cockpit draws with its last unfrozen visibility.
// The HUD cockpit updates on one sUnit move line (stop bit = 1 << line). Freezing that line stops the update
// that keeps the HUD shown, so the freeze leaves it running, but only when every unit on that line is
// HUD-type (cockpit, GUI, layout, message): world units must still freeze.
inline bool hud_unit_name(std::string_view name) {
    // MT Framework interface units are uId* (uIdCockpit00, uIdScope00, uIdWpSlot00, uIdSubScreen00, uIdMap00, ...).
    if (name.substr(0, 3) == "uId") return true;
    for (const char *part : {"Cockpit", "cockpit", "Gui", "GUI", "Hud", "HUD", "Layout", "Message", "Menu", "Icon", "Font", "Sprite"})
        if (name.find(part) != std::string_view::npos) return true;
    return false;
}
inline uint32_t hud_line_to_keep(int line, bool allHudUnits, bool mercenaries = false) {
    // In The Mercenaries the same line carries uIdMerce00 (the countdown), so it freezes there with the world.
    return allHudUnits && !mercenaries && line >= 0 && line < 32 && line != 26 ? uint32_t(1) << line : 0; // 26: camera
}

// "Hide HUD" (and photos) hide every interface unit (uId*: cockpit, minimap, weapon slots, sub screen,
// scope, messages and prompts, The Mercenaries UI) for the draw only; their updates keep running.
// uMessage draws message windows and cutscene subtitles (otherwise repeated in every tile of a tiled photo).
inline bool hud_hidden_unit(std::string_view name) { return name.substr(0, 3) == "uId" || name == "uMessage"; }

// 0x9e16a0 sets its pause flag (+0x31) when any stop source holds line 22 (0x400000), which hides the
// cockpit. During the photo freeze only the game's own stop sources (its menus, inventory, events)
// count, not the line the photo freeze adds.
// The cockpit's visibility update (0x9f1020) hides the HUD while line 15 (0x8000) of the mixed stop is
// set. The photo freeze's pause bit makes the game stop that line, so during the freeze the update sees
// it only if the game had it stopped before the freeze.
// During the photo freeze the cockpit update sometimes reports hidden for a single frame (another of its
// checks, 0.12.9 log: line 15 clear, status and pawn flags unchanged); the HUD blinked. A hide that lasts
// fewer than `frames` updates in a row is not shown; outside the freeze the game decides alone.
inline bool debounced_visible(bool frozen, bool shownBefore, bool computed, unsigned &hiddenRun, unsigned frames = 3) {
    if (computed || !frozen) {
        hiddenRun = 0;
        return computed;
    }
    return shownBefore && ++hiddenRun < frames;
}

// Controller: one mapping for every camera. The free camera (which takes the pad from the character) uses the bare
// buttons; the game and fixed cameras use Back + the same buttons, which also work in the free camera. Rare actions
// sit in the LB layer: LB+button (Back+LB+button). D-pad, triggers, L3 and the sticks move the free camera.
enum PadAction : unsigned {
    PadCycle = 1, PadRelease = 2, PadFreeze = 4, PadHud = 8, PadReset = 16, PadShutter = 32, PadTab = 64, PadCollapse = 128,
    PadPoseNext = 0x100, PadPosePrevious = 0x200, PadCameraNext = 0x400, PadCameraPrevious = 0x800, PadHideSelf = 0x1000,
    PadHidePartner = 0x2000, PadLighting = 0x4000, PadLightingLock = 0x8000, PadPanel = 0x10000, PadCameraSave = 0x20000,
};
namespace pad {
constexpr uint16_t up = 0x1, down = 0x2, left = 0x4, right = 0x8, back = 0x20, l3 = 0x40, r3 = 0x80, lb = 0x100, rb = 0x200,
                   a = 0x1000, b = 0x2000, x = 0x4000, y = 0x8000; // XINPUT_GAMEPAD_*
// The triggers as buttons, in the two bits XInputGetState never sets.
constexpr uint16_t lt = 0x400, rt = 0x800;
constexpr uint8_t triggerThreshold = 30; // XINPUT_GAMEPAD_TRIGGER_THRESHOLD
constexpr uint16_t with_triggers(uint16_t buttons, uint8_t left, uint8_t right) {
    return uint16_t((buttons & ~(lt | rt)) | (left > triggerThreshold ? lt : 0) | (right > triggerThreshold ? rt : 0));
}
struct Binding { uint16_t button; unsigned action; };
// Frequent: single buttons. RB (held) is the preview, see pad_preview.
constexpr Binding bare[] = {{a, PadShutter}, {x, PadFreeze}, {y, PadCycle}, {b, PadRelease}, {r3, PadReset}};
// Rare: with LB held.
constexpr Binding layer[] = {
    {right, PadPoseNext}, {left, PadPosePrevious}, {down, PadCameraNext}, {up, PadCameraPrevious},
    {y, PadHud}, {x, PadHideSelf}, {b, PadHidePartner}, {a, PadLighting}, {rb, PadLightingLock},
    {r3, PadPanel}, {rt, PadTab}, {lt, PadCollapse}, {l3, PadCameraSave},
};
// Free camera movement, never an action without LB: d-pad rise/fall and roll, triggers zoom, L3 fast.
constexpr uint16_t movement = up | down | left | right | lt | rt | l3;
}
// `previous` and `current` are the full button words (with_triggers); `freeCamera`: the free camera has the pad.
constexpr unsigned pad_actions(uint16_t previous, uint16_t current, bool allow, bool freeCamera) {
    if (!allow) return 0;
    const bool back = current & pad::back;
    if (!back && (!freeCamera || (previous & pad::back))) return 0; // releasing Back over a held button fires nothing
    const uint16_t pressed = current & ~previous;
    unsigned actions = 0;
    if (current & pad::lb) {
        for (const auto &entry : pad::layer) if (pressed & entry.button) actions |= entry.action;
    } else {
        for (const auto &entry : pad::bare) if (pressed & entry.button) actions |= entry.action;
    }
    return actions;
}
// The lens preview lasts while RB (Back+RB) is held, not in the LB layer.
constexpr bool pad_preview(uint16_t current, bool allow, bool freeCamera) {
    if (!allow || (current & pad::lb)) return false;
    return (current & pad::rb) && ((current & pad::back) || freeCamera);
}
// Back+LB held keeps LB (the game's knife) away from the game until the third button.
constexpr bool pad_layer_held(uint16_t current) { return (current & pad::back) && (current & pad::lb); }
constexpr bool pad_chord_active(bool latched, uint16_t buttons, unsigned actions) {
    return (buttons & pad::back) && (latched || actions);
}
constexpr bool pad_map_only(bool chord, uint16_t buttons) { return buttons == pad::back && !chord; }

// Free camera movement from the pad (no Back or LB held): d-pad up/down rise and fall, left/right roll.
constexpr int pad_rise(uint16_t buttons) { return bool(buttons & pad::up) - bool(buttons & pad::down); }
constexpr int pad_roll(uint16_t buttons) { return bool(buttons & pad::right) - bool(buttons & pad::left); }

constexpr uint32_t cockpitHideLine = 0x8000;
constexpr uint32_t cockpit_visibility_stop(uint32_t mixed, bool photoFrozen, uint32_t unfrozenMixed) {
    return photoFrozen ? mixed & ~(cockpitHideLine & ~unfrozenMixed) : mixed;
}

inline bool hud_drawn(bool hideHud, bool capturing) { return !hideHud && !capturing; }
inline bool cockpit_visible_for_draw(bool frozen, bool current, bool lastUnfrozen) { return frozen ? lastUnfrozen : current; }

// RE5 keeps one cockpit per player (two in solo play: yours and the partner's), so the value before
// the freeze is kept per cockpit: a cockpit counts as visible if it was drawn visible in any of the
// last unfrozen frames (the byte can drop for a frame), and the freeze keeps that.
struct CockpitLatch {
    struct Entry { uintptr_t cockpit; uint32_t drawn, visible; };
    Entry entries[4]{};
    bool anyVisible = false;
    void unfrozen(uintptr_t cockpit, bool visibleNow, uint32_t now) {
        Entry *slot = nullptr;
        for (auto &e : entries) if (e.cockpit == cockpit) slot = &e;
        if (!slot) {
            slot = &entries[0];
            for (auto &e : entries) if (e.drawn < slot->drawn) slot = &e;
            *slot = {cockpit, 0, 0};
        }
        slot->drawn = now;
        if (visibleNow) {
            slot->visible = now;
            anyVisible = true;
        }
    }
    // Visible within 500 ms of its last unfrozen draw. If the byte never read 1 while drawn (it only
    // pulses inside the update), the local player's cockpit is shown instead.
    bool frozen(uintptr_t cockpit, bool current, bool localPlayer) const {
        if (current) return true;
        for (const auto &e : entries)
            if (e.cockpit == cockpit && e.visible && e.drawn - e.visible <= 500) return true;
        return localPlayer && !anyVisible;
    }
};
inline bool hud_hidden(bool gameplayAvailable, bool frozen, bool liveHudHidden, bool showFrozenHud) {
    return gameplayAvailable && (frozen ? !showFrozenHud : liveHudHidden);
}

constexpr uint32_t nativeWorldStop = 0xFFE02000;
constexpr uint32_t cameraStop = 0x04000000;
constexpr uint32_t hudStop = 0x02000000;
constexpr uint32_t photoWorldStop = nativeWorldStop & ~(cameraStop | hudStop);
static_assert(photoWorldStop == PHOTO_WORLD_STOP_MASK);
static_assert(~cameraStop == PHOTO_KEEP_CAMERA_MASK);
// The game's own pause leaves line 3 (uScrModel, uModelSky: flags, sky and other animated scenery) and line 17
// (uChainEx, uBioEffect: chains, cloth, particles) running. The photo freeze stops the scenery line; the chain line only
// while a quality capture renders (its frames must match), since posed characters need their chains to follow.
constexpr uint32_t sceneryStop = 1u << 3;
constexpr uint32_t chainEffectStop = 1u << 17;
struct FreezeMasks { uint32_t orMask, andMask; };
inline FreezeMasks freeze_masks(uint32_t keepRunning, bool stillCapture = false) {
    return {(photoWorldStop | sceneryStop | (stillCapture ? chainEffectStop : 0)) & ~keepRunning, ~(cameraStop | keepRunning)};
}

constexpr uint32_t world_stop_mask(uint32_t nativeMask, bool frozen) {
    return frozen ? (nativeMask | photoWorldStop) & ~cameraStop : nativeMask;
}

constexpr uint32_t nativePauseMenu = 0x1000;
constexpr uint32_t nativePauseSimulation = 0x800;
constexpr uint32_t loading = 0x20; // Set by chapter entry at 0x727256 and cleared at 0x71574e.
constexpr uint32_t sceneTransition = 0x78114600; // camera/simple events, restart, title, room jump, death/events
// In-engine cutscene (sEventPlayer, tested at 0x7453f5). The photo camera runs through it on the cutscene's
// uMotionCamera; the session ends once when a cutscene starts or ends. The freeze needs [Debug] CutsceneFreeze.
constexpr uint32_t cutscene = 0x10000000;
constexpr uint32_t cameraTransition = sceneTransition & ~cutscene;
constexpr bool cutscene_changed(uint32_t before, uint32_t now) { return ((before ^ now) & cutscene) != 0; }
constexpr uint32_t freeze_transition(bool cutsceneFreeze) { return cutsceneFreeze ? cameraTransition : sceneTransition; }
// Cutscene freeze. The cutscene time is the wall-clock time of its voice stream (0x63f4a0: timeGetTime - stream+0x44),
// not the unit stop lines. Start pauses the stream (engine Pause), Keep holds the time each frame, Resume plays it
// again. Stream wrapper states: 4 playing, 5 pausing, 6 paused.
// Cutscene player (scheduler cutscenes): frames at 30 per second, seeking clamped to the scene's length (0 unknown).
constexpr float cutsceneFps = 30;
constexpr float cutscene_time(float frame) { return frame / cutsceneFps; }
constexpr float cutscene_seek(float frame, float delta, unsigned length) {
    const float to = frame + delta < 0 ? 0 : frame + delta;
    return length && to > float(length) ? float(length) : to;
}
// The voices cannot follow a frozen or slowed scene: they pause, and are dropped when the scene moves on without them.
enum class CutsceneAudio { Play, Pause };
constexpr CutsceneAudio cutscene_audio(bool frozen, float speed) {
    return frozen || speed != 1 ? CutsceneAudio::Pause : CutsceneAudio::Play;
}
enum class HoldStep { None, Start, Keep, Resume, Wait, Drop };
constexpr HoldStep cutscene_hold_step(bool active, bool freezeWanted, bool streamValid, int state, unsigned waitedMs) {
    if (!streamValid) return active ? HoldStep::Drop : HoldStep::None;
    if (!active) return freezeWanted && state == 4 ? HoldStep::Start : HoldStep::None;
    if (freezeWanted) return HoldStep::Keep;
    if (state == 6) return HoldStep::Resume;
    return state == 5 && waitedMs < 2000 ? HoldStep::Wait : HoldStep::Drop;
}

constexpr bool camera_handoff(bool primary, bool hasCamera, bool changed, bool samePlayer) {
    return primary && hasCamera && changed && samePlayer;
}

enum class SessionEnd { None, Shutdown, Loading, Transition, CameraChanged, CameraLost, PawnDied };

constexpr SessionEnd session_end(uint32_t status, uint32_t system, bool closing, bool changed, bool alive,
                                 bool cameraFresh, bool frozen, bool localCameraValid) {
    if (closing) return SessionEnd::Shutdown;
    if (system & loading) return SessionEnd::Loading;
    if (status & cameraTransition) return SessionEnd::Transition;
    if (changed) return SessionEnd::CameraChanged;
    if (!alive) return SessionEnd::PawnDied;
    if ((frozen && !localCameraValid) || (!frozen && !cameraFresh && !(status & nativePauseMenu)))
        return SessionEnd::CameraLost;
    return SessionEnd::None;
}

enum class Unavailable { None, Signature, Hooks, PauseMenu, NoCamera, SoloOnly, Scene };

constexpr Unavailable unavailable(Unavailable install, bool camera, bool freeze, bool solo,
                                  uint32_t status, uint32_t system, bool cutsceneFreeze = false) {
    if (install != Unavailable::None) return install;
    if (status & nativePauseMenu) return Unavailable::PauseMenu;
    if (!camera) return Unavailable::NoCamera;
    if (freeze && !solo) return Unavailable::SoloOnly;
    if (freeze && ((status & (nativePauseSimulation | freeze_transition(cutsceneFreeze))) || (system & loading)))
        return Unavailable::Scene;
    return Unavailable::None;
}

inline bool accepts_gameplay_pose(bool playerCamera, bool localPawn, uint32_t status) {
    return playerCamera && localPawn && !(status & nativePauseMenu);
}

inline bool local_camera_pawn(int slot, int owner, int netSlot, int pad, int localPlayers,
                              int keyboardPlayer, int activePad) {
    if (slot < 0 || owner != 0) return false;
    const bool keyboard = keyboardPlayer >= 0 && (keyboardPlayer == slot || keyboardPlayer == netSlot);
    const bool assignedPad = pad >= 0 && pad < 0xff;
    return keyboard || (assignedPad && (localPlayers == 1 || pad == activePad));
}

inline bool local_boat_input(int slot, int netSlot, int pad, int configuredOwner, int keyboardPlayer,
                             int activePad, bool previouslyLocal) {
    if (slot < 0 || configuredOwner < 0 || configuredOwner > 1) return false;
    const bool keyboard = keyboardPlayer >= 0 && (keyboardPlayer == slot || keyboardPlayer == netSlot);
    const bool padAssigned = pad >= 0 && pad < 0xff && pad == activePad;
    return (configuredOwner == 0 || previouslyLocal) && (keyboard || padAssigned || (previouslyLocal && keyboardPlayer < 0));
}

// 5-3 "joke" chair (uOmJoke, 0.21.7 log ticks 8099574-8112179): sitting runs cOmEventPL_ActPre, then
// uOmJoke::cEventMove (vtable 0x00ff2518) drives the local player on bank 15 clip f02 for the whole sit,
// status stays 0, and no controller carries the local pawn. Treated like the 3-1 boat rider.
constexpr int jokeChairChapter = 12;
constexpr uintptr_t jokeChairAction = 0x00ff2518;
constexpr bool joke_chair_ride(int chapter, uintptr_t action) {
    return chapter == jokeChairChapter && action == jokeChairAction;
}

inline bool can_freeze(bool recentGameplay, bool solo, uint32_t status, bool cutsceneFreeze = false) {
    return recentGameplay && solo && !(status & (nativePauseMenu | nativePauseSimulation | freeze_transition(cutsceneFreeze)));
}

inline bool update_freeze(bool frozen, bool toggle, bool recentGameplay, bool solo,
                          uint32_t status, uint32_t systemFlags, bool cutsceneFreeze = false) {
    if ((systemFlags & loading) || !can_freeze(frozen || recentGameplay, solo, status, cutsceneFreeze)) return false;
    return frozen != toggle;
}

inline bool hud_layout(std::string_view path) {
    char normalized[64];
    if (path.size() > sizeof normalized) return false;
    for (size_t i = 0; i < path.size(); ++i) {
        char c = path[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        normalized[i] = c == '/' ? '\\' : c;
    }
    path = {normalized, path.size()};
    return path.find("\\cockpit\\") != path.npos && path.find("cp_load") == path.npos;
}
}
