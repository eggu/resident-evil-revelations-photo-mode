#pragma once
#include <windows.h>
#include "camera.h"
#include "grading.h"
#include "lens.h"

struct Keys {
    int panel = VK_F5, freeze = VK_F2, camera = VK_F3, hud = VK_F4, shutter = VK_F9;
};
struct Settings {
    Keys keys;
    photo::Settings camera;
    photo::DofSettings dof;
    photo::Grade grade;
    unsigned grid = 1, maxSamples = 64, settleFrames = 2;
    bool hideHudInPhotos = true, korean = false;
    wchar_t directory[MAX_PATH] = L"";
};
extern Settings settings;
extern wchar_t iniPath[MAX_PATH];
void load_settings();
void save_settings();
// INI key text: F1-F24, a letter or digit, or a virtual-key number.
int parse_key(const wchar_t *text, int fallback);
const char *key_name(int key);
