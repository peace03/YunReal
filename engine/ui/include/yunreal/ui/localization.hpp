#pragma once

// Item 235 (Phase G1-b): Localization string tables, pseudo-locale stress generator,
// and automated multi-locale text overflow QA over IUIBackend.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace yr::ui {

class IUIBackend;

/// Multi-locale UTF-8 string table with fallback chain (active locale -> fallback_locale -> key).
class StringTable {
public:
    StringTable() = default;

    void set_fallback_locale(std::string locale) { fallback_locale_ = std::move(locale); }
    [[nodiscard]] const std::string& fallback_locale() const noexcept { return fallback_locale_; }

    void set(std::string_view locale, std::string_view key, std::string value);
    [[nodiscard]] bool has_locale(std::string_view locale) const noexcept;
    [[nodiscard]] std::vector<std::string> locales() const;
    [[nodiscard]] usize entry_count(std::string_view locale) const noexcept;

    /// Resolves `key` for `locale`, falling back to `fallback_locale_`, then `key` itself.
    [[nodiscard]] std::string translate(std::string_view locale, std::string_view key) const;

    /// Every text the locale can show (fallbacks included) plus printable ASCII, for glyph warm-up.
    [[nodiscard]] std::string all_text(std::string_view locale) const;

    /// Resolves `key` and substitutes `{name}` placeholders using `params`.
    [[nodiscard]] std::string format(std::string_view locale,
                                     std::string_view key,
                                     std::span<const std::pair<std::string_view, std::string_view>> params) const;

    /// Generates an accented +35% expanded pseudo-locale from `source_locale` for overflow QA.
    void add_pseudo_locale(std::string_view source_locale = "en",
                           std::string_view target_locale = "pseudo");

    /// JSON format: {"fallback":"en","locales":{"ko":{"title.play":"..."},"en":{...}}}.
    [[nodiscard]] Result<void> load_json(std::string_view json);
    /// Adds / overrides entries from another table (a game's own strings over the defaults).
    void merge(const StringTable& other);
    [[nodiscard]] Result<std::string> to_json() const;

private:
    std::string fallback_locale_ = "en";
    std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>> table_;
};

/// Default frontend UI translations covering ko, en, ja, de for all 7 game flow screens.
[[nodiscard]] StringTable make_default_frontend_strings();

struct LocaleOverflowSummary {
    std::string locale;
    u32 checked_elements = 0;
    u32 overflow_count = 0;
    f32 max_overflow_x_px = 0.0f;
    f32 max_overflow_y_px = 0.0f;
    std::vector<std::string> offending_elements;
    std::vector<std::string> layout_violations; ///< target size / gap / safe area; not part of `passed`
};

struct LocalizationQaReport {
    std::string document_id;
    u32 total_locales = 0;
    u32 total_overflows = 0;
    bool passed = true;
    std::vector<LocaleOverflowSummary> per_locale;
};

/// Switches `backend` across each locale in `locales`, updates layout, runs overflow auditing,
/// and restores the previous locale before returning.
[[nodiscard]] LocalizationQaReport run_localization_overflow_qa(
    IUIBackend& backend,
    std::string_view document_id,
    std::span<const std::string> locales);

} // namespace yr::ui
