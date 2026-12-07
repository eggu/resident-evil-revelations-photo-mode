#pragma once

namespace photo {
struct InputRoute {
    bool movement, look, wheel, pad;
};

inline InputRoute camera_input(bool focus, bool capturingShot, bool panelOpen, bool shootingTab,
                               bool overPanel, bool editing, bool rightDown) {
    if (!focus || capturingShot) return {};
    if (!panelOpen) return {true, true, true, true};
    if (!shootingTab || overPanel || editing) return {};
    return {true, rightDown, true, true};
}
}
