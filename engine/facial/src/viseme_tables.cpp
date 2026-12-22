// Item 221 (Phase F2-a): phoneme symbols, viseme classes and their ARKit poses, emotion poses.
// The viseme set follows the common 15-class grouping (sil PP FF TH DD kk CH SS nn RR aa E I O U)
// plus a schwa class "@"; the poses are hand-authored for the ARKit channel semantics.

#include "yunreal/facial/viseme.hpp"

#include <array>
#include <utility>

namespace yr::facial {

namespace {

struct SymbolClass {
    std::string_view symbol;
    std::string_view viseme;
};

// misaki US symbols (Kokoro vocabulary) + common IPA spellings of the same sounds.
constexpr std::array<SymbolClass, 56> kSymbols{{
    {"p", "PP"}, {"b", "PP"}, {"m", "PP"},
    {"f", "FF"}, {"v", "FF"},
    {"θ", "TH"}, {"ð", "TH"},
    {"t", "DD"}, {"d", "DD"}, {"n", "DD"}, {"l", "DD"}, {"ɾ", "DD"}, {"ʔ", "DD"}, {"ɫ", "DD"},
    {"k", "kk"}, {"g", "kk"}, {"ɡ", "kk"}, {"ŋ", "kk"}, {"h", "kk"},
    {"ʧ", "CH"}, {"ʤ", "CH"}, {"ʃ", "CH"}, {"ʒ", "CH"},
    {"s", "SS"}, {"z", "SS"},
    {"ɹ", "RR"}, {"r", "RR"}, {"ɚ", "RR"}, {"ɝ", "RR"},
    {"j", "I"}, {"w", "U"},
    {"ɑ", "aa"}, {"a", "aa"}, {"æ", "aa"}, {"ʌ", "aa"}, {"ɐ", "aa"},
    {"ɛ", "E"}, {"e", "E"},
    {"i", "I"}, {"ɪ", "I"}, {"ᵻ", "I"}, {"y", "I"},
    {"ɔ", "O"}, {"o", "O"}, {"ɒ", "O"},
    {"u", "U"}, {"ʊ", "U"},
    {"ə", "@"}, {"ᵊ", "@"}, {"ɜ", "@"},
    // misaki diphthong letters: first target (the second half is added by split_phonemes)
    {"A", "E"}, {"I", "aa"}, {"O", "O"}, {"W", "aa"}, {"Y", "O"},
    {"x", "kk"},
}};

[[nodiscard]] ArkitWeights pose(std::initializer_list<std::pair<u32, f32>> kv) {
    ArkitWeights w{};
    for (const auto& [i, v] : kv) w[i] = v;
    return w;
}

} // namespace

std::string_view viseme_of(std::string_view phoneme) {
    for (const SymbolClass& s : kSymbols) {
        if (s.symbol == phoneme) return s.viseme;
    }
    return {};
}

std::vector<std::string> split_phonemes(std::string_view in) {
    std::vector<std::string> out;
    auto push_boundary = [&](const char* b) {
        if (out.empty()) return;
        if (out.back() == "_" || out.back() == "|") {
            if (std::string_view(b) == "|") out.back() = "|"; // punctuation wins over a space
            return;
        }
        out.emplace_back(b);
    };
    usize i = 0;
    while (i < in.size()) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        const usize len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
        const std::string_view sym = in.substr(i, std::min(len, in.size() - i));
        i += sym.size();
        if (sym == "ˈ" || sym == "ˌ" || sym == "ː" || sym == "ʰ" || sym == "\"" || sym == "'" || sym == "-") continue;
        if (sym == " " || sym == "\t" || sym == "\n") {
            push_boundary("_");
            continue;
        }
        if (sym == "," || sym == "." || sym == "!" || sym == "?" || sym == ";" || sym == ":" || sym == "—" || sym == "…" || sym == "–") {
            push_boundary("|");
            continue;
        }
        if (viseme_of(sym).empty()) continue; // unknown symbol: dropped (counted by the caller)
        out.emplace_back(sym);
        // misaki diphthongs: add the glide target as its own short symbol
        if (sym == "A" || sym == "I" || sym == "Y") out.emplace_back("ɪ");
        if (sym == "O" || sym == "W") out.emplace_back("ʊ");
    }
    while (!out.empty() && (out.back() == "_" || out.back() == "|")) out.pop_back();
    return out;
}

ArkitWeights viseme_pose(std::string_view v) {
    using namespace arkit;
    if (v == "PP") return pose({{mouthPressLeft, 0.45f}, {mouthPressRight, 0.45f}, {mouthRollLower, 0.12f}, {mouthRollUpper, 0.08f}});
    if (v == "FF") return pose({{jawOpen, 0.06f}, {mouthRollLower, 0.55f}, {mouthUpperUpLeft, 0.2f}, {mouthUpperUpRight, 0.2f}});
    if (v == "TH") return pose({{jawOpen, 0.14f}, {mouthStretchLeft, 0.1f}, {mouthStretchRight, 0.1f}, {tongueOut, 0.3f}});
    if (v == "DD") return pose({{jawOpen, 0.16f}, {mouthStretchLeft, 0.12f}, {mouthStretchRight, 0.12f}});
    if (v == "kk") return pose({{jawOpen, 0.22f}, {mouthStretchLeft, 0.08f}, {mouthStretchRight, 0.08f}});
    if (v == "CH") return pose({{jawOpen, 0.14f}, {mouthFunnel, 0.5f}, {mouthPucker, 0.2f}, {mouthShrugUpper, 0.2f}});
    if (v == "SS") return pose({{jawOpen, 0.06f}, {mouthStretchLeft, 0.28f}, {mouthStretchRight, 0.28f}, {mouthSmileLeft, 0.1f}, {mouthSmileRight, 0.1f}});
    if (v == "RR") return pose({{jawOpen, 0.12f}, {mouthPucker, 0.35f}, {mouthFunnel, 0.22f}});
    if (v == "aa") return pose({{jawOpen, 0.58f}, {mouthLowerDownLeft, 0.15f}, {mouthLowerDownRight, 0.15f}});
    if (v == "E") return pose({{jawOpen, 0.36f}, {mouthStretchLeft, 0.25f}, {mouthStretchRight, 0.25f}, {mouthUpperUpLeft, 0.1f}, {mouthUpperUpRight, 0.1f}});
    if (v == "I") return pose({{jawOpen, 0.18f}, {mouthSmileLeft, 0.3f}, {mouthSmileRight, 0.3f}, {mouthStretchLeft, 0.22f}, {mouthStretchRight, 0.22f}});
    if (v == "O") return pose({{jawOpen, 0.42f}, {mouthFunnel, 0.45f}, {mouthPucker, 0.2f}});
    if (v == "U") return pose({{jawOpen, 0.15f}, {mouthPucker, 0.65f}, {mouthFunnel, 0.25f}});
    if (v == "@") return pose({{jawOpen, 0.28f}});
    return ArkitWeights{}; // sil / boundaries: rest
}

ArkitWeights emotion_pose(std::string_view e) {
    using namespace arkit;
    if (e == "joy") {
        return pose({{mouthSmileLeft, 0.6f}, {mouthSmileRight, 0.6f}, {cheekSquintLeft, 0.4f}, {cheekSquintRight, 0.4f},
                     {eyeSquintLeft, 0.25f}, {eyeSquintRight, 0.25f}, {browInnerUp, 0.1f}});
    }
    if (e == "anger") {
        return pose({{browDownLeft, 0.8f}, {browDownRight, 0.8f}, {eyeSquintLeft, 0.3f}, {eyeSquintRight, 0.3f}, {noseSneerLeft, 0.3f},
                     {noseSneerRight, 0.3f}, {mouthPressLeft, 0.3f}, {mouthPressRight, 0.3f}, {mouthFrownLeft, 0.2f}, {mouthFrownRight, 0.2f}});
    }
    if (e == "sadness" || e == "grief") {
        return pose({{browInnerUp, 0.7f}, {mouthFrownLeft, 0.5f}, {mouthFrownRight, 0.5f}, {eyeLookDownLeft, 0.2f}, {eyeLookDownRight, 0.2f},
                     {mouthShrugLower, 0.2f}});
    }
    if (e == "amazement") {
        return pose({{browInnerUp, 0.6f}, {browOuterUpLeft, 0.6f}, {browOuterUpRight, 0.6f}, {eyeWideLeft, 0.6f}, {eyeWideRight, 0.6f}, {jawOpen, 0.15f}});
    }
    if (e == "fear") {
        return pose({{browInnerUp, 0.7f}, {eyeWideLeft, 0.5f}, {eyeWideRight, 0.5f}, {mouthStretchLeft, 0.4f}, {mouthStretchRight, 0.4f}});
    }
    if (e == "disgust") {
        return pose({{noseSneerLeft, 0.7f}, {noseSneerRight, 0.7f}, {mouthUpperUpLeft, 0.4f}, {mouthUpperUpRight, 0.4f}, {browDownLeft, 0.3f},
                     {browDownRight, 0.3f}, {cheekSquintLeft, 0.3f}, {cheekSquintRight, 0.3f}});
    }
    return ArkitWeights{};
}

} // namespace yr::facial
