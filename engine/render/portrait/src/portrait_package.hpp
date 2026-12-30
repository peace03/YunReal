#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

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

} // namespace yr::render::portrait
