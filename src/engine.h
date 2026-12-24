#pragma once
#include <cstdint>
#include "placement.h"

// Units of the running stage for RERev Photo Mode (engine.cpp).
namespace engine {
const char *class_name(const void *object);
// Game thread, from the camera tick: rescans the unit lines (characters and filters) and writes filter values.
void game_tick(bool frozen, bool photo); // photo: the photo mode is on (panel, photo camera, freeze or capture)
// Any thread, for every unit the render call draws while a skip is wanted (game.cpp).
bool skip_unit(const void *unit);

struct Hidden { bool self, selfWeapon, partner, partnerWeapon, hud, motionBlur, cameraLights; };
void set_hidden(const Hidden &hidden);
bool partner_available();
// Moves the player or partner while the world is frozen (zero, or the freeze ending, gives it back).
void set_placement(bool partner, const photo::Placement &placement);
photo::Placement placement(bool partner);
// World position of the player's or partner's head or body (Lock-On focus) and the way the body faces.
bool character_point(bool partner, bool eyes, float *out, float *facingYaw);
// Campaign: episode * 10 + part (chapter = episode); Raid: 1000 + stage (chapter = -1). -1 outside both.
int current_stage(int *chapter);

// Post filter units for the seam lab and their draw switch.
struct FilterUnit { void *unit; const char *name; };
unsigned filter_units(FilterUnit *out, unsigned max);
bool set_unit_drawn(void *unit, bool drawn);
// The lens preview wants the game's own DOF units drawn (true) or back as they were (false); returns the units found.
unsigned set_native_dof_units(bool enable);
}
