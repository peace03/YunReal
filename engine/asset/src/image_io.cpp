#include "yunreal/asset/image_io.hpp"

#include <filesystem>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace yr::asset {

Result<ImageRgba8> load_image_rgba8(const std::string& path) {
    std::filesystem::path fs_path(path);
    if (!std::filesystem::exists(fs_path)) {
        return make_error(ErrorCode::NotFound, "Image file not found: " + path);
    }

    int width = 0;
    int height = 0;
    int channels_in_file = 0;
    stbi_uc* data = stbi_load(path.c_str(), &width, &height, &channels_in_file, 4);
    if (!data) {
        const char* failure_reason = stbi_failure_reason();
        return make_error(ErrorCode::IoError,
                          "Failed to decode image: " + path,
                          failure_reason ? failure_reason : "Unknown stb_image error");
    }

    if (width <= 0 || height <= 0) {
        stbi_image_free(data);
        return make_error(ErrorCode::ParseError, "Image has invalid dimensions: " + path);
    }

    const size_t total_bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    ImageRgba8 image{
        .width = static_cast<u32>(width),
        .height = static_cast<u32>(height),
        .pixels = std::vector<u8>(data, data + total_bytes),
    };

    stbi_image_free(data);
    return image;
}

Result<void> write_png_rgba8(const std::string& path, const ImageRgba8& image) {
    if (image.width == 0 || image.height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Cannot write empty image (width/height is 0)");
    }

    const size_t expected_size = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4;
    if (image.pixels.size() != expected_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "Pixel buffer size (" + std::to_string(image.pixels.size()) +
                          ") does not match width * height * 4 (" + std::to_string(expected_size) + ")");
    }

    std::filesystem::path fs_path(path);
    if (fs_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(fs_path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create parent directories for: " + path,
                              ec.message());
        }
    }

    const int stride_in_bytes = static_cast<int>(image.width * 4);
    const int ok = stbi_write_png(path.c_str(),
                                  static_cast<int>(image.width),
                                  static_cast<int>(image.height),
                                  4,
                                  image.pixels.data(),
                                  stride_in_bytes);
    if (!ok) {
        return make_error(ErrorCode::IoError, "stbi_write_png failed to write image: " + path);
    }

    return {};
}

Result<void> write_hdr_rgba32f(const std::string& path,
                               u32 width,
                               u32 height,
                               const std::vector<f32>& rgba_floats) {
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Cannot write empty HDR image (width/height is 0)");
    }

    const size_t expected_size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (rgba_floats.size() != expected_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "Float buffer size (" + std::to_string(rgba_floats.size()) +
                          ") does not match width * height * 4 (" + std::to_string(expected_size) + ")");
    }

    std::filesystem::path fs_path(path);
    if (fs_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(fs_path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create parent directories for: " + path,
                              ec.message());
        }
    }

    const int ok = stbi_write_hdr(path.c_str(),
                                  static_cast<int>(width),
                                  static_cast<int>(height),
                                  4,
                                  rgba_floats.data());
    if (!ok) {
        return make_error(ErrorCode::IoError, "stbi_write_hdr failed to write image: " + path);
    }

    return {};
}

} // namespace yr::asset
