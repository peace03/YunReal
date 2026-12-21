#pragma once

// Item 215 (Phase E5): English (US) grapheme-to-phoneme for Kokoro. A C++ rewrite of the dictionary
// path of hexgrad/misaki (Apache-2.0): gold / silver lexicon lookup with capitalisation variants,
// the -s / -ed / -ing stem rules, letter-by-letter acronyms, a few function-word special cases
// (a, an, the, to, I) and number reading. There is no part-of-speech tagger (heteronyms use the
// lexicon DEFAULT) and no neural or espeak-ng fallback: unknown words are reported, and rejected
// unless `spell_unknown` reads them letter by letter.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio_gen {

struct G2pOptions {
    bool spell_unknown = false; ///< false: unknown words are an error (no espeak-ng fallback)
};

struct G2pResult {
    std::string phonemes;                ///< misaki US phoneme string (Kokoro vocabulary)
    std::vector<std::string> words;      ///< normalised words looked up
    std::vector<std::string> unknown;    ///< words not in the lexicon (spelled or rejected)
    u32 gold = 0;                        ///< words resolved from the gold lexicon
    u32 silver = 0;
    u32 derived = 0;                     ///< stem rules, acronyms, numbers
};

class EnglishG2p {
public:
    ~EnglishG2p();
    EnglishG2p(const EnglishG2p&) = delete;
    EnglishG2p& operator=(const EnglishG2p&) = delete;

    /// Loads us_gold.json / us_silver.json from `data_dir`.
    [[nodiscard]] static Result<std::unique_ptr<EnglishG2p>> load(const std::filesystem::path& data_dir);
    /// Builds from in-memory lexicon JSON (tests).
    [[nodiscard]] static Result<std::unique_ptr<EnglishG2p>> from_json(std::string_view gold_json,
                                                                       std::string_view silver_json);

    /// Unknown words: InvalidArgument listing them unless options.spell_unknown.
    [[nodiscard]] Result<G2pResult> convert(std::string_view text, const G2pOptions& options = {}) const;
    [[nodiscard]] usize lexicon_size() const noexcept;

    struct Impl;

private:
    EnglishG2p();
    std::unique_ptr<Impl> impl_;
};

/// "1234" -> "one thousand two hundred thirty four"; "3.5" -> "three point five"; "21st" ->
/// "twenty first". Empty when `token` is not a number this reader handles.
[[nodiscard]] std::string spell_number(std::string_view token);

/// True for text that contains Hangul (Kokoro-82M has no Korean voice).
[[nodiscard]] bool contains_hangul(std::string_view text);

} // namespace yr::audio_gen
