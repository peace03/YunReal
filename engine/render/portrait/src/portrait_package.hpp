#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render::portrait {

/// One decoded table, mesh stream or texture of the package. Elements are little-endian and tightly packed.
struct PackageArray {
    std::string type; ///< u8, u16, u32 or f32 (half floats are stored as u16)
    std::vector<u32> shape;
    std::vector<u8> bytes;

    template <typename T>
    [[nodiscard]] std::vector<T> as() const {
        std::vector<T> out(bytes.size() / sizeof(T));
        std::memcpy(out.data(), bytes.data(), out.size() * sizeof(T));
        return out;
    }
};

struct PackageEntry {
    std::string name;
    std::string type;
    std::vector<u32> shape;
    std::string filter; ///< none, delta or paeth
    u32 shift = 0;
    u64 offset = 0;
    u64 bytes = 0;
};

/// assets/third_party/nobody/adam58.yrnb: written by tools/nobody_port/pack_data.py. Entries stay
/// compressed until read() so the decoded textures never live together in system memory.
class PortraitPackage {
public:
    [[nodiscard]] static Result<PortraitPackage> load(const std::filesystem::path& path);
    [[nodiscard]] static Result<PortraitPackage> parse(std::vector<u8> file);

    [[nodiscard]] Result<PackageArray> read(std::string_view name) const;
    [[nodiscard]] const std::vector<PackageEntry>& entries() const noexcept { return entries_; }

private:
    std::vector<u8> file_;
    usize blob_start_ = 0;
    std::vector<PackageEntry> entries_;
};

/// Numbers of the skin map generator that belong to one person (optional entry "person_settings", 56 words).
/// The defaults are the original's 58-year-old, whose package has no such entry.
struct PersonSettings {
    u32 seed = 1654333087u;
    std::array<u32, 3> unused{};
    std::array<f32, 8> shape{1.4f, 1.1f, 1.939394f, 1.0f, 0.03348f, 0.135125f, 0.6f, 0.45f};
    std::array<f32, 8> strength{0.06f, 0.02f, 3.0f, 0.8f, 0.1f, 0.7f, 0.65f, 0.6f};
    f32 portrait_marks = 1.0f; ///< temple ridge, forehead sheen, lines beside eye and ear: placed after his portraits
    f32 jaw_fold = 0.8f;       ///< same, relief of the fold over the jaw
    f32 ear_glow = 1.0f;       ///< light that comes through the ears
    f32 shirt = 0.0f;          ///< 1 = black shirt below `neckline`
    std::array<f32, 32> neckline{}; ///< height v of its edge over 32 steps of u in the texture square
};
static_assert(sizeof(PersonSettings) == 224);
[[nodiscard]] Result<PersonSettings> read_person_settings(const PortraitPackage& package);

} // namespace yr::render::portrait
