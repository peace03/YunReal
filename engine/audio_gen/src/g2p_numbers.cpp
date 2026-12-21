// Item 215 (Phase E5): English number reading for the G2P (cardinals, decimals, ordinals, years)
// and the Hangul check.

#include "yunreal/audio_gen/g2p.hpp"

#include <array>
#include <cctype>

namespace yr::audio_gen {

namespace {

constexpr std::array<const char*, 20> kOnes = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
                                               "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen",
                                               "seventeen", "eighteen", "nineteen"};
constexpr std::array<const char*, 10> kTens = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};

void below_thousand(u64 n, std::string& out) {
    const auto add = [&out](const std::string& w) { out += (out.empty() ? "" : " ") + w; };
    if (n >= 100) {
        add(kOnes[n / 100]);
        add("hundred");
        n %= 100;
    }
    if (n >= 20) {
        add(kTens[n / 10]);
        if (n % 10) add(kOnes[n % 10]);
    } else if (n > 0) {
        add(kOnes[n]);
    }
}

[[nodiscard]] std::string cardinal(u64 n) {
    if (n == 0) return "zero";
    static constexpr std::array<std::pair<u64, const char*>, 4> kScale = {
        {{1'000'000'000'000ull, "trillion"}, {1'000'000'000ull, "billion"}, {1'000'000ull, "million"}, {1'000ull, "thousand"}}};
    std::string out;
    for (const auto& [v, name] : kScale) {
        if (n >= v) {
            std::string part;
            below_thousand(n / v, part);
            out += (out.empty() ? "" : " ") + part + " " + name;
            n %= v;
        }
    }
    if (n > 0) {
        std::string part;
        below_thousand(n, part);
        out += (out.empty() ? "" : " ") + part;
    }
    return out;
}

[[nodiscard]] std::string ordinalize(std::string words) {
    const usize sp = words.rfind(' ');
    std::string last = words.substr(sp == std::string::npos ? 0 : sp + 1);
    std::string head = sp == std::string::npos ? "" : words.substr(0, sp + 1);
    static constexpr std::array<std::pair<const char*, const char*>, 9> kIrregular = {
        {{"one", "first"}, {"two", "second"}, {"three", "third"}, {"five", "fifth"}, {"eight", "eighth"},
         {"nine", "ninth"}, {"twelve", "twelfth"}, {"twenty", "twentieth"}, {"thirty", "thirtieth"}}};
    for (const auto& [a, b] : kIrregular) {
        if (last == a) return head + b;
    }
    if (last.ends_with("y")) return head + last.substr(0, last.size() - 1) + "ieth";
    return head + last + "th";
}

} // namespace

std::string spell_number(std::string_view token) {
    std::string digits;
    std::string frac;
    bool ordinal = false;
    bool commas = false;
    usize i = 0;
    for (; i < token.size(); ++i) {
        const char c = token[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            digits += c;
        } else if (c == ',' && !digits.empty()) {
            commas = true;
        } else {
            break;
        }
    }
    if (digits.empty() || digits.size() > 15) return {};
    if (i < token.size() && token[i] == '.') {
        for (++i; i < token.size() && std::isdigit(static_cast<unsigned char>(token[i])); ++i) frac += token[i];
        if (frac.empty()) return {};
    }
    if (i < token.size()) {
        const std::string_view suffix = token.substr(i);
        if (suffix == "st" || suffix == "nd" || suffix == "rd" || suffix == "th") {
            ordinal = true;
        } else if (suffix == "s" && digits.size() == 4) {
            ordinal = false; // "1990s" handled below as a year plural
        } else {
            return {};
        }
    }
    const u64 n = std::stoull(digits);
    std::string out;
    // Years read in pairs: 1100-1999 and 2010-2099 without separators ("nineteen eighty four").
    if (!commas && frac.empty() && !ordinal && digits.size() == 4 && ((n >= 1100 && n <= 1999) || (n >= 2010 && n <= 2099)) &&
        n % 100 != 0) {
        out = cardinal(n / 100);
        const u64 lo = n % 100;
        out += lo < 10 ? " oh " + cardinal(lo) : " " + cardinal(lo);
    } else {
        out = cardinal(n);
    }
    if (ordinal) out = ordinalize(out);
    if (!frac.empty()) {
        out += " point";
        for (char c : frac) out += std::string(" ") + kOnes[static_cast<usize>(c - '0')];
    }
    if (i < token.size() && token.substr(i) == "s") {
        out = out.ends_with("y") ? out.substr(0, out.size() - 1) + "ies" : out + "s";
    }
    return out;
}

bool contains_hangul(std::string_view text) {
    for (usize i = 0; i + 2 < text.size(); ++i) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        if ((b0 & 0xF0) != 0xE0) continue;
        const u32 cp = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                       (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
        if ((cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F)) return true;
    }
    return false;
}

} // namespace yr::audio_gen
