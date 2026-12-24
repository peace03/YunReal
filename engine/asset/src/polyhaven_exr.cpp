// Phase H-a: EXR -> Radiance .hdr (tinyexr 1.x, BSD-3-Clause). The header is checked before any
// pixel is decoded: downloads are untrusted.

#include "yunreal/asset/polyhaven.hpp"

#include "yunreal/asset/image_io.hpp"

#include <tinyexr.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <memory>

namespace yr::asset::polyhaven {

namespace {

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

struct Header {
    EXRHeader header;
    bool parsed = false;
    Header() { InitEXRHeader(&header); }
    ~Header() {
        if (parsed) FreeEXRHeader(&header);
    }
};

struct FreeDeleter {
    void operator()(float* p) const { std::free(p); }
};

} // namespace

Result<void> convert_exr_to_hdr(const std::filesystem::path& exr, const std::filesystem::path& hdr) {
    const auto bad = [&exr](std::string_view what) {
        return make_error(ErrorCode::ParseError, std::string(what) + ": " + utf8(exr));
    };
    std::error_code ec;
    const auto size = std::filesystem::file_size(exr, ec);
    if (ec || size == 0 || size > kMaxFileBytes) return bad("EXR missing or too large");
    std::vector<unsigned char> bytes(static_cast<usize>(size));
    std::ifstream in(exr, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return bad("Can not read EXR");
    }

    {
        EXRVersion version{};
        Header h;
        const char* error = nullptr;
        if (ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) != TINYEXR_SUCCESS ||
            version.multipart || version.non_image) {
            return bad("Not a single-part EXR");
        }
        if (ParseEXRHeaderFromMemory(&h.header, &version, bytes.data(), bytes.size(), &error) != TINYEXR_SUCCESS) {
            FreeEXRErrorMessage(error);
            return bad("Unreadable EXR header");
        }
        h.parsed = true;
        const i64 width = static_cast<i64>(h.header.data_window.max_x) - h.header.data_window.min_x + 1;
        const i64 height = static_cast<i64>(h.header.data_window.max_y) - h.header.data_window.min_y + 1;
        if (width <= 0 || height <= 0 || width > 8192 || height > 4096 || h.header.num_channels > 8) {
            return bad("EXR is larger than 8192x4096 or has too many channels");
        }
    }

    float* rgba_raw = nullptr;
    int width = 0;
    int height = 0;
    const char* error = nullptr;
    if (LoadEXRFromMemory(&rgba_raw, &width, &height, bytes.data(), bytes.size(), &error) != TINYEXR_SUCCESS) {
        FreeEXRErrorMessage(error);
        return bad("EXR decode failed (R, G, B channels needed)");
    }
    const std::unique_ptr<float, FreeDeleter> rgba(rgba_raw);
    std::vector<f32> pixels(static_cast<usize>(width) * static_cast<usize>(height) * 4u);
    // RGBE holds non-negative finite values only.
    std::transform(rgba.get(), rgba.get() + pixels.size(), pixels.begin(),
                   [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0e30f) : 0.0f; });
    return write_hdr_rgba32f(utf8(hdr), static_cast<u32>(width), static_cast<u32>(height), pixels);
}

} // namespace yr::asset::polyhaven
