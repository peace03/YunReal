#include "yunreal/asset/image_io.hpp"

#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <system_error>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace yr::asset {

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

void write_to_vector_callback(void* context, void* data, int size) {
    if (!context || !data || size <= 0) {
        return;
    }
    auto* out = static_cast<std::vector<u8>*>(context);
    const auto* bytes = static_cast<const u8*>(data);
    out->insert(out->end(), bytes, bytes + size);
}

[[nodiscard]] Result<void> write_binary_file(const std::filesystem::path& fs_path,
                                             std::string_view display_path,
                                             const std::vector<u8>& bytes) {
    if (fs_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(fs_path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create parent directories for: " +
                                  std::string(display_path),
                              ec.message());
        }
    }

    std::ofstream file(fs_path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open output image file: " + std::string(display_path));
    }

    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            return make_error(ErrorCode::IoError,
                              "Failed while writing image file: " + std::string(display_path));
        }
    }
    return {};
}

} // namespace

Result<ImageRgba8> load_image_rgba8(const std::string& path) {
    const std::filesystem::path fs_path = path_from_utf8(path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(fs_path, ec) || ec) {
        return make_error(ErrorCode::NotFound, "Image file not found: " + path);
    }

    std::ifstream file(fs_path, std::ios::in | std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open image file: " + path);
    }
    const auto file_size = file.tellg();
    if (!file || file_size <= 0 ||
        file_size > static_cast<std::streamoff>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::IoError, "Image file size is invalid or empty: " + path);
    }
    file.seekg(0, std::ios::beg);

    std::vector<u8> encoded(static_cast<size_t>(file_size));
    file.read(reinterpret_cast<char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    if (!file) {
        return make_error(ErrorCode::IoError, "Failed to read image file: " + path);
    }

    int width = 0;
    int height = 0;
    int channels_in_file = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> data(
        stbi_load_from_memory(
            encoded.data(),
            static_cast<int>(encoded.size()),
            &width,
            &height,
            &channels_in_file,
            4),
        &stbi_image_free);
    if (!data) {
        const char* failure_reason = stbi_failure_reason();
        return make_error(ErrorCode::IoError,
                          "Failed to decode image: " + path,
                          failure_reason ? failure_reason : "Unknown stb_image error");
    }

    if (width <= 0 || height <= 0) {
        return make_error(ErrorCode::ParseError, "Image has invalid dimensions: " + path);
    }

    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);
    if (w > std::numeric_limits<size_t>::max() / 4 || (w * 4) > std::numeric_limits<size_t>::max() / h) {
        return make_error(ErrorCode::ParseError, "Image dimensions overflow pixel buffer size: " + path);
    }

    const size_t total_bytes = w * h * 4;
    ImageRgba8 image{
        .width = static_cast<u32>(width),
        .height = static_cast<u32>(height),
        .pixels = std::vector<u8>(data.get(), data.get() + total_bytes),
    };
    return image;
}

Result<void> write_png_rgba8(const std::string& path, const ImageRgba8& image) {
    if (image.width == 0 || image.height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Cannot write empty image (width/height is 0)");
    }
    if (image.width > static_cast<u32>(std::numeric_limits<int>::max() / 4) ||
        image.height > static_cast<u32>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions exceed PNG encoder limits.");
    }

    const size_t row_bytes = static_cast<size_t>(image.width) * 4;
    if (row_bytes > std::numeric_limits<size_t>::max() / image.height) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions overflow pixel buffer size.");
    }
    const size_t expected_size = row_bytes * static_cast<size_t>(image.height);
    if (image.pixels.size() != expected_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "Pixel buffer size (" + std::to_string(image.pixels.size()) +
                              ") does not match width * height * 4 (" +
                              std::to_string(expected_size) + ")");
    }

    std::vector<u8> encoded_png;
    const int stride_in_bytes = static_cast<int>(row_bytes);
    const int ok = stbi_write_png_to_func(
        write_to_vector_callback,
        &encoded_png,
        static_cast<int>(image.width),
        static_cast<int>(image.height),
        4,
        image.pixels.data(),
        stride_in_bytes);
    if (!ok || encoded_png.empty()) {
        return make_error(ErrorCode::IoError, "stbi_write_png_to_func failed for: " + path);
    }

    return write_binary_file(path_from_utf8(path), path, encoded_png);
}

Result<void> write_hdr_rgba32f(const std::string& path,
                               u32 width,
                               u32 height,
                               const std::vector<f32>& rgba_floats) {
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Cannot write empty HDR image (width/height is 0)");
    }
    if (width > static_cast<u32>(std::numeric_limits<int>::max() / 4) ||
        height > static_cast<u32>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions exceed HDR encoder limits.");
    }

    const size_t row_floats = static_cast<size_t>(width) * 4;
    if (row_floats > std::numeric_limits<size_t>::max() / height) {
        return make_error(ErrorCode::InvalidArgument, "HDR image dimensions overflow float buffer size.");
    }
    const size_t expected_size = row_floats * static_cast<size_t>(height);
    if (rgba_floats.size() != expected_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "Float buffer size (" + std::to_string(rgba_floats.size()) +
                              ") does not match width * height * 4 (" +
                              std::to_string(expected_size) + ")");
    }

    std::vector<u8> encoded_hdr;
    const int ok = stbi_write_hdr_to_func(
        write_to_vector_callback,
        &encoded_hdr,
        static_cast<int>(width),
        static_cast<int>(height),
        4,
        rgba_floats.data());
    if (!ok || encoded_hdr.empty()) {
        return make_error(ErrorCode::IoError, "stbi_write_hdr_to_func failed for: " + path);
    }

    return write_binary_file(path_from_utf8(path), path, encoded_hdr);
}

} // namespace yr::asset
