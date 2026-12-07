#include "../src/grade_presets.h"
#include <cstdio>
#include <cstdlib>
#include <set>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

bool same(const photo::Grade &a, const photo::Grade &b) {
    bool equal = a.enabled == b.enabled && a.filter == b.filter && a.bloom == b.bloom;
    for (const auto &key : photo::gradeKeys) equal &= a.*key.member == b.*key.member;
    return equal;
}

int main() {
    using namespace photo;
    const auto &defaults = default_grades();
    std::set<std::string> names;
    bool inRange = true, distinct = true, roundTrip = true;
    for (const auto &d : defaults) {
        names.insert(d.en);
        names.insert(d.ko);
        for (const auto &key : gradeKeys) inRange &= d.grade.*key.member >= key.min && d.grade.*key.member <= key.max;
        inRange &= d.grade.enabled && d.grade.filter >= 0 && d.grade.filter < int(colorFilterCount);
        distinct &= d.grade.applies(true) && grade_name_valid(d.en) && grade_name_valid(d.ko);
        NamedGrade back;
        roundTrip &= decode_grade_preset(encode_grade_preset({d.en, d.grade}), back) && same(back.grade, d.grade) && back.fNumber == 0;
    }
    check(defaults.size() >= 5 && names.size() == defaults.size() * 2, "at least five default looks with unique names in both languages");
    check(inRange, "every default value lies inside its INI range");
    check(distinct, "every default changes the image and has a valid name");
    check(roundTrip, "defaults survive the INI encoding unchanged, without touching the lens");
    bool bloomUsed = false, hdfUsed = false, halationUsed = false, monoUsed = false;
    for (const auto &d : defaults) {
        bloomUsed |= d.grade.bloom;
        hdfUsed |= d.grade.hdf > 0;
        halationUsed |= d.grade.halation > 0;
        monoUsed |= d.grade.filter == int(ColorFilter::Mono);
    }
    check(bloomUsed && hdfUsed && halationUsed && monoUsed, "the defaults show bloom, diffusion, halation and monochrome");

    NamedGrade saved{"Mine", {}, 2.8f, 4};
    saved.grade.ev = -.5f, saved.grade.halation = .3f, saved.grade.filter = 2;
    NamedGrade back;
    check(decode_grade_preset(encode_grade_preset(saved), back) && same(back.grade, saved.grade) && back.fNumber == 2.8f && back.boost == 4,
          "a user preset keeps its look and blur level");
    check(decode_grade_preset("ExposureEV:0.5;Filter:1", back) && back.grade.ev == .5f && back.grade.filter == 1 && back.grade.hdf == 0 &&
          back.fNumber == 0, "values written by an older version load with the newer effects off");
    check(!decode_grade_preset("", back) && !decode_grade_preset("garbage", back) && !decode_grade_preset(":1", back),
          "an unreadable entry is rejected");

    // Migration of the three fixed slots: nothing is lost, names stay unique.
    Grade a, b, c;
    a.ev = 1, b.temperature = -.4f, c.grain = .2f;
    const std::string korean = "\xEB\x94\xB0\xEB\x9C\xBB\xED\x95\x9C"; // 따뜻한
    std::string longName;
    while (longName.size() + korean.size() <= kGradeNameBytes) longName += korean;
    const std::vector<LegacyGradeSlot> slots{{1, "Day", a, 4, 2}, {2, "", b, 0, 0}, {3, "Day", c, 0, 0}};
    const auto migrated = migrate_grade_slots(slots);
    check(migrated.size() == 3 && migrated[0].name == "Day" && migrated[1].name == "Preset 2" && migrated[2].name == "Day+2" &&
          migrated[0].grade.ev == 1 && migrated[0].fNumber == 4 && migrated[1].grade.temperature == -.4f && migrated[2].grade.grain == .2f,
          "the old slots move into the list in order with their looks, blur and unique names");
    const auto twins = migrate_grade_slots({{1, longName, a, 0, 0}, {2, longName, b, 0, 0}});
    check(twins[1].name.size() <= kGradeNameBytes && twins[1].name != twins[0].name &&
          twins[1].name.compare(twins[1].name.size() - 2, 2, "+2") == 0 && twins[1].name.find(korean) == 0 &&
          (twins[1].name.size() - 2) % korean.size() == 0,
          "a long Korean name is shortened on a character boundary to make room for the suffix");

    // Seeding the first list: old slots, then the defaults (a slot already named like a default keeps it).
    auto list = seed_grade_presets({{1, "Natural", a, 0, 0}});
    check(list.size() == defaults.size() && list[0].grade.ev == 1 && find_grade(list, "Warm Film") == 1,
          "the first list holds the old slots and the default looks once each");
    bool english = true;
    for (const auto &p : seed_grade_presets({}))
        for (unsigned char ch : p.name) english &= ch < 0x80;
    check(english && seed_grade_presets({})[3].name == "High-Key Soft", "defaults have English names in every panel language");

    // Defaults are ordinary entries: overwrite, rename and delete them.
    NamedGrade edited{"Warm Film", b, 0, 0};
    const int at = upsert_grade(list, edited);
    check(at == 1 && list.size() == defaults.size() && list[1].grade.temperature == -.4f, "saving under an existing name overwrites it");
    check(upsert_grade(list, {"New look", c, 0, 0}) == int(defaults.size()) && list.back().grade.grain == .2f,
          "saving under a new name appends");
    check(!rename_grade(list, 0, "Warm Film") && rename_grade(list, 0, "Daylight") && list[0].name == "Daylight" &&
          !rename_grade(list, 0, "   "), "renaming refuses a taken or blank name");
    const int monochrome = find_grade(list, "Monochrome");
    check(remove_grade(list, monochrome) && find_grade(list, "Monochrome") < 0 && !remove_grade(list, 99), "a default look can be deleted");

    // Restore: only the missing defaults come back; edited and user presets stay as they are.
    const auto before = list.size();
    const int added = restore_default_grades(list);
    check(added == 2 && list.size() == before + 2 && find_grade(list, "Monochrome") >= 0 && find_grade(list, "Natural") >= 0 &&
          list[find_grade(list, "Warm Film")].grade.temperature == -.4f && find_grade(list, "New look") >= 0,
          "restoring adds back the missing defaults without touching the others");
    check(restore_default_grades(list) == 0, "restoring twice adds nothing");
    {
        std::vector<NamedGrade> legacy{{"\xED\x9D\x91\xEB\xB0\xB1", a, 0, 0}, {"Warm film", b, 0, 0}}; // 흑백
        check(restore_default_grades(legacy) == int(defaults.size()) - 2, "restore also recognises the earlier Korean and lower-case names");
    }
    // 0.21.8 seeded the same looks with twice the grain and bloom threshold 1; unedited copies are updated.
    {
        bool matches = true;
        unsigned v218 = 0, v219 = 0;
        for (const auto &b : previous_default_grades()) {
            const auto *d = default_named(b.en);
            matches &= d && d == default_named(b.ko);
            if (!d) break;
            NamedGrade old;
            auto expected = d->grade;
            const bool first = std::string(b.version) == "0.21.8";
            (first ? v218 : v219) += 1;
            // 0.21.8: grain 2/1.75 x 1.75 of 0.21.9 doubled, bloom threshold 1; 0.21.9: grain / 1.75.
            expected.grain = first ? expected.grain / 1.75f * 2 : expected.grain / 1.75f;
            if (first) expected.bloomThreshold = 1;
            matches &= decode_grade_preset(b.values, old) && std::fabs(old.grade.grain - expected.grain) < 1e-6f;
            old.grade.grain = expected.grain;
            matches &= same(old.grade, expected);
        }
        check(matches && v218 == defaults.size() && v219 == 3,
              "earlier default looks differ from today's only in grain strength (and the 0.21.8 bloom threshold)");
        std::vector<NamedGrade> stored;
        for (std::size_t i = 0; i < 3; ++i) {
            NamedGrade old;
            decode_grade_preset(previous_default_grades()[i].values, old);
            old.name = i == 0 ? defaults[i].ko : defaults[i].en;
            stored.push_back(old);
        }
        stored[1].grade.vignette = .5f;  // edited by the user
        stored[2].fNumber = 2.8f;        // overwritten with a blur level: the user's
        stored.push_back({"Mine", stored[0].grade, 0, 0});
        const auto edited = stored[1].grade, mine = stored[3].grade;
        check(upgrade_default_grades(stored) == 1 && same(stored[0].grade, defaults[0].grade) && same(stored[1].grade, edited) &&
                  stored[2].grade.bloomThreshold == 1 && same(stored[3].grade, mine),
              "only unedited seeded defaults are updated; edited ones and user presets stay");
        check(upgrade_default_grades(stored) == 0, "updating twice changes nothing");
        std::vector<NamedGrade> stored219;
        for (const auto &b : previous_default_grades()) {
            if (std::string(b.version) != "0.21.9") continue;
            NamedGrade old;
            decode_grade_preset(b.values, old);
            old.name = b.ko;
            stored219.push_back(old);
        }
        bool raised = upgrade_default_grades(stored219) == 3;
        for (const auto &p : stored219)
            for (const auto &d : defaults)
                if (p.name == d.en) raised &= same(p.grade, d.grade);
        check(raised, "unedited 0.21.9 defaults get the stronger grain");
        bool renamed = true;
        for (const auto &p : stored219) renamed &= default_named(p.name) && p.name == default_named(p.name)->en;
        check(renamed, "their Korean names become the English default names");
    }
    // Names only: an edited default under its old name gets the English name but keeps its values; a
    // name another preset already holds, and the user's own presets, stay.
    {
        Grade warm = defaults[1].grade;
        warm.vignette = .6f;
        std::vector<NamedGrade> list{{defaults[1].ko, warm, 0, 0}, {"Warm film", warm, 0, 0}, {defaults[4].ko, a, 0, 0},
                                     {"Monochrome", c, 0, 0}, {"My look", b, 0, 0}, {"Cool cinematic", defaults[2].grade, 0, 0}};
        const int changed = upgrade_default_grades(list);
        check(changed == 2 && list[0].name == "Warm Film" && list[0].grade.vignette == .6f && list[1].name == "Warm film" &&
                  list[2].name == defaults[4].ko && list[3].grade.grain == .2f && list[4].name == "My look" && list[5].name == "Cool Cinematic",
              "old default names become English unless the English name is taken; user presets keep theirs");
        check(upgrade_default_grades(list) == 0, "renaming twice changes nothing");
    }
    for (const auto &d : defaults)
        if (d.grade.bloom && d.grade.bloomThreshold != .8f) check(false, "bloom looks use threshold 0.8");
    std::puts("26 checks passed");
}
