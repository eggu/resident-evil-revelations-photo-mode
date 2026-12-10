#include "../src/key_defaults.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void check(bool passed, const char *name) {
    if (!passed) {
        std::fprintf(stderr, "FAIL %s\n", name);
        std::exit(1);
    }
    std::printf("PASS %s\n", name);
}

int main() {
    using namespace photo;
    check(distinct_default_keys(), "no two actions share a default key");
    bool names = true;
    for (size_t i = 0; i < keyCount; ++i)
        for (size_t j = i + 1; j < keyCount; ++j) names &= std::strcmp(keyDefaults[i].ini, keyDefaults[j].ini) != 0;
    check(names, "every [Keys] name is unique");
    for (const auto &k : keyDefaults) {
        const int base = k.key & 0xff;
        for (int other : reservedKeys) check(base != other, "defaults leave the other mods' F6-F7, F8 and F11/F12 free");
        if (k.context != KeyContext::AnyCamera) continue;
        // Keys that also reach the game avoid the free camera keys, Shift variants by their base key.
        for (const auto &f : keyDefaults)
            if (f.context == KeyContext::FreeCameraOnly) check(base != (f.key & 0xff), "any-camera keys avoid the free camera keys");
    }
    for (const auto &k : keyDefaults) {
        char text[24];
        check(parse_key(key_text(k.key, text, sizeof text)) == k.key, "every default survives the ini round trip");
    }
    check(parse_key("shift+f9") == (vk::f(9) | keyShift) && parse_key("SHIFT+`") == (vk::backquote | keyShift) &&
          parse_key("pagedown") == vk::pageDown && parse_key("0x2D") == vk::insert && parse_key("g") == 'G',
          "the parser reads SHIFT+ with any key, names, numbers and letters");
    check(!parse_key("") && !parse_key("SHIFT+") && !parse_key("SHIFT+SHIFT") && !parse_key("F25") && !parse_key("WHAT"),
          "the parser rejects empty, bare-modifier and unknown values");
    const auto codes = default_key_codes();
    const int f5 = codes[key_index("Panel")];
    check(codes[key_index("CollapsePanel")] == (f5 | keyShift) && has_shift_variant(codes.data(), codes.size(), f5),
          "fold is Shift + the panel key");
    check(binding_down(f5, true, false, true) && !binding_down(f5, true, true, true) &&
          binding_down(f5 | keyShift, true, true, true) && !binding_down(f5 | keyShift, true, false, true),
          "Shift+F5 folds without also closing the panel; F5 alone opens it");
    for (const auto &k : keyDefaults) {
        const int base = k.key & 0xff;
        check(base < vk::f1 || base >= vk::f1 + 24 || base == f5, "only the panel uses function keys");
        if (k.context == KeyContext::AnyCamera && base != f5)
            for (int game : gameKeys) check(base != game, "keys that reach the game avoid its default keys");
    }
    check(binding_down('G', true, true, false), "a key without a Shift variant still works while Shift (fast) is held");
    check(codes[key_index("CameraPrevious")] == vk::comma && codes[key_index("CameraNext")] == vk::period &&
          parse_key("[") == vk::leftBracket && parse_key(".") == vk::period && codes[key_index("CameraSave")] == vk::slash,
          "previous / next pairs are adjacent keys (, .), read from the ini as typed");
    for (const char *pair : {"CameraNext", "CameraPrevious", "NextTab", "PreviousTab"})
        check(!(codes[key_index(pair)] & keyShift), "no previous / next pair uses Shift");
    check(parse_key("SEMICOLON") == vk::semicolon && parse_key(";") == vk::semicolon && parse_key("'") == vk::quote &&
          parse_key("\\") == vk::backslash && parse_key("delete") == vk::del,
          "the camera block keys and Delete read back from the ini");
    check(key_index("Nope") == keyCount && key_index("Capture") < keyCount, "key names resolve to their index");
}
