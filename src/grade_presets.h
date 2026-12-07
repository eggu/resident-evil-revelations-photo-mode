#pragma once
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include "grading.h"
#include "lens.h"

// Colour presets (보정 > 프리셋), shaped like the lighting presets: one named list stored as
// [GradePresets] Count, Name<k> and Values<k>, each value list being "Key:value;Key:value" with the
// grade INI keys plus FNumber and BlurMultiplier (0: blur not stored). The default looks are ordinary
// entries seeded into the list once; the user may overwrite, rename or delete them, and
// restore_default_grades adds back the ones that are missing.
// Pure, for tests/grade_presets.cpp.
namespace photo {
struct NamedGrade {
    std::string name; // UTF-8
    Grade grade;
    float fNumber = 0, boost = 0; // the blur level saved with the look; 0 leaves the lens alone
};

// Default looks carry English names in every panel language. `ko` and `legacyEn` are the names
// earlier versions seeded (Korean UI, lower-case English); they are only used to recognise old copies.
struct DefaultGrade {
    const char *en, *ko;
    Grade grade;
    const char *legacyEn = nullptr;
};

namespace detail {
inline Grade look(void (*set)(Grade &)) {
    Grade g;
    set(g);
    return g;
}
}

// Default looks. Every value stays inside the INI key ranges (checked by the test) and well away
// from the extremes, so each one reads as a starting point rather than an effect demo.
inline const std::vector<DefaultGrade> &default_grades() {
    static const std::vector<DefaultGrade> list = {
        {"Natural", "자연스럽게", detail::look([](Grade &g) {
             g.contrast = 1.05f, g.highlights = -.1f, g.shadows = .1f, g.vibrance = .15f;
         })},
        {"Warm Film", "따뜻한 필름", detail::look([](Grade &g) {
             g.contrast = 1.05f, g.temperature = .3f, g.tint = .05f, g.vibrance = .1f, g.blacks = .1f;
             g.vignette = .25f, g.grain = .0525f, g.grainSize = .5f;
             g.halation = .2f, g.halationThreshold = .75f, g.halationRadius = .012f;
         }), "Warm film"},
        {"Cool Cinematic", "차가운 시네마틱", detail::look([](Grade &g) {
             g.contrast = 1.15f, g.highlights = -.15f, g.shadows = -.05f, g.temperature = -.2f, g.saturation = .9f;
             g.filter = int(ColorFilter::Cinematic);
             g.vignette = .35f, g.vignetteRadius = .5f, g.vignetteSoftness = .5f;
             g.bloom = true, g.bloomIntensity = 1.2f, g.bloomThreshold = .8f;
         }), "Cool cinematic"},
        {"High-Key Soft", "하이키 소프트", detail::look([](Grade &g) {
             g.ev = .35f, g.contrast = .9f, g.highlights = -.1f, g.shadows = .2f, g.saturation = .9f;
             g.hdf = .45f, g.hdfThreshold = .45f, g.hdfRadius = .05f;
         }), "High-key soft"},
        {"Monochrome", "흑백", detail::look([](Grade &g) {
             g.contrast = 1.2f, g.whites = .1f, g.blacks = -.1f, g.filter = int(ColorFilter::Mono);
             g.vignette = .2f, g.grain = .07f, g.grainSize = .5f;
         })},
        {"Vintage Halation", "빈티지 할레이션", detail::look([](Grade &g) {
             g.contrast = .95f, g.temperature = .15f, g.saturation = .85f, g.filter = int(ColorFilter::Faded);
             g.vignette = .3f, g.grain = .0875f, g.grainSize = 1;
             g.hdf = .15f, g.hdfThreshold = .6f, g.hdfRadius = .04f;
             g.halation = .5f, g.halationThreshold = .65f, g.halationRadius = .02f;
         }), "Vintage halation"},
    };
    return list;
}

inline std::string encode_grade_preset(const NamedGrade &p) {
    std::string out;
    auto values = grade_to_ini(p.grade);
    values.emplace_back("FNumber", p.fNumber);
    values.emplace_back("BlurMultiplier", p.boost);
    for (const auto &[key, value] : values) {
        char item[64];
        snprintf(item, sizeof item, "%s%s:%.6g", out.empty() ? "" : ";", key, value);
        out += item;
    }
    return out;
}

// Missing or out-of-range keys keep their defaults (older lists load with newer effects off).
inline bool decode_grade_preset(const std::string &text, NamedGrade &out) {
    std::map<std::string, std::string> values;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find(';', start);
        if (end == std::string::npos) end = text.size();
        const auto item = text.substr(start, end - start);
        const auto colon = item.find(':');
        if (colon == std::string::npos || !colon) return false;
        values[item.substr(0, colon)] = item.substr(colon + 1);
        start = end + 1;
    }
    if (values.empty()) return false;
    const auto read = [&](const char *name) {
        const auto it = values.find(name);
        return it == values.end() ? std::string() : it->second;
    };
    out.grade = grade_from_ini(read);
    float v = 0;
    out.fNumber = parse_setting(read("FNumber"), 0, maxFNumber, v) ? v : 0;
    out.boost = parse_setting(read("BlurMultiplier"), 0, maxBoost, v) ? v : 0;
    return true;
}

constexpr std::size_t kGradeNameBytes = 39;

inline bool grade_name_valid(const std::string &name) {
    return !name.empty() && name.size() <= kGradeNameBytes && name.find_first_not_of(' ') != std::string::npos;
}

inline int find_grade(const std::vector<NamedGrade> &list, const std::string &name) {
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].name == name) return int(i);
    return -1;
}

// Saves under `name`: overwrites the preset with that name, otherwise appends. Returns its index.
inline int upsert_grade(std::vector<NamedGrade> &list, const NamedGrade &preset) {
    const int at = find_grade(list, preset.name);
    if (at >= 0) {
        list[at] = preset;
        return at;
    }
    list.push_back(preset);
    return int(list.size()) - 1;
}

inline bool rename_grade(std::vector<NamedGrade> &list, int index, const std::string &name) {
    if (index < 0 || index >= int(list.size()) || !grade_name_valid(name)) return false;
    const int other = find_grade(list, name);
    if (other >= 0 && other != index) return false;
    list[index].name = name;
    return true;
}

inline bool remove_grade(std::vector<NamedGrade> &list, int index) {
    if (index < 0 || index >= int(list.size())) return false;
    list.erase(list.begin() + index);
    return true;
}

// Cuts to at most `bytes` without splitting a UTF-8 character.
inline std::string utf8_prefix(const std::string &text, std::size_t bytes) {
    if (text.size() <= bytes) return text;
    while (bytes && (static_cast<unsigned char>(text[bytes]) & 0xc0) == 0x80) --bytes;
    return text.substr(0, bytes);
}

// The three fixed slots of 0.21.7 and earlier ([Preset1..3]) become the first named list, in slot
// order. A lost or empty name becomes "Preset <slot>"; a name an earlier slot already has gets
// "+2", "+3"... until it is unique, so every saved slot survives.
struct LegacyGradeSlot {
    int slot;
    std::string name; // "" when it was lost or never set
    Grade grade;
    float fNumber, boost;
};
inline std::vector<NamedGrade> migrate_grade_slots(const std::vector<LegacyGradeSlot> &slots) {
    std::vector<NamedGrade> list;
    for (const auto &s : slots) {
        std::string base = s.name.find_first_not_of(' ') == std::string::npos ? "Preset " + std::to_string(s.slot) : s.name;
        base = utf8_prefix(base, kGradeNameBytes);
        NamedGrade p{base, s.grade, s.fNumber, s.boost};
        for (int n = 2; !grade_name_valid(p.name) || find_grade(list, p.name) >= 0; ++n) {
            const std::string suffix = "+" + std::to_string(n);
            p.name = utf8_prefix(base, kGradeNameBytes - suffix.size()) + suffix;
        }
        list.push_back(p);
    }
    return list;
}

inline bool is_default_name(const DefaultGrade &d, const std::string &name) {
    return name == d.en || name == d.ko || (d.legacyEn && name == d.legacyEn);
}
inline const DefaultGrade *default_named(const std::string &name) {
    for (const auto &d : default_grades())
        if (is_default_name(d, name)) return &d;
    return nullptr;
}

// Adds each default look none of whose names (current or earlier) is in the list, after the user's
// presets, under its English name; user presets are never changed. Returns how many it added.
inline int restore_default_grades(std::vector<NamedGrade> &list) {
    int added = 0;
    for (const auto &d : default_grades()) {
        bool present = false;
        for (const auto &p : list) present |= is_default_name(d, p.name);
        if (present) continue;
        list.push_back({d.en, d.grade, 0, 0});
        ++added;
    }
    return added;
}

// The first list (no [GradePresets] yet): the old slots, then the default looks.
inline std::vector<NamedGrade> seed_grade_presets(const std::vector<LegacyGradeSlot> &slots) {
    auto list = migrate_grade_slots(slots);
    restore_default_grades(list);
    return list;
}

// Earlier versions of the default looks: 0.21.8 (grain 3.5/1.75x today's on the old grain, bloom
// threshold 1) and 0.21.9 (grain at 1/1.75 of today's). A seeded copy that still holds exactly one of
// these was never edited, so it is replaced by the current look; an edited copy is the user's and stays.
struct PreviousDefault {
    const char *en, *ko, *values;
    const char *version = "0.21.8";
};
inline const std::vector<PreviousDefault> &previous_default_grades() {
    static const std::vector<PreviousDefault> list = {
        {"Natural", "자연스럽게", "Contrast:1.05;Highlights:-0.1;Shadows:0.1;Vibrance:0.15;BloomThreshold:1;GrainSize:1"},
        {"Warm film", "따뜻한 필름",
         "Contrast:1.05;Temperature:0.3;Tint:0.05;Vibrance:0.1;Blacks:0.1;Vignette:0.25;Grain:0.06;GrainSize:1.5;"
         "Halation:0.2;HalationThreshold:0.75;HalationRadius:0.012;BloomThreshold:1"},
        {"Cool cinematic", "차가운 시네마틱",
         "Contrast:1.15;Highlights:-0.15;Shadows:-0.05;Temperature:-0.2;Saturation:0.9;Filter:3;Vignette:0.35;"
         "VignetteRadius:0.5;VignetteSoftness:0.5;Bloom:1;BloomIntensity:1.2;BloomThreshold:1;GrainSize:1"},
        {"High-key soft", "하이키 소프트",
         "ExposureEV:0.35;Contrast:0.9;Highlights:-0.1;Shadows:0.2;Saturation:0.9;HighlightDiffusion:0.45;"
         "HighlightDiffusionThreshold:0.45;HighlightDiffusionRadius:0.05;BloomThreshold:1;GrainSize:1"},
        {"Monochrome", "흑백", "Contrast:1.2;Whites:0.1;Blacks:-0.1;Filter:1;Vignette:0.2;Grain:0.08;GrainSize:1.5;BloomThreshold:1"},
        {"Vintage halation", "빈티지 할레이션",
         "Contrast:0.95;Temperature:0.15;Saturation:0.85;Filter:6;Vignette:0.3;Grain:0.1;GrainSize:2;HighlightDiffusion:0.15;"
         "HighlightDiffusionThreshold:0.6;HighlightDiffusionRadius:0.04;Halation:0.5;HalationThreshold:0.65;HalationRadius:0.02;"
         "BloomThreshold:1"},
        {"Warm film", "따뜻한 필름",
         "Contrast:1.05;Temperature:0.3;Tint:0.05;Vibrance:0.1;Blacks:0.1;Vignette:0.25;Grain:0.03;GrainScale:0.5;"
         "Halation:0.2;HalationThreshold:0.75;HalationRadius:0.012", "0.21.9"},
        {"Monochrome", "흑백", "Contrast:1.2;Whites:0.1;Blacks:-0.1;Filter:1;Vignette:0.2;Grain:0.04;GrainScale:0.5", "0.21.9"},
        {"Vintage halation", "빈티지 할레이션",
         "Contrast:0.95;Temperature:0.15;Saturation:0.85;Filter:6;Vignette:0.3;Grain:0.05;GrainScale:1;HighlightDiffusion:0.15;"
         "HighlightDiffusionThreshold:0.6;HighlightDiffusionRadius:0.04;Halation:0.5;HalationThreshold:0.65;HalationRadius:0.02",
         "0.21.9"},
    };
    return list;
}

// Brings seeded defaults up to date: an unedited copy (still exactly an earlier version's values)
// gets the current look, and a copy still under a default's earlier name (Korean or lower-case
// English) gets its English name unless another preset already has it. Presets under any other
// name are the user's and stay. Returns how many presets changed.
inline int upgrade_default_grades(std::vector<NamedGrade> &list) {
    int upgraded = 0;
    for (auto &p : list) {
        const DefaultGrade *d = default_named(p.name);
        if (!d) continue;
        bool changed = false;
        for (const auto &b : previous_default_grades()) {
            if (!is_default_name(*d, b.en)) continue;
            NamedGrade old;
            if (p.fNumber == 0 && decode_grade_preset(b.values, old) && grade_to_ini(old.grade) == grade_to_ini(p.grade) &&
                grade_to_ini(p.grade) != grade_to_ini(d->grade)) {
                p.grade = d->grade;
                changed = true;
                break;
            }
        }
        if (p.name != d->en && find_grade(list, d->en) < 0) {
            p.name = d->en;
            changed = true;
        }
        upgraded += changed;
    }
    return upgraded;
}
}
