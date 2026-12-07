#pragma once
#include "game.h"

struct UiState {
    game::Status game;
    bool freezeRequested;
    float fov;
};
struct UiActions {
    bool toggleFreeze, toggleCamera, toggleHud, shoot, cancel, resetCamera, openFolder, save;
    float fov; // set when the slider moved (0 otherwise)
};
// Draws the settings window; returns false when the user closed it.
bool draw_panel(const UiState &state, UiActions &actions);
