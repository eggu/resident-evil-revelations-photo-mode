#pragma once
#include <functional>
#include <string>

// Names typed in the panel are UTF-8. The INI is an ANSI file written through the A/W profile APIs,
// which pass text through the system code page and turned Korean names into '?' (0.12.1-0.12.2).
// Non-ASCII text is therefore stored as "u8:" + hex bytes, which every code page keeps.
namespace photo {
inline bool valid_utf8(const std::string &text) {
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = text[i];
        const int extra = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
        if (extra < 0 || i + extra >= text.size() + (extra == 0)) return false;
        for (int k = 1; k <= extra; ++k)
            if ((static_cast<unsigned char>(text[i + k]) & 0xc0) != 0x80) return false;
        i += extra + 1;
    }
    return true;
}

inline std::string encode_ini_text(const std::string &utf8) {
    bool plain = utf8.compare(0, 3, "u8:") != 0;
    for (const unsigned char c : utf8) plain &= c >= 0x20 && c < 0x7f && c != ';';
    if (plain) return utf8;
    static const char digits[] = "0123456789abcdef";
    std::string out = "u8:";
    for (const unsigned char c : utf8) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

enum class IniText { Ok, Recovered, Lost };
struct DecodedText { std::string utf8; IniText status; };

// legacy converts bytes in the old code page (CP949) to UTF-8, or returns "" when they are not valid.
inline DecodedText decode_ini_text(const std::string &raw, const std::function<std::string(const std::string &)> &legacy) {
    if (raw.compare(0, 3, "u8:") == 0) {
        std::string out;
        const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        for (std::size_t i = 3; i + 1 < raw.size(); i += 2) {
            const int hi = hex(raw[i]), lo = hex(raw[i + 1]);
            if (hi < 0 || lo < 0) return {"", IniText::Lost};
            out += char(hi * 16 + lo);
        }
        return valid_utf8(out) ? DecodedText{out, IniText::Ok} : DecodedText{"", IniText::Lost};
    }
    bool high = false, question = false;
    for (const unsigned char c : raw) {
        high |= c >= 0x80;
        question |= c == '?';
    }
    if (!high) return {raw, IniText::Ok};
    // A code-page conversion that failed left '?' between the remaining bytes: the name is gone.
    if (question) return {"", IniText::Lost};
    if (valid_utf8(raw)) return {raw, IniText::Recovered};
    const std::string converted = legacy ? legacy(raw) : std::string();
    return converted.empty() ? DecodedText{"", IniText::Lost} : DecodedText{converted, IniText::Recovered};
}
}
