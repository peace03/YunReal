// Item 215 (Phase E5): English G2P, a C++ rewrite of the dictionary path of hexgrad/misaki
// (Apache-2.0, misaki/en.py @ fba1236: Lexicon.lookup / get_word / stem_s / stem_ed / stem_ing /
// get_NNP / apply_stress and a subset of get_special_case). The lexicon JSON is read from the model
// cache. No POS tagger and no fallback network or espeak-ng: unknown words are reported.

#include "yunreal/audio_gen/g2p.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <unordered_map>
#include <variant>

namespace yr::audio_gen {

namespace {

using Phon = std::u32string;
constexpr char32_t kPrimary = U'\u02C8', kSecondary = U'\u02CC';
const Phon kVowels = U"AIOQWYaiu\u00E6\u0251\u0252\u0254\u0259\u025B\u025C\u026A\u028A\u028C\u1D7B";
const Phon kTaus = U"AIOWYiu\u00E6\u0251\u0259\u025B\u026A\u0279\u028A\u028C";

[[nodiscard]] bool has(const Phon& set, char32_t c) { return set.find(c) != Phon::npos; }

[[nodiscard]] Phon from_utf8(std::string_view s) {
    Phon out;
    for (usize i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        char32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
        for (int k = 1; k < n && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        out.push_back(cp);
        i += n;
    }
    return out;
}

[[nodiscard]] std::string to_utf8(const Phon& p) {
    std::string out;
    for (char32_t c : p) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

[[nodiscard]] std::string lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}
[[nodiscard]] std::string upper(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return o;
}
[[nodiscard]] std::string capitalize(std::string_view s) {
    std::string o = lower(s);
    if (!o.empty()) o[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(o[0])));
    return o;
}
[[nodiscard]] bool is_alpha(std::string_view s) {
    return !s.empty() && std::ranges::all_of(s, [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
}

// misaki apply_stress: stress < -1 strips, -1 (or 0 with a primary) demotes, 0/0.5/1 adds a
// secondary before the first vowel when none, >= 1 promotes a lone secondary, > 1 adds a primary.
[[nodiscard]] Phon restress(Phon ps) {
    for (usize i = 0; i < ps.size(); ++i) {
        if (ps[i] != kPrimary && ps[i] != kSecondary) continue;
        usize j = i;
        while (j < ps.size() && !has(kVowels, ps[j])) ++j;
        if (j < ps.size() && j > i + 1) {
            const char32_t s = ps[i];
            ps.erase(i, 1);
            ps.insert(j - 1, 1, s);
        }
    }
    return ps;
}

[[nodiscard]] Phon apply_stress(Phon ps, std::optional<f32> stress) {
    const auto no_marks = [&] { return ps.find(kPrimary) == Phon::npos && ps.find(kSecondary) == Phon::npos; };
    const auto any_vowel = [&] { return std::ranges::any_of(ps, [](char32_t c) { return has(kVowels, c); }); };
    if (!stress) return ps;
    const f32 s = *stress;
    if (s < -1.0f) {
        std::erase(ps, kPrimary);
        std::erase(ps, kSecondary);
    } else if (s == -1.0f || ((s == 0.0f || s == -0.5f) && ps.find(kPrimary) != Phon::npos)) {
        std::erase(ps, kSecondary);
        std::ranges::replace(ps, kPrimary, kSecondary);
    } else if ((s == 0.0f || s == 0.5f || s == 1.0f) && no_marks()) {
        if (any_vowel()) ps = restress(Phon(1, kSecondary) + ps);
    } else if (s >= 1.0f && ps.find(kPrimary) == Phon::npos && ps.find(kSecondary) != Phon::npos) {
        std::ranges::replace(ps, kSecondary, kPrimary);
    } else if (s > 1.0f && no_marks()) {
        if (any_vowel()) ps = restress(Phon(1, kPrimary) + ps);
    }
    return ps;
}

using RawEntry = std::variant<std::string, std::map<std::string, std::optional<std::string>>>;
using RawLexicon = std::unordered_map<std::string, RawEntry>;

[[nodiscard]] Result<std::unordered_map<std::string, Phon>> parse_lexicon(std::string_view json) {
    RawLexicon raw;
    if (auto ec = glz::read_json(raw, json); ec) {
        return make_error(ErrorCode::ParseError, "Cannot parse misaki lexicon JSON.", glz::format_error(ec, json));
    }
    std::unordered_map<std::string, Phon> lex;
    lex.reserve(raw.size() * 2);
    for (auto& [k, v] : raw) {
        std::optional<std::string> ps;
        if (auto* s = std::get_if<std::string>(&v)) {
            ps = *s;
        } else if (auto* m = std::get_if<1>(&v)) {
            if (auto it = m->find("DEFAULT"); it != m->end()) ps = it->second;
        }
        if (ps) lex.emplace(k, from_utf8(*ps));
    }
    // misaki grow_dictionary: lowercase keys gain a Capitalized twin and Capitalized ones a lowercase
    // twin; original entries win.
    std::vector<std::pair<std::string, Phon>> extra;
    for (const auto& [k, v] : lex) {
        if (k.size() < 2) continue;
        if (k == lower(k)) {
            if (k != capitalize(k)) extra.emplace_back(capitalize(k), v);
        } else if (k == capitalize(k)) {
            extra.emplace_back(lower(k), v);
        }
    }
    for (auto& [k, v] : extra) lex.emplace(std::move(k), std::move(v));
    return lex;
}

} // namespace

struct EnglishG2p::Impl {
    std::unordered_map<std::string, Phon> gold, silver;

    [[nodiscard]] const Phon* find(const std::string& w, u32* rating) const {
        if (auto it = gold.find(w); it != gold.end()) { if (rating) *rating = 4; return &it->second; }
        if (auto it = silver.find(w); it != silver.end()) { if (rating) *rating = 3; return &it->second; }
        return nullptr;
    }

    [[nodiscard]] std::optional<Phon> nnp(std::string_view word) const {
        Phon ps;
        for (char c : word) {
            if (!std::isalpha(static_cast<unsigned char>(c))) continue;
            auto it = gold.find(std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(c)))));
            if (it == gold.end()) return std::nullopt;
            ps += it->second;
        }
        ps = apply_stress(ps, 0.0f);
        if (const usize at = ps.rfind(kSecondary); at != Phon::npos) ps[at] = kPrimary;
        return ps;
    }

    [[nodiscard]] bool is_known(const std::string& w) const {
        if (gold.contains(w) || silver.contains(w)) return true;
        if (!std::ranges::all_of(w, [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '\'' || c == '-'; })) {
            return false;
        }
        if (!is_alpha(w)) return false;
        if (w.size() == 1) return true;
        if (w == upper(w) && gold.contains(lower(w))) return true;
        return w.substr(1) == upper(w.substr(1));
    }

    [[nodiscard]] std::optional<Phon> lookup(std::string w, std::optional<f32> stress, u32* rating) const {
        if (w == upper(w) && !gold.contains(w)) w = lower(w);
        const Phon* ps = find(w, rating);
        if (ps == nullptr) {
            if (rating) *rating = 3;
            return nnp(w);
        }
        return apply_stress(*ps, stress);
    }

    [[nodiscard]] std::optional<Phon> stem_s(const std::string& w, std::optional<f32> st, u32* r) const {
        if (w.size() < 3 || !w.ends_with("s")) return std::nullopt;
        std::string stem;
        if (!w.ends_with("ss") && is_known(w.substr(0, w.size() - 1))) stem = w.substr(0, w.size() - 1);
        else if ((w.ends_with("'s") || (w.size() > 4 && w.ends_with("es") && !w.ends_with("ies"))) && is_known(w.substr(0, w.size() - 2))) stem = w.substr(0, w.size() - 2);
        else if (w.size() > 4 && w.ends_with("ies") && is_known(w.substr(0, w.size() - 3) + "y")) stem = w.substr(0, w.size() - 3) + "y";
        else return std::nullopt;
        auto ps = lookup(stem, st, r);
        if (!ps || ps->empty()) return std::nullopt;
        const char32_t last = ps->back();
        if (has(U"ptkf\u03B8", last)) return *ps + U"s";
        if (has(U"sz\u0283\u0292\u02A7\u02A4", last)) return *ps + U"\u1D7Bz";
        return *ps + U"z";
    }

    [[nodiscard]] std::optional<Phon> stem_ed(const std::string& w, std::optional<f32> st, u32* r) const {
        if (w.size() < 4 || !w.ends_with("d")) return std::nullopt;
        std::string stem;
        if (!w.ends_with("dd") && is_known(w.substr(0, w.size() - 1))) stem = w.substr(0, w.size() - 1);
        else if (w.size() > 4 && w.ends_with("ed") && !w.ends_with("eed") && is_known(w.substr(0, w.size() - 2))) stem = w.substr(0, w.size() - 2);
        else return std::nullopt;
        auto ps = lookup(stem, st, r);
        if (!ps || ps->empty()) return std::nullopt;
        const char32_t last = ps->back();
        if (has(U"pkf\u03B8\u0283s\u02A7", last)) return *ps + U"t";
        if (last == U'd') return *ps + U"\u1D7Bd";
        if (last != U't') return *ps + U"d";
        if (ps->size() < 2) return *ps + U"\u026Ad";
        if (has(kTaus, (*ps)[ps->size() - 2])) return ps->substr(0, ps->size() - 1) + U"\u027E\u1D7Bd";
        return *ps + U"\u1D7Bd";
    }

    [[nodiscard]] std::optional<Phon> stem_ing(const std::string& w, std::optional<f32> st, u32* r) const {
        if (w.size() < 5 || !w.ends_with("ing")) return std::nullopt;
        const std::string base = w.substr(0, w.size() - 3);
        std::string stem;
        const bool doubled = w.size() > 5 && base.size() >= 2 &&
                             ((base[base.size() - 1] == base[base.size() - 2] &&
                               std::string_view("bcdgklmnprstvxz").find(base.back()) != std::string_view::npos) ||
                              base.ends_with("ck"));
        if (w.size() > 5 && is_known(base)) stem = base;
        else if (is_known(base + "e")) stem = base + "e";
        else if (doubled && is_known(base.substr(0, base.size() - 1))) stem = base.substr(0, base.size() - 1);
        else return std::nullopt;
        auto ps = lookup(stem, st, r);
        if (!ps || ps->empty()) return std::nullopt;
        if (ps->size() > 1 && ps->back() == U't' && has(kTaus, (*ps)[ps->size() - 2])) return ps->substr(0, ps->size() - 1) + U"\u027E\u026A\u014B";
        return *ps + U"\u026A\u014B";
    }

    // future_vowel: nullopt = no next word, else whether the next word starts with a vowel phoneme.
    [[nodiscard]] std::optional<Phon> word(std::string w, std::optional<bool> future_vowel, bool next_lower, u32* rating) const {
        *rating = 4;
        if (w == "a") return Phon(U"\u0250");
        if (w == "A") return next_lower ? Phon(U"\u0250") : Phon(U"\u02C8A");
        if (w == "an" || w == "An") return Phon(U"\u0250n");
        if (w == "I") return Phon(U"\u02CCI");
        if ((w == "to" || w == "To") && gold.contains("to")) {
            if (!future_vowel) return gold.at("to");
            return *future_vowel ? Phon(U"t\u028A") : Phon(U"t\u0259");
        }
        if (w == "in" || w == "In") return future_vowel ? Phon(U"\u026An") : Phon(U"\u02C8\u026An");
        if (w == "the" || w == "The") return future_vowel.value_or(false) ? Phon(U"\u00F0i") : Phon(U"\u00F0\u0259");
        const std::string wl = lower(w);
        std::string stripped = w;
        std::erase(stripped, '\'');
        if (w.size() > 1 && is_alpha(stripped) && w != wl && !gold.contains(w) && !silver.contains(w) &&
            (w == upper(w) || w.substr(1) == lower(w.substr(1)))) {
            u32 tmp = 0;
            if (gold.contains(wl) || silver.contains(wl) || stem_s(wl, std::nullopt, &tmp) || stem_ed(wl, std::nullopt, &tmp) ||
                stem_ing(wl, std::nullopt, &tmp)) {
                w = wl;
            }
        }
        if (is_known(w)) return lookup(w, std::nullopt, rating);
        if (w.ends_with("s'") && is_known(w.substr(0, w.size() - 2) + "'s")) return lookup(w.substr(0, w.size() - 2) + "'s", std::nullopt, rating);
        if (w.ends_with("'") && is_known(w.substr(0, w.size() - 1))) return lookup(w.substr(0, w.size() - 1), std::nullopt, rating);
        *rating = 2;
        if (auto s = stem_s(w, std::nullopt, rating)) return s;
        if (auto s = stem_ed(w, std::nullopt, rating)) return s;
        if (auto s = stem_ing(w, 0.5f, rating)) return s;
        return std::nullopt;
    }
};

EnglishG2p::EnglishG2p() : impl_(std::make_unique<Impl>()) {}
EnglishG2p::~EnglishG2p() = default;

Result<std::unique_ptr<EnglishG2p>> EnglishG2p::from_json(std::string_view gold_json, std::string_view silver_json) {
    auto g = parse_lexicon(gold_json);
    if (!g) return std::unexpected(g.error());
    auto s = parse_lexicon(silver_json);
    if (!s) return std::unexpected(s.error());
    std::unique_ptr<EnglishG2p> out(new EnglishG2p());
    out->impl_->gold = std::move(*g);
    out->impl_->silver = std::move(*s);
    return out;
}

Result<std::unique_ptr<EnglishG2p>> EnglishG2p::load(const std::filesystem::path& dir) {
    const auto read = [](const std::filesystem::path& p) -> Result<std::string> {
        std::ifstream f(p, std::ios::binary);
        if (!f) return make_error(ErrorCode::NotFound, "Cannot open misaki lexicon.", p.string());
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    auto g = read(dir / "us_gold.json");
    if (!g) return std::unexpected(g.error());
    auto s = read(dir / "us_silver.json");
    if (!s) return std::unexpected(s.error());
    return from_json(*g, *s);
}

usize EnglishG2p::lexicon_size() const noexcept { return impl_->gold.size() + impl_->silver.size(); }

#include "g2p_convert.inl"

} // namespace yr::audio_gen
