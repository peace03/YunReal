#include "yunreal/asset/heightmap.hpp"

#include <fstream>
#include <system_error>

namespace yr::asset {

Result<HeightmapData> load_heightmap(const std::filesystem::path& path, u32 width, u32 height) {
    if (width < 2 || height < 2) {
        return make_error(ErrorCode::InvalidArgument, "Heightmap needs at least 2x2 samples.");
    }
    const auto display = path.u8string();
    const std::string name(reinterpret_cast<const char*>(display.data()), display.size());
    std::error_code ec;
    const auto file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        return make_error(ErrorCode::NotFound, "Heightmap file not found: " + name, ec.message());
    }
    const u64 expected = u64{width} * height * 2u;
    if (file_size != expected) {
        return make_error(ErrorCode::InvalidArgument, "Heightmap size does not match its dimensions: " + name,
                          std::to_string(file_size) + " bytes, expected " + std::to_string(expected));
    }
    std::ifstream file(path, std::ios::binary);
    std::vector<u8> bytes(static_cast<usize>(expected));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(expected))) {
        return make_error(ErrorCode::IoError, "Failed to read heightmap: " + name);
    }
    HeightmapData out{.width = width, .height = height};
    out.values.resize(bytes.size() / 2u);
    for (usize i = 0; i < out.values.size(); ++i) {
        const u32 raw = u32{bytes[2 * i]} | (u32{bytes[2 * i + 1]} << 8u); // little-endian
        out.values[i] = static_cast<f32>(raw) / 65535.0f;
    }
    return out;
}

} // namespace yr::asset
