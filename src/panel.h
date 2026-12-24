#pragma once
#include "grade_presets.h"
#include <windows.h>
#include <array>
#include <bitset>
#include "camera.h"
#include "grading.h"
#include "input_route.h"
#include "modes.h"
#include "tile_math.h"
#include "lens.h"
#include "placement.h"
#include <string>
#include <vector>

struct IDirect3DDevice9;

namespace panel {
enum Action { Free = 1, Freeze = 2, Hud = 4, Fixed = 8, ResetCamera = 16, PadReset = 32, HideSelf = 64, HidePartner = 128,
              Shutter = 256, SwitchTab = 512, CycleCamera = 1024, ReleaseCamera = 2048, HideSelfWeapon = 4096, HidePartnerWeapon = 8192,
              Collapse = 0x4000, PoseNext = 0x8000, PosePrevious = 0x10000, CameraNext = 0x20000, CameraPrevious = 0x40000,
              Lighting = 0x80000, LightingLock = 0x100000, Panel = 0x200000, CameraSave = 0x400000, HideLight = 0x800000 };
// Actions the panel carries out itself (with the panel open or closed), from keys or the pad.
constexpr unsigned panelShortcuts = Shutter | SwitchTab | Collapse | PoseNext | PosePrevious | CameraNext | CameraPrevious |
                                    Lighting | LightingLock | Panel | CameraSave;
struct State {
    photo::Settings settings;
    float fov, zoom;
    photo::View view;
    bool frozen, hudHidden;
    photo::Unavailable cameraReason, freezeReason;
    photo::Pose pose;
    const void *camera;
    bool selfHidden, partnerHidden, partnerAvailable;
    bool selfWeaponHidden, partnerWeaponHidden, lightHidden;
    // Cutscene player: the running scheduler cutscene (length 0 when none can be played).
    float cutsceneFrame = 0, cutsceneSpeed = 1;
    unsigned cutsceneLength = 0;
};
struct PanelLayout {
    int x = 28, y = 28, width = 490, height = 630;
    bool collapsed = false;
    int tab = 0;                 // photo::PanelTab
    bool fit = true, right = true; // height follows the game screen, docked at the right edge
    int guide = 0, aspect = 0;   // photo::Guide, photo::Aspect
    bool horizon = false;
    int frameOffset = 0;         // -100..100
    int sections = 0x137;        // open collapsible sections of the Shoot tab (photo::defaultSections)
    bool status = true;          // the small photo mode status in a screen corner
    int statusCorner = 0;        // 0 bottom left, 1 bottom right, 2 top left, 3 top right
    int statusAlpha = 70;        // percent
    bool shutter = true;         // shutter click when a photo is taken
    int shutterVolume = 60;      // percent
    int shutterKind = 0;         // 0 recorded mechanical shutter, 1 synthesized click
    bool liveDof = true;
    int dofDelayMs = 1000;
    bool autoFreeze = false, autoFree = false; // opening the panel freezes / starts the free camera
    bool operator==(const PanelLayout &o) const {
        return x == o.x && y == o.y && width == o.width && height == o.height && collapsed == o.collapsed && tab == o.tab &&
               fit == o.fit && right == o.right && guide == o.guide && aspect == o.aspect && horizon == o.horizon &&
               frameOffset == o.frameOffset && sections == o.sections && status == o.status &&
               statusCorner == o.statusCorner && statusAlpha == o.statusAlpha && shutter == o.shutter &&
               shutterVolume == o.shutterVolume && shutterKind == o.shutterKind &&
               liveDof == o.liveDof && dofDelayMs == o.dofDelayMs && autoFreeze == o.autoFreeze && autoFree == o.autoFree;
    }
};

State snapshot();
void request(Action action);
void cutscene_seek(float frame);  // scheduler frame of the running cutscene
void cutscene_speed(float speed); // 0.25 to 2
float zoom_fov_limit(const photo::Settings &settings);
void update_settings(const photo::Settings &settings, bool applyFov = false);
bool save_settings(const photo::Settings &settings);
bool save_language(bool korean);
bool capturing();
bool panel_open(); // the panel is shown (no foreground check; for the PerfLog sample)
photo::InputRoute camera_route(bool focus);
void release_camera_input(bool focusLost);
void game_window_closed();
bool install(int hotkey, const int *keys, size_t count, bool korean);
void configure_grade(const photo::Grade &grade);
void configure_capture(int key, const wchar_t *folder, photo::TileSettings settings, PanelLayout window);
bool save_capture_settings(const photo::TileSettings &settings);
void save_panel_layout(const PanelLayout &layout);
bool save_grade(const photo::Grade &grade, const char *section = "Grade");
bool load_grade(photo::Grade &grade, const char *section);
void configure_dof(const photo::DofSettings &dof);
void set_version(const char *text);
// Sets (true) or restores (false) the draw bit of uDOFFilter units still in the unit list.
unsigned set_native_dof_units(bool enable);
struct CameraExtras { bool lens = false; float focus = 0, fNumber = 0, boost = 0; int aspect = 0, frameOffset = 0; };
struct CameraSlot { bool present = false, nameLost = false; char name[40]{}, saved[24]{}; int stage = -1, chapter = -1; CameraExtras extras; };
struct PresetInfo { bool present = false, nameLost = false; char name[40]{}, saved[24]{}; photo::Grade grade; float fNumber = 0, boost = 0; };
int current_stage(int *chapter);
bool read_camera_slot(int slot, CameraSlot &out);
bool save_camera_slot(int slot, const char *name, const CameraExtras &extras);
// Queues the saved pose for the next camera update; false with reason "empty" or "stage".
bool load_camera_slot(int slot, CameraExtras &extras, const char *&reason);
bool read_preset(int slot, PresetInfo &out);
std::vector<photo::NamedGrade> read_grade_presets();
bool save_grade_presets(const std::vector<photo::NamedGrade> &list);
void rename_slot(const char *kind, int slot, const char *name);
void shortcut(unsigned actions);
// True while an ImGui text field has the keyboard (hotkeys are ignored).
bool typing();
bool holds_keyboard(); // the open panel keeps the keyboard from the game (mouse over it, or typing in it)
bool holds_mouse();    // the open panel keeps the mouse from the game (mouse over it)
void configure_tab_keys(int next, int previous);
// Held, the lens preview with the panel hidden.
void configure_preview_key(int preview);
void pad_preview(bool held); // the pad's preview buttons, every pad poll
struct EngineFilter { void *unit; const char *name; };
unsigned engine_filters(EngineFilter *out, unsigned max);
// A drawn unit of the class with this vtable on any unit line (the first found), or null.
void *find_drawn_unit(uintptr_t vtable, size_t span);
bool set_unit_drawn(void *unit, bool drawn);
// Character placement while the world is frozen (main.cpp -> engine); the engine clears it when the freeze ends.
photo::Placement placement(bool partner);
void request_placement(bool partner, const photo::Placement &placement);
// World position of the player's or partner's head or body joint (Lock-On focus).
bool character_point(bool partner, bool eyes, float *out, float *facingYaw = nullptr);
// The game is in a cutscene that still renders with its bars (not widened to the full screen by Photo Mode).
bool scene_in_cutscene();
// Photo Mode has widened the running cutscene to the full screen.
bool cutscene_widened();
// The black line probe: drawn units grouped by class, units kept undrawn until the cutscene is narrowed again, and
// all screen layouts left undrawn (kept so while widened when the probe found them).
struct ProbeClass { const char *name; void *units[96]; unsigned count; };
unsigned probe_classes(ProbeClass *out, unsigned max);
void keep_hidden_while_widened(void *unit);
void set_probe_hide_layouts(bool hide, bool keepWhileWidened = false);
// The game screen (capture extent) once known, else 0.
unsigned screen_width();
unsigned screen_height();
// Depth of a world point in the view matrix the game last built for the active camera (false before one exists).
bool rendered_view_depth(const float *world, float &depth);
bool save_dof(const photo::DofSettings &dof);
void before_present(IDirect3DDevice9 *device);
bool suppress_capture_hud();
bool still_capture();
bool hold_capture_pose();
bool capture_screen_active();
void invalidate_capture();
// The start of a game frame, on the game thread: a fast lens photo moves to its next sample.
void game_frame();
void jitter_projection(const void *camera, float *matrix, uintptr_t caller);
bool capture_skips_motion_blur();

// Shared with the game's existing input and compatibility checks.
bool memory_readable(const void *p, size_t bytes);
void device_reset(); // the D3D9 device is resetting: cached shader decisions are dropped
void log_line(const char *message);
bool korean();
inline const char *tr(const char *english, const char *koreanText) { return korean() ? koreanText : english; }
// [Debug] VerboseLog: developer detail lines; test it before formatting one.
bool verbose_log();
}
