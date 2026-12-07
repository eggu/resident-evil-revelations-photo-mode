#pragma once
// Saved camera slots 1-5 for the keys and pad: which one the save key writes, and where next/previous goes.
namespace photo {
constexpr int cameraSlotCount = 5;

// Save key: the selected slot (last loaded or saved); without one the first empty slot, and slot 1 when all are full.
// `present[i]` is slot i+1.
constexpr int camera_save_slot(int selected, const bool (&present)[cameraSlotCount]) {
    if (selected >= 1 && selected <= cameraSlotCount) return selected;
    for (int i = 0; i < cameraSlotCount; ++i)
        if (!present[i]) return i + 1;
    return 1;
}

// Next / previous saved camera among the usable ones (saved on this stage), from the selected slot; 0 when none.
// Without a usable selection, next starts at the first usable slot and previous at the last.
constexpr int step_camera_slot(int selected, const bool (&usable)[cameraSlotCount], int direction) {
    int first = 0, last = 0;
    for (int i = 1; i <= cameraSlotCount; ++i)
        if (usable[i - 1]) {
            if (!first) first = i;
            last = i;
        }
    if (!first) return 0;
    if (selected < 1 || selected > cameraSlotCount || !usable[selected - 1]) return direction < 0 ? last : first;
    for (int step = 1; step <= cameraSlotCount; ++step) {
        const int slot = ((selected - 1 + (direction < 0 ? -step : step)) % cameraSlotCount + cameraSlotCount) % cameraSlotCount + 1;
        if (usable[slot - 1]) return slot;
    }
    return selected;
}
}
