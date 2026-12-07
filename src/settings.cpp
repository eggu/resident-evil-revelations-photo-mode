#include "settings.h"
#include <cstdio>
#include <cwchar>
#include <string>

Settings settings;
wchar_t iniPath[MAX_PATH];

int parse_key(const wchar_t *text, int fallback) {
    while (*text == L' ') ++text;
    if ((text[0] == L'F' || text[0] == L'f') && text[1] >= L'1' && text[1] <= L'9') {
        const int n = _wtoi(text + 1);
        return n >= 1 && n <= 24 ? VK_F1 + n - 1 : fallback;
    }
    if (text[0] && !text[1]) {
        const wchar_t c = towupper(text[0]);
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return c;
    }
    const int n = _wtoi(text);
    return n > 0 && n < 256 ? n : fallback;
}
const char *key_name(int key) {
    static char names[256][8];
    char *name = names[key & 255];
    if (key >= VK_F1 && key <= VK_F24) snprintf(name, 8, "F%d", key - VK_F1 + 1);
    else if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) snprintf(name, 8, "%c", key);
    else snprintf(name, 8, "%d", key);
    return name;
}

namespace {
std::wstring read(const wchar_t *section, const wchar_t *key) {
    wchar_t value[MAX_PATH];
    GetPrivateProfileStringW(section, key, L"", value, MAX_PATH, iniPath);
    return value;
}
float number(const wchar_t *section, const wchar_t *key, float fallback, float low, float high) {
    const std::wstring text = read(section, key);
    wchar_t *end = nullptr;
    const float value = text.empty() ? fallback : wcstof(text.c_str(), &end);
    return text.empty() || !end || *end || !(value >= low && value <= high) ? fallback : value;
}
void write(const wchar_t *section, const wchar_t *key, float value) {
    wchar_t text[32];
    swprintf(text, 32, L"%g", value);
    WritePrivateProfileStringW(section, key, text, iniPath);
}
}

void load_settings() {
    Settings s;
    Keys &k = s.keys;
    k.panel = parse_key(read(L"Keys", L"Panel").c_str(), k.panel);
    k.freeze = parse_key(read(L"Keys", L"Freeze").c_str(), k.freeze);
    k.camera = parse_key(read(L"Keys", L"FreeCamera").c_str(), k.camera);
    k.hud = parse_key(read(L"Keys", L"Hud").c_str(), k.hud);
    k.shutter = parse_key(read(L"Keys", L"Shutter").c_str(), k.shutter);
    s.camera.speed = number(L"Camera", L"Speed", s.camera.speed, 10, 5000);
    s.camera.sensitivity = number(L"Camera", L"Sensitivity", s.camera.sensitivity, .01f, 2);
    s.grid = unsigned(number(L"Capture", L"Resolution", 1, 1, 3));
    s.hideHudInPhotos = number(L"Capture", L"HideHud", 1, 0, 1) != 0;
    s.settleFrames = unsigned(number(L"Capture", L"SettleFrames", 2, 0, 30));
    s.maxSamples = unsigned(number(L"Capture", L"MaxLensSamples", 64, 12, 192));
    const std::wstring folder = read(L"Capture", L"Directory");
    wcsncpy(s.directory, folder.c_str(), MAX_PATH - 1);
    s.dof.focus = number(L"DepthOfField", L"Focus", s.dof.focus, photo::minFocus, photo::maxFocus);
    s.dof.fNumber = number(L"DepthOfField", L"FNumber", s.dof.fNumber, photo::minFNumber, photo::maxFNumber);
    s.dof.boost = number(L"DepthOfField", L"Boost", s.dof.boost, 0, photo::maxBoost);
    s.grade = photo::grade_from_ini([](const char *name) {
        wchar_t key[64];
        swprintf(key, 64, L"%hs", name);
        const std::wstring value = read(L"Grade", key);
        return std::string(value.begin(), value.end());
    });
    const std::wstring language = read(L"UI", L"Language");
    s.korean = language.empty() ? PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN : language == L"ko";
    settings = s;
}

void save_settings() {
    const Settings &s = settings;
    write(L"Camera", L"Speed", s.camera.speed);
    write(L"Camera", L"Sensitivity", s.camera.sensitivity);
    write(L"Capture", L"Resolution", float(s.grid));
    write(L"Capture", L"HideHud", s.hideHudInPhotos);
    write(L"DepthOfField", L"Focus", s.dof.focus);
    write(L"DepthOfField", L"FNumber", s.dof.fNumber);
    write(L"DepthOfField", L"Boost", s.dof.boost);
    for (const auto &[name, value] : photo::grade_to_ini(s.grade)) {
        wchar_t key[64];
        swprintf(key, 64, L"%hs", name);
        write(L"Grade", key, value);
    }
}
