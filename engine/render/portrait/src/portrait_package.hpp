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
    std::string section; ///< person: shape, skin, strokes, eyes, settings, hair; pool: topology, cells, optics
    u64 offset = 0;
    u64 bytes = 0;
};

struct PersonInfo {
    std::string name;
    f32 age = 0.0f;
    std::string source;
};

/// JSON header of both file kinds.
struct PackageHeader {
    u32 version = 0;
    std::string pool;             ///< name of the head topology; a person needs the pool of the same name
    std::string maps = "compact"; ///< person: "exact" keeps full skin maps and the person's own skin cells
    PersonInfo person{};
    std::vector<PackageEntry> entries;
};

enum class PackageKind : u8 { Pool, Person };

/// A `.yhuman` identity file (one person) or the `.yhpool` file all persons share, written by tools/nobody_port/yhuman.py.
/// Entries stay compressed until read() so the decoded textures never live together in system memory.
class PortraitPackage {
public:
    [[nodiscard]] static Result<PortraitPackage> load(const std::filesystem::path& path, PackageKind kind);
    [[nodiscard]] static Result<PortraitPackage> parse(std::vector<u8> file, PackageKind kind);

    /// Entries a person's file lacks are read from `pool`, which must outlive this object; fails when the topologies differ.
    [[nodiscard]] Result<void> attach(const PortraitPackage& pool);

    [[nodiscard]] Result<PackageArray> read(std::string_view name) const;
    [[nodiscard]] bool has(std::string_view name) const noexcept { return find(name) != nullptr; }
    /// Entry of this file, null when it has none of that name.
    [[nodiscard]] const PackageEntry* find(std::string_view name) const noexcept;
    [[nodiscard]] const PackageHeader& header() const noexcept { return header_; }
    [[nodiscard]] const std::vector<PackageEntry>& entries() const noexcept { return header_.entries; }

private:
    std::vector<u8> file_;
    usize blob_start_ = 0;
    PackageHeader header_;
    const PortraitPackage* pool_ = nullptr;
};

/// Numbers of the skin map generator that belong to one person (optional entry "person_settings", 84 words).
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
    std::array<f32, 16> lid_fold{}; ///< upper lid fold over the lid edge in mm at x = -14, -10 .. 14 mm, right eye first
    std::array<f32, 4> lid_line{};  ///< darkness (ln), groove depth mm, half width mm, darkness at the roots of the lashes
    std::array<f32, 4> nostril{};   ///< reach of the dark beyond the default rim, strength of the light under the nose; ln of melanin and blood at the lid edge
    std::array<f32, 4> eye{1.0f, 1.0f, 1.0f, 1.0f}; ///< brightness and redness of the caruncle, redness and brightness of the lid margins
};
static_assert(sizeof(PersonSettings) == 336);
[[nodiscard]] Result<PersonSettings> read_person_settings(const PortraitPackage& package);

} // namespace yr::render::portrait
