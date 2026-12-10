#pragma once
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// [Keys] names and default keys (Windows virtual-key codes; no windows.h so the host tests can check them).
// The order is main.cpp's Key enum and the panel's hotkey table.
namespace photo {
constexpr int keyShift = 0x100; // Shift+key chord
// FreeCameraOnly keys act only in the free camera, which keeps the keyboard from the game, so they may reuse
// the game's own keys. Every other key also reaches the game in the game and fixed cameras.
enum class KeyContext { FreeCameraOnly, AnyCamera };
struct KeyDefault { const char *ini; int key; KeyContext context; };
namespace vk {
constexpr int shift = 0x10, pageUp = 0x21, pageDown = 0x22, end = 0x23, home = 0x24, insert = 0x2d, del = 0x2e,
              enter = 0x0d, backquote = 0xc0, f1 = 0x70, comma = 0xbc, period = 0xbe, leftBracket = 0xdb,
              rightBracket = 0xdd, slash = 0xbf, semicolon = 0xba, quote = 0xde, backslash = 0xdc;
constexpr int f(int n) { return f1 + n - 1; }
}
constexpr KeyContext anyCamera = KeyContext::AnyCamera, freeOnly = KeyContext::FreeCameraOnly;
constexpr KeyDefault keyDefaults[] = {
    // Only the panel uses function keys (the game has F1-F8, other mods F6-F8). Every camera key is in the
    // [ ] \ ; ' , . / block; the scene keys are pairs in the Insert-Delete and Home-End columns.
    {"FreeCamera", vk::leftBracket, anyCamera}, {"WorldFreeze", vk::insert, anyCamera},
    {"HideHUD", vk::del, anyCamera}, {"FixedCamera", vk::rightBracket, anyCamera},
    {"Forward", 'W', freeOnly}, {"Back", 'S', freeOnly}, {"Left", 'A', freeOnly}, {"Right", 'D', freeOnly},
    {"Up", 'Z', freeOnly}, {"Down", 'X', freeOnly}, {"RollLeft", 'Q', freeOnly}, {"RollRight", 'E', freeOnly},
    {"Fast", vk::shift, freeOnly}, {"WiderFOV", 'R', freeOnly}, {"NarrowerFOV", 'F', freeOnly},
    {"ResetCamera", vk::backslash, anyCamera}, {"Panel", vk::f(5), anyCamera},
    {"CameraCycle", vk::semicolon, anyCamera}, {"CameraRelease", vk::quote, anyCamera},
    // The photo keys sit beside WASD (V, B; the game throws a grenade with G). Previous / next pairs are two
    // adjacent keys: saved cameras , . (tabs PageUp / PageDown). Every key can be changed in the INI.
    {"Capture", 'V', anyCamera}, {"NextTab", vk::pageDown, anyCamera}, {"PreviousTab", vk::pageUp, anyCamera},
    {"Preview", 'B', anyCamera}, {"CollapsePanel", vk::f(5) | keyShift, anyCamera},
    {"CameraNext", vk::period, anyCamera}, {"CameraPrevious", vk::comma, anyCamera},
    {"HideSelf", vk::home, anyCamera}, {"HidePartner", vk::end, anyCamera},
    // Saves the camera into the selected slot, next to the , . that step through the saved cameras.
    {"CameraSave", vk::slash, anyCamera},
};
constexpr size_t keyCount = sizeof keyDefaults / sizeof keyDefaults[0];
// Written to [Keys] with the defaults; an older (or missing) layout resets the whole section once.
constexpr char keyLayout[] = "rerev-1.0.1b";

// The other RERev mods' panel keys (Battle Buddy F6, Intel Map F7), F8 and the macOS-reserved F11/F12.
constexpr int reservedKeys[] = {vk::f(6), vk::f(7), vk::f(8), vk::f(11), vk::f(12)};
// RE Revelations' default keyboard (rerev.exe: assignments 0x108e7b0 into the key table 0x108e748). The game tests
// the key alone, so Shift+ does not make a key free.
constexpr int gameKeys[] = {'W', 'S', 'A', 'D', vk::shift, ' ', 'R', 'G', 'C', 0x09, 'F', 'Q', 'E', '1', '2', '3', '4',
                            vk::f(1), vk::f(2), vk::f(3), vk::f(4), vk::f(5), vk::f(6), vk::f(7), vk::f(8)};

constexpr bool same_name(const char *a, const char *b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}
// Index of a [Keys] name (keyCount when unknown, which fails the static_asserts that use it).
constexpr size_t key_index(const char *ini) {
    for (size_t i = 0; i < keyCount; ++i)
        if (same_name(keyDefaults[i].ini, ini)) return i;
    return keyCount;
}

constexpr std::array<int, keyCount> default_key_codes() {
    std::array<int, keyCount> codes{};
    for (size_t i = 0; i < keyCount; ++i) codes[i] = keyDefaults[i].key;
    return codes;
}

constexpr bool distinct_default_keys() {
    for (size_t i = 0; i < keyCount; ++i)
        for (size_t j = i + 1; j < keyCount; ++j)
            if (keyDefaults[i].key == keyDefaults[j].key) return false;
    return true;
}
static_assert(distinct_default_keys(), "two actions share a default key");

constexpr bool has_shift_variant(const int *keys, size_t count, int key) {
    if (key & keyShift) return false;
    for (size_t i = 0; i < count; ++i)
        if (keys[i] == (key | keyShift)) return true;
    return false;
}
// A binding is down: Shift+key needs Shift; a plain key is ignored under Shift when its Shift+key is bound.
constexpr bool binding_down(int binding, bool baseDown, bool shiftDown, bool shiftVariantBound) {
    if (binding & keyShift) return baseDown && shiftDown;
    return baseDown && !(shiftDown && shiftVariantBound);
}

namespace keytext {
inline bool same(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b) {
        const char x = *a >= 'a' && *a <= 'z' ? char(*a - 32) : *a, y = *b >= 'a' && *b <= 'z' ? char(*b - 32) : *b;
        if (x != y) return false;
    }
    return *a == *b;
}
constexpr struct { const char *name; int key; } named[] = {
    {"SHIFT", vk::shift}, {"HOME", vk::home}, {"END", vk::end}, {"PAGEUP", vk::pageUp}, {"PAGEDOWN", vk::pageDown},
    {"INSERT", vk::insert}, {"ENTER", vk::enter}, {"`", vk::backquote}, {"BACKQUOTE", vk::backquote},
    {"[", vk::leftBracket}, {"]", vk::rightBracket}, {",", vk::comma}, {".", vk::period}, {"/", vk::slash}, {"\\", vk::backslash},
    // ; and ' are written as words: GetPrivateProfileString may read them as a comment or a quote.
    {"SEMICOLON", vk::semicolon}, {";", vk::semicolon}, {"QUOTE", vk::quote}, {"'", vk::quote}, {"DELETE", vk::del}};
}

// "G", "F5", "SHIFT+F9", "`", "PAGEDOWN", "0x2D" ... -> key code (with keyShift), or 0 when invalid.
inline int parse_key(const char *text) {
    int modifier = 0;
    if (!strncmp(text, "SHIFT+", 6) || !strncmp(text, "Shift+", 6) || !strncmp(text, "shift+", 6)) {
        modifier = keyShift;
        text += 6;
        if (!*text) return 0;
    }
    if (strlen(text) == 1) {
        char c = text[0];
        if (c >= 'a' && c <= 'z') c = char(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c | modifier;
    }
    for (const auto &entry : keytext::named)
        if (keytext::same(text, entry.name)) return entry.key == vk::shift && modifier ? 0 : entry.key | modifier;
    const bool function = text[0] == 'F' || text[0] == 'f';
    char *end = nullptr;
    const long n = strtol(text + function, &end, function ? 10 : 0);
    if (end == text + function || *end) return 0;
    if (function) return n >= 1 && n <= 24 ? vk::f(int(n)) | modifier : 0;
    return n >= 1 && n <= 254 ? int(n) | modifier : 0;
}

// The ini spelling parse_key reads back.
inline const char *key_text(int key, char *out, size_t size) {
    const char *prefix = key & keyShift ? "SHIFT+" : "";
    const int base = key & 0xff;
    if ((base >= 'A' && base <= 'Z') || (base >= '0' && base <= '9')) snprintf(out, size, "%s%c", prefix, base);
    else if (base >= vk::f1 && base < vk::f1 + 24) snprintf(out, size, "%sF%d", prefix, base - vk::f1 + 1);
    else {
        const char *name = nullptr;
        for (const auto &entry : keytext::named)
            if (entry.key == base && !name) name = entry.name;
        if (name) snprintf(out, size, "%s%s", prefix, name);
        else snprintf(out, size, "%s0x%02X", prefix, base);
    }
    return out;
}
}
