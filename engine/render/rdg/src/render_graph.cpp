#include "rdg_internal.hpp"
#include "yunreal/core/profile.hpp"

#include <algorithm>

namespace yr::render {

rhi::TextureHandle RdgExecutionContext::texture(std::string_view name) const noexcept {
    return graph ? graph->get_texture(name) : rhi::TextureHandle{};
}

RenderGraph::RenderGraph() : impl_(std::make_unique<Impl>()) {}
RenderGraph::~RenderGraph() = default;
RenderGraph::RenderGraph(RenderGraph&&) noexcept = default;
RenderGraph& RenderGraph::operator=(RenderGraph&&) noexcept = default;

void RenderGraph::clear() {
    if (!impl_) {
        return;
    }
    impl_->resources.clear();
    impl_->resource_indices.clear();
    impl_->passes.clear();
    impl_->pass_indices.clear();
    impl_->compiled = false;
    impl_->compiled_width = 0;
    impl_->compiled_height = 0;
    impl_->active_pass_indices.clear();
    impl_->compiled_textures.clear();
    impl_->stats = RdgCompiledStats{};
}

Result<void> RenderGraph::add_resource(const RdgResourceDesc& desc) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (auto valid = detail::validate_resource_desc(desc, ErrorCode::InvalidArgument); !valid) {
        return valid;
    }
    if (impl_->resource_indices.contains(desc.name)) {
        return make_error(ErrorCode::AlreadyExists,
                          "Duplicate RDG resource name: " + desc.name, desc.name);
    }

    const u32 idx = static_cast<u32>(impl_->resources.size());
    impl_->resource_indices.emplace(desc.name, idx);
    impl_->resources.push_back(RdgResourceEntry{
        .desc = desc,
        .is_external = false,
        .external_handle = {},
        .explicit_output = false,
    });
    impl_->compiled = false;
    return {};
}

Result<void> RenderGraph::add_pass(const RdgPassDesc& desc, RdgPassCallback callback) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (auto valid = detail::validate_pass_desc(desc, ErrorCode::InvalidArgument); !valid) {
        return valid;
    }
    if (impl_->pass_indices.contains(desc.name)) {
        return make_error(ErrorCode::InvalidArgument, "Duplicate RDG pass name: " + desc.name,
                          desc.name);
    }

    const u32 idx = static_cast<u32>(impl_->passes.size());
    impl_->pass_indices.emplace(desc.name, idx);
    impl_->passes.push_back(RdgPassEntry{
        .desc = desc,
        .callback = std::move(callback),
    });
    impl_->compiled = false;
    return {};
}

Result<void> RenderGraph::add_pass_before(std::string_view anchor,
                                          const RdgPassDesc& desc,
                                          RdgPassCallback callback) {
    if (!impl_ || !impl_->pass_indices.contains(anchor)) {
        return make_error(ErrorCode::NotFound, "RDG anchor pass not found: " + std::string(anchor),
                          desc.name);
    }
    if (auto r = add_pass(desc, std::move(callback)); !r) {
        return r;
    }
    const u32 at = impl_->pass_indices.find(anchor)->second;
    std::rotate(impl_->passes.begin() + at, impl_->passes.end() - 1, impl_->passes.end());
    for (u32 i = at; i < impl_->passes.size(); ++i) {
        impl_->pass_indices[impl_->passes[i].desc.name] = i;
    }
    return {};
}

Result<void> RenderGraph::set_pass_callback(std::string_view pass_name, RdgPassCallback callback) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (pass_name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "RDG pass name cannot be empty.");
    }
    const auto it = impl_->pass_indices.find(pass_name);
    if (it == impl_->pass_indices.end()) {
        return make_error(ErrorCode::NotFound,
                          "RDG pass not found: " + std::string(pass_name),
                          std::string(pass_name));
    }
    impl_->passes[it->second].callback = std::move(callback);
    return {};
}

Result<void> RenderGraph::set_resource_extent(std::string_view name, u32 width, u32 height) {
    if (width == 0u || height == 0u) {
        return make_error(ErrorCode::InvalidArgument, "RDG resource extent must be greater than zero.",
                          std::string(name));
    }
    if (!impl_) {
        return make_error(ErrorCode::NotFound, "RDG resource not found: " + std::string(name), std::string(name));
    }
    const auto it = impl_->resource_indices.find(name);
    if (it == impl_->resource_indices.end()) {
        return make_error(ErrorCode::NotFound, "RDG resource not found: " + std::string(name), std::string(name));
    }
    RdgResourceDesc& desc = impl_->resources[it->second].desc;
    if (desc.fixed_width != width || desc.fixed_height != height) {
        desc.fixed_width = width;
        desc.fixed_height = height;
        impl_->compiled = false;
    }
    return {};
}

Result<void> RenderGraph::import_external_texture(std::string_view name,
                                                  rhi::TextureHandle texture) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "External texture name cannot be empty.");
    }
    if (!texture.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "Cannot import invalid external texture handle.", std::string(name));
    }

    const auto it = impl_->resource_indices.find(name);
    if (it != impl_->resource_indices.end()) {
        auto& entry = impl_->resources[it->second];
        const bool was_external = entry.is_external;
        entry.is_external = true;
        entry.external_handle = texture;
        if (was_external && impl_->compiled) {
            const auto tex_it = impl_->compiled_textures.find(name);
            if (tex_it != impl_->compiled_textures.end()) {
                tex_it->second = texture;
            }
        } else {
            impl_->compiled = false;
        }
        return {};
    }

    const u32 idx = static_cast<u32>(impl_->resources.size());
    std::string owned_name(name);
    RdgResourceDesc desc{};
    desc.name = owned_name;
    desc.kind = RdgResourceKind::Texture2D;
    desc.format = "RGBA8_UNORM";
    desc.transient = false;

    impl_->resource_indices.emplace(owned_name, idx);
    impl_->resources.push_back(RdgResourceEntry{
        .desc = std::move(desc),
        .is_external = true,
        .external_handle = texture,
        .explicit_output = false,
    });
    impl_->compiled = false;
    return {};
}

Result<void> RenderGraph::mark_output(std::string_view resource_name) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (resource_name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Output resource name cannot be empty.");
    }
    const auto it = impl_->resource_indices.find(resource_name);
    if (it == impl_->resource_indices.end()) {
        return make_error(ErrorCode::NotFound,
                          "Cannot mark undeclared RDG resource as output: " +
                              std::string(resource_name),
                          std::string(resource_name));
    }
    impl_->resources[it->second].explicit_output = true;
    impl_->compiled = false;
    return {};
}

Result<void> RenderGraph::compile(rhi::IRhiDevice& device, u32 width, u32 height) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    return detail::compile_graph(*impl_, device, width, height);
}

Result<void> RenderGraph::execute(rhi::IRhiDevice& device,
                                  rhi::IRhiCommandList& cmd_list) const {
    if (!impl_ || !impl_->compiled) {
        return make_error(ErrorCode::InvalidArgument,
                          "RenderGraph must be compiled before execute().");
    }

    const RdgExecutionContext ctx{
        .device = &device,
        .graph = this,
        .width = impl_->compiled_width,
        .height = impl_->compiled_height,
    };

    for (const u32 pass_idx : impl_->active_pass_indices) {
        const auto& entry = impl_->passes[pass_idx];
        if (!entry.callback) {
            continue;
        }
        const profile::ScopedZone zone(profile::zones_wanted() ? profile::intern_site(entry.desc.name) : nullptr);
        if (auto res = entry.callback(cmd_list, ctx); !res) {
            return res;
        }
    }

    return {};
}

rhi::TextureHandle RenderGraph::get_texture(std::string_view resource_name) const noexcept {
    if (!impl_ || resource_name.empty()) {
        return rhi::TextureHandle{};
    }
    if (const auto it = impl_->compiled_textures.find(resource_name);
        it != impl_->compiled_textures.end()) {
        return it->second;
    }
    if (const auto idx_it = impl_->resource_indices.find(resource_name);
        idx_it != impl_->resource_indices.end()) {
        const auto& entry = impl_->resources[idx_it->second];
        if (entry.is_external) {
            return entry.external_handle;
        }
    }
    return rhi::TextureHandle{};
}

const RdgCompiledStats& RenderGraph::last_stats() const noexcept {
    static const RdgCompiledStats kEmptyStats{};
    return impl_ ? impl_->stats : kEmptyStats;
}

void RenderGraph::release_gpu_resources(rhi::IRhiDevice& device) {
    if (!impl_) {
        return;
    }
    detail::release_owned_textures(*impl_, device);
}

} // namespace yr::render
