#include "../src/ini_text.h"
#include <cstdio>
#include <cstdlib>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    const std::string korean = "\xed\x94\x84\xeb\xa6\xac\xec\x85\x8b 1";   // "프리셋 1" in UTF-8
    const auto stored = encode_ini_text(korean);
    bool ascii = true;
    for (const unsigned char c : stored) ascii &= c < 0x80;
    check(ascii && stored.compare(0, 3, "u8:") == 0, "a Korean name is stored as ASCII-safe hex");
    const auto read = decode_ini_text(stored, nullptr);
    check(read.status == IniText::Ok && read.utf8 == korean, "the Korean name reads back unchanged (round trip)");
    check(encode_ini_text("Portrait 2") == "Portrait 2" && decode_ini_text("Portrait 2", nullptr).utf8 == "Portrait 2",
          "plain ASCII names stay readable in the INI");
    check(decode_ini_text(encode_ini_text("u8:trick"), nullptr).utf8 == "u8:trick", "a name that starts like the marker survives");
    check(decode_ini_text(korean, nullptr).status == IniText::Recovered && decode_ini_text(korean, nullptr).utf8 == korean,
          "an older raw UTF-8 value is still read");
    const std::string cp949 = "\xc7\xc1\xb8\xae\xbc\xc2";                 // "프리셋" in CP949
    const auto legacy = [&](const std::string &bytes) { return bytes == cp949 ? std::string("\xed\x94\x84\xeb\xa6\xac\xec\x85\x8b") : std::string(); };
    const auto converted = decode_ini_text(cp949, legacy);
    check(converted.status == IniText::Recovered && converted.utf8 == "\xed\x94\x84\xeb\xa6\xac\xec\x85\x8b",
          "a value saved in CP949 is converted to UTF-8");
    const std::string damaged = "?\x84\xeb\xa6\xac??1";                   // what 0.12.1 left in the INI
    check(decode_ini_text(damaged, legacy).status == IniText::Lost, "a name already turned into '?' is reported as lost");
    check(valid_utf8(korean) && !valid_utf8(cp949) && !valid_utf8("\xed\x94"), "UTF-8 validation");
    std::puts("8 checks passed");
}
