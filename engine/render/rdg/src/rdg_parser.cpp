#include "rdg_internal.hpp"

#include <cmath>
#include <exception>
#include <fstream>
#include <glaze/glaze.hpp>
#include <sstream>

namespace yr::render::detail {

rhi::Format parse_rhi_format(std::string_view format_name) noexcept {
    if (format_name == "RGBA8_UNORM") {
        return rhi::Format::RGBA8_UNORM;
    }
    if (format_name == "RGBA8_SRGB") {
        return rhi::Format::RGBA8_SRGB;
    }
    if (format_name == "BGRA8_UNORM") {
        return rhi::Format::BGRA8_UNORM;
    }
    if (format_name == "BGRA8_SRGB") {
        return rhi::Format::BGRA8_SRGB;
    }
    if (format_name == "RG32_FLOAT") {
        return rhi::Format::RG32_FLOAT;
    }
    if (format_name == "RGB32_FLOAT") {
        return rhi::Format::RGB32_FLOAT;
    }
    if (format_name == "RGBA16_FLOAT") {
        return rhi::Format::RGBA16_FLOAT;
    }
    if (format_name == "RGBA32_FLOAT") {
        return rhi::Format::RGBA32_FLOAT;
    }
    if (format_name == "RG16_FLOAT") {
        return rhi::Format::RG16_FLOAT;
    }
    if (format_name == "D32_FLOAT") {
        return rhi::Format::D32_FLOAT;
    }
    if (format_name == "D24_UNORM_S8_UINT") {
        return rhi::Format::D24_UNORM_S8_UINT;
    }
    if (format_name == "R16_FLOAT") {
        return rhi::Format::R16_FLOAT;
    }
    if (format_name == "R32_FLOAT") {
        return rhi::Format::R32_FLOAT;
    }
    if (format_name == "R11G11B10_FLOAT") {
        return rhi::Format::R11G11B10_FLOAT;
    }
    if (format_name == "R32_UINT") {
        return rhi::Format::R32_UINT;
    }
    return rhi::Format::Unknown;
}

bool is_depth_format(rhi::Format format) noexcept {
    return format == rhi::Format::D32_FLOAT || format == rhi::Format::D24_UNORM_S8_UINT;
}

bool is_srgb_format(rhi::Format format) noexcept {
    return format == rhi::Format::RGBA8_SRGB || format == rhi::Format::BGRA8_SRGB;
}

bool has_aov(const RdgResourceDesc& desc) noexcept {
    return desc.aov.has_value() && !desc.aov->empty();
}

Result<void> validate_resource_desc(const RdgResourceDesc& desc, ErrorCode error_code) {
    if (desc.name.empty()) {
        return make_error(error_code, "RDG resource name cannot be empty.");
    }
    if (desc.format.empty()) {
        return make_error(error_code, "RDG resource format cannot be empty.", desc.name);
    }
    if (!std::isfinite(desc.scale) || desc.scale <= 0.0f || desc.scale > 64.0f) {
        return make_error(error_code, "RDG resource scale must be a finite number in (0, 64].",
                          desc.name);
    }
    if (desc.fixed_width.has_value() && *desc.fixed_width == 0) {
        return make_error(error_code, "RDG resource fixed_width must be greater than zero.",
                          desc.name);
    }
    if (desc.fixed_height.has_value() && *desc.fixed_height == 0) {
        return make_error(error_code, "RDG resource fixed_height must be greater than zero.",
                          desc.name);
    }
    if (desc.depth.has_value() && *desc.depth == 0) {
        return make_error(error_code, "RDG resource depth must be greater than zero.", desc.name);
    }
    if (desc.mip_levels.has_value() && *desc.mip_levels == 0) {
        return make_error(error_code, "RDG resource mip_levels must be greater than zero.",
                          desc.name);
    }
    if (desc.array_size.has_value() && *desc.array_size == 0) {
        return make_error(error_code, "RDG resource array_size must be greater than zero.",
                          desc.name);
    }

    if (desc.kind == RdgResourceKind::Buffer) {
        return {};
    }

    const rhi::Format parsed_format = parse_rhi_format(desc.format);
    if (parsed_format == rhi::Format::Unknown) {
        return make_error(error_code, "Unsupported RDG texture format: " + desc.format, desc.name);
    }

    if (is_depth_format(parsed_format) && desc.uav.value_or(false)) {
        return make_error(error_code, "Depth-format RDG textures cannot enable UAV usage.",
                          desc.name);
    }

    if (desc.kind == RdgResourceKind::Texture3D && desc.array_size.value_or(1u) > 1u) {
        return make_error(error_code, "Texture3D RDG resources cannot have array_size > 1.",
                          desc.name);
    }

    if (desc.kind == RdgResourceKind::TextureCube) {
        if (desc.depth.value_or(1u) != 1u) {
            return make_error(error_code, "TextureCube RDG resources must have depth == 1.",
                              desc.name);
        }
        const u32 arr = desc.array_size.value_or(6u);
        if (arr < 6u || (arr % 6u) != 0u) {
            return make_error(
                error_code,
                "TextureCube RDG resources require array_size to be a positive multiple of 6.",
                desc.name);
        }
    }

    if (desc.kind != RdgResourceKind::Texture3D && desc.depth.value_or(1u) > 1u) {
        return make_error(error_code, "Only Texture3D RDG resources may specify depth > 1.",
                          desc.name);
    }

    return {};
}

Result<void> validate_pass_desc(const RdgPassDesc& desc, ErrorCode error_code) {
    if (desc.name.empty()) {
        return make_error(error_code, "RDG pass name cannot be empty.");
    }
    for (const auto& read_name : desc.reads) {
        if (read_name.empty()) {
            return make_error(error_code, "RDG pass contains an empty resource name in reads.",
                              desc.name);
        }
    }
    for (const auto& write_name : desc.writes) {
        if (write_name.empty()) {
            return make_error(error_code, "RDG pass contains an empty resource name in writes.",
                              desc.name);
        }
    }
    return {};
}

Result<RdgDocument> parse_and_validate_document(std::string_view json_text) {
    if (json_text.size() >= 3 &&
        static_cast<unsigned char>(json_text[0]) == 0xEF &&
        static_cast<unsigned char>(json_text[1]) == 0xBB &&
        static_cast<unsigned char>(json_text[2]) == 0xBF) {
        json_text.remove_prefix(3);
    }

    RdgDocument doc;
    try {
        const auto ec = glz::read_json(doc, json_text);
        if (ec) {
            return make_error(ErrorCode::ParseError, "Failed to parse RDG JSON document.",
                              glz::format_error(ec, json_text));
        }
    } catch (const std::exception& ex) {
        return make_error(ErrorCode::ParseError,
                          "Unexpected parser exception while reading RDG JSON.", ex.what());
    }

    if (doc.version != "1.0") {
        return make_error(ErrorCode::SchemaValidationError,
                          "Unsupported RDG document version (expected \"1.0\").", doc.version);
    }

    StringSet declared_resources;
    declared_resources.reserve(doc.resources.size());
    for (const auto& res : doc.resources) {
        if (auto vr = validate_resource_desc(res, ErrorCode::SchemaValidationError); !vr) {
            return std::unexpected(vr.error());
        }
        if (!declared_resources.insert(res.name).second) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Duplicate RDG resource name: " + res.name, res.name);
        }
    }

    StringSet declared_passes;
    declared_passes.reserve(doc.passes.size());
    for (const auto& pass : doc.passes) {
        if (auto vp = validate_pass_desc(pass, ErrorCode::SchemaValidationError); !vp) {
            return std::unexpected(vp.error());
        }
        if (!declared_passes.insert(pass.name).second) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Duplicate RDG pass name: " + pass.name, pass.name);
        }
        for (const auto& read_name : pass.reads) {
            if (!declared_resources.contains(read_name)) {
                return make_error(ErrorCode::SchemaValidationError,
                                  "RDG pass '" + pass.name + "' reads undeclared resource '" +
                                      read_name + "'.",
                                  read_name);
            }
        }
        for (const auto& write_name : pass.writes) {
            if (!declared_resources.contains(write_name)) {
                return make_error(ErrorCode::SchemaValidationError,
                                  "RDG pass '" + pass.name + "' writes undeclared resource '" +
                                      write_name + "'.",
                                  write_name);
            }
        }
    }

    return doc;
}

} // namespace yr::render::detail

namespace yr::render {

Result<void> RenderGraph::load_from_json(std::string_view json_text) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }

    auto parsed = detail::parse_and_validate_document(json_text);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }

    RdgDocument& doc = *parsed;

    std::vector<RdgResourceEntry> new_resources;
    StringMap<u32> new_resource_indices;
    new_resources.reserve(doc.resources.size());
    new_resource_indices.reserve(doc.resources.size());

    for (auto& res_desc : doc.resources) {
        const u32 idx = static_cast<u32>(new_resources.size());
        new_resource_indices.emplace(res_desc.name, idx);
        new_resources.push_back(RdgResourceEntry{
            .desc = std::move(res_desc),
            .is_external = false,
            .external_handle = {},
            .explicit_output = false,
        });
    }

    std::vector<RdgPassEntry> new_passes;
    StringMap<u32> new_pass_indices;
    new_passes.reserve(doc.passes.size());
    new_pass_indices.reserve(doc.passes.size());

    for (auto& pass_desc : doc.passes) {
        const u32 idx = static_cast<u32>(new_passes.size());
        new_pass_indices.emplace(pass_desc.name, idx);
        new_passes.push_back(RdgPassEntry{
            .desc = std::move(pass_desc),
            .callback = {},
        });
    }

    // Commit validated graph definition; keep owned_gpu_textures alive until release_gpu_resources/compile.
    impl_->resources = std::move(new_resources);
    impl_->resource_indices = std::move(new_resource_indices);
    impl_->passes = std::move(new_passes);
    impl_->pass_indices = std::move(new_pass_indices);
    impl_->compiled = false;
    impl_->compiled_width = 0;
    impl_->compiled_height = 0;
    impl_->active_pass_indices.clear();
    impl_->compiled_textures.clear();
    impl_->stats = RdgCompiledStats{};
    return {};
}

Result<void> RenderGraph::load_from_file(const std::filesystem::path& path) {
    if (path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "RDG file path cannot be empty.");
    }

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return make_error(ErrorCode::NotFound, "RDG file does not exist.", path.string());
    }

    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open RDG file for reading.",
                          path.string());
    }

    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        return make_error(ErrorCode::IoError, "Failed while reading RDG file.", path.string());
    }

    return load_from_json(oss.str());
}

} // namespace yr::render
