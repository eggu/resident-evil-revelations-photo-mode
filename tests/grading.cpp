#include "../src/grading.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    Grade grade;
    check(!grade.applies(true), "neutral settings bypass the shader");
    grade.ev = 1;
    grade.gamma = 2;
    check(!grade.applies(false) && grade.applies(true), "grading requires an active photo feature");
    grade.enabled = false;
    check(!grade.applies(true) && grade.ev == 1, "comparison toggle preserves adjustments");
    auto values = grade_constants(grade);
    check(values[0] == 2 && values[2] == .5f, "one EV doubles linear intensity and gamma uses its reciprocal");
    grade.temperature = -1;
    values = grade_constants(grade);
    check(values[4] < 1 && values[5] == 1 && values[6] > 1, "a cooler tint reduces red and increases blue");
    grade.tint = 1;
    values = grade_constants(grade);
    check(values[5] < 1, "magenta tint lowers the green gain");
    grade = {};
    check(grade.enabled && !grade.applies(true), "defaults restore neutral adjustments");

    values = grade_constants(grade);
    check(values[8] == 1 && values[13] == 1 && values[18] == 1 && values[9] == 0 && values[11] == 0,
          "no filter is the identity colour matrix");
    grade.filter = int(ColorFilter::Mono);
    values = grade_constants(grade);
    check(values[8] == values[12] && values[9] == values[13] && values[10] == values[18] && grade.applies(true),
          "black and white gives every channel the same luminance");
    grade = {};
    grade.vignette = .8f;
    check(vignette_factor(grade, .5f, .5f, 2.39f) == 1 && vignette_factor(grade, 0, 0, 2.39f) < .25f &&
          vignette_factor(grade, .2f, .5f, 2.39f) > vignette_factor(grade, .02f, .5f, 2.39f),
          "the vignette darkens towards the corners of the whole image only");
    check(grain_noise(10, 20, 1, 7) == grain_noise(10, 20, 1, 7) && grain_noise(10, 20, 1, 7) != grain_noise(10, 20, 1, 8),
          "grain is fixed for one seed (one photo) and changes with the seed (each preview frame)");
    check(std::fabs(grain_feature_pixels(0, 2880) - 2 * grain_feature_pixels(0, 1440)) < 1e-5f && grain_feature_pixels(0, 720) == 1,
          "grain grows with the output resolution and is one pixel at its finest");
    // One pass over the stitched 2x2 output equals the whole-image function: no tile edge appears.
    grade.grain = .1f;
    const unsigned w = 64, h = 32;
    std::vector<std::uint8_t> row(w * 3, 128);
    apply_positional_row(grade, row.data(), h / 2, w, h, 1);
    const float left = row[(w / 2 - 1) * 3], right = row[(w / 2) * 3];
    check(std::fabs(left - right) < 40 && row[0] < row[(w / 2) * 3] + 30, "rows use whole-image coordinates across the seam");
    for (auto member : {&Grade::highlights, &Grade::shadows, &Grade::whites, &Grade::blacks, &Grade::vibrance}) {
        grade = {};
        grade.*member = .5f;
        check(grade.applies(true), "each new tone or color control can activate grading independently");
    }
    // Every field changed, so a reset that misses a field or touches another group fails.
    Grade all;
    all.enabled = false;
    all.ev = 1, all.contrast = 1.5f, all.gamma = 2, all.highlights = .1f, all.shadows = .2f, all.whites = .3f, all.blacks = .4f;
    all.temperature = .5f, all.tint = .6f, all.vibrance = .7f, all.saturation = 1.8f;
    all.filter = 3, all.vignette = .9f, all.vignetteRadius = .1f, all.vignetteSoftness = .2f, all.grain = .25f, all.grainSize = 5;
    const auto exposure = [](const Grade &g) { return std::array<float, 7>{g.ev, g.contrast, g.gamma, g.highlights, g.shadows, g.whites, g.blacks}; };
    const auto color = [](const Grade &g) { return std::array<float, 4>{g.temperature, g.tint, g.vibrance, g.saturation}; };
    const auto effects = [](const Grade &g) {
        return std::array<float, 6>{float(g.filter), g.vignette, g.vignetteRadius, g.vignetteSoftness, g.grain, g.grainSize};
    };
    const Grade neutral;
    auto r = reset_group(all, GradeGroup::Exposure);
    check(exposure(r) == exposure(neutral) && color(r) == color(all) && effects(r) == effects(all) && !r.enabled,
          "the exposure reset restores only exposure");
    r = reset_group(all, GradeGroup::Color);
    check(color(r) == color(neutral) && exposure(r) == exposure(all) && effects(r) == effects(all) && !r.enabled,
          "the colour reset restores only colour");
    r = reset_group(all, GradeGroup::Effects);
    check(effects(r) == effects(neutral) && exposure(r) == exposure(all) && color(r) == color(all) && !r.enabled,
          "the effects reset restores only effects");
    r = reset_group(reset_group(reset_group(all, GradeGroup::Exposure), GradeGroup::Color), GradeGroup::Effects);
    r.enabled = true;
    check(!r.applies(true) && grade_constants(r) == grade_constants(neutral), "the three resets together cover every field");
    // Every INI key belongs to exactly one reset group, and the effects reset covers the new effects.
    {
        bool single = true;
        for (const auto &key : gradeKeys) {
            Grade changed;
            changed.*key.member = changed.*key.member == key.max ? key.min : key.max;
            int owners = 0;
            for (auto group : {GradeGroup::Exposure, GradeGroup::Color, GradeGroup::Effects})
                owners += reset_group(changed, group).*key.member == Grade{}.*key.member;
            single &= owners == 1;
        }
        Grade fx;
        fx.bloom = true, fx.bloomIntensity = 2, fx.hdf = .5f, fx.halation = .5f, fx.halationRadius = .05f;
        const auto r = reset_group(fx, GradeGroup::Effects);
        check(single && !r.bloom && r.bloomIntensity == 1 && r.hdf == 0 && r.halation == 0 && r.halationRadius == Grade{}.halationRadius,
              "every saved value has one reset owner; the effects reset clears bloom, diffusion and halation");
    }
    {
        Grade glow;
        glow.hdf = .2f;
        check(glow.applies(true) && !glow.applies(false), "diffusion alone turns the colour pass on");
        glow.bloom = true;
        check(!bloom_user(glow, false).on && bloom_user(glow, true).on && !bloom_user(Grade{}, true).on,
              "the bloom override follows the photo features and its switch");
        glow.enabled = false;
        check(!bloom_user(glow, true).on, "the comparison switch also releases the engine bloom");
    }
    // A preset written before 0.21.7 (no bloom or glow keys) loads with the new effects off.
    {
        const std::map<std::string, std::string> old{{"Enabled", "1"}, {"ExposureEV", "0.5"}, {"Filter", "3"},
                                                     {"Vignette", "0.4"}, {"GrainSize", "2"}};
        const auto read = [&](const std::map<std::string, std::string> &ini) {
            return [&ini](const char *name) { auto it = ini.find(name); return it == ini.end() ? std::string() : it->second; };
        };
        const auto g = grade_from_ini(read(old));
        const Grade d;
        check(g.ev == .5f && g.filter == 3 && g.vignette == .4f && g.grainSize == 1 && !g.bloom && g.bloomIntensity == 1 &&
              g.hdf == 0 && g.halation == 0 && g.hdfRadius == d.hdfRadius && g.halationThreshold == d.halationThreshold,
              "an old preset keeps its values (grain size 2 becomes 1, the same grain) and gets the new effects at their defaults");
        auto both = old;
        both["GrainScale"] = "0.5";
        check(grade_from_ini(read(both)).grainSize == .5f && Grade{}.grainSize == 0 && Grade{}.bloomThreshold == .8f,
              "the new grain size key wins over the old one; size 0 and bloom threshold 0.8 are the defaults");
        Grade saved;
        saved.ev = -1.25f, saved.bloom = true, saved.bloomSpread = 2.5f, saved.bloomTint = -.5f, saved.hdf = .35f;
        saved.hdfRadius = .06f, saved.halation = .7f, saved.halationThreshold = .8f, saved.filter = 2, saved.enabled = false;
        std::map<std::string, std::string> ini;
        for (const auto &[name, value] : grade_to_ini(saved)) {
            char text[32];
            std::snprintf(text, sizeof text, "%.6g", value);
            ini[name] = text;
        }
        const auto back = grade_from_ini(read(ini));
        bool same = back.enabled == saved.enabled && back.filter == saved.filter && back.bloom == saved.bloom;
        for (const auto &key : gradeKeys) same &= back.*key.member == saved.*key.member;
        check(same, "save and load round-trip every value");
        ini["HighlightDiffusion"] = "7";
        ini["Halation"] = "abc";
        const auto bad = grade_from_ini(read(ini));
        check(bad.hdf == 0 && bad.halation == 0 && bad.ev == saved.ev, "out-of-range or broken values fall back to the default");
    }
    std::puts("30 checks passed");
}
