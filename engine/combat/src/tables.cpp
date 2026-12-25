#include "yunreal/combat/tables.hpp"

#include "tables_compile.hpp"
#include "tables_json.hpp"

#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>

namespace yr::combat {

namespace {

template <typename T>
u16 index_of(const std::vector<T>& list, std::string_view name) noexcept {
    for (usize i = 0; i < list.size(); ++i) {
        if (list[i].name == name) return static_cast<u16>(i);
    }
    return kNone;
}

u16 index_of_name(const std::vector<std::string>& list, std::string_view name) noexcept {
    for (usize i = 0; i < list.size(); ++i) {
        if (list[i] == name) return static_cast<u16>(i);
    }
    return kNone;
}

} // namespace

TagId Tables::tag(std::string_view name) const noexcept { return index_of_name(tag_names, name); }
u16 Tables::attribute(std::string_view name) const noexcept { return index_of_name(attributes, name); }
u16 Tables::effect(std::string_view name) const noexcept { return index_of(effects, name); }
u16 Tables::ability(std::string_view name) const noexcept { return index_of(abilities, name); }
u16 Tables::projectile(std::string_view name) const noexcept { return index_of(projectiles, name); }
u16 Tables::actor(std::string_view name) const noexcept { return index_of(actors, name); }

Result<Tables> parse_tables(std::string_view text) {
    json::Root root;
    // Unknown keys are errors (a misspelled balance value must not be silently ignored).
    if (const auto ec = glz::read<glz::opts{.error_on_unknown_keys = true}>(root, text); ec) {
        return make_error(ErrorCode::ParseError, "Combat tables are not valid.", glz::format_error(ec, text));
    }
    return compile_tables(root);
}

Result<Tables> load_tables(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::IoError, "Cannot open combat tables.", path.string());
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parse_tables(text);
}

} // namespace yr::combat
