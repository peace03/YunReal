#include "portrait_gpu.hpp"

#include <algorithm>

namespace yr::render::portrait {

using rhi::BindingKind;

PortraitGpu::PortraitGpu(rhi::IRhiDevice& device, std::filesystem::path shader_dir)
    : device_(device), shader_dir_(std::move(shader_dir)) {
    auto compiler = asset::create_slang_compiler();
    if (!compiler) {
        fail(compiler.error());
        return;
    }
    compiler_ = std::move(*compiler);
}

PortraitGpu::~PortraitGpu() {
    device_.wait_idle();
    for (const auto& [key, p] : programs_) {
        if (p.compute.is_valid()) device_.destroy_compute_pipeline(p.compute);
        if (p.graphics.is_valid()) device_.destroy_pipeline(p.graphics);
    }
    for (const auto& [key, s] : stages_) device_.destroy_shader(s.shader);
    for (const auto& b : buffers_) device_.destroy_buffer(b.handle);
    for (const auto& t : textures_) device_.destroy_texture(t.handle);
    for (const auto s : samplers_) device_.destroy_sampler(s);
}

Result<void> PortraitGpu::status() const {
    if (error_) return std::unexpected(*error_);
    return {};
}

void PortraitGpu::fail(Error error) {
    if (!error_) error_ = std::make_unique<Error>(std::move(error));
}

u64 PortraitGpu::memory_bytes() const noexcept {
    u64 sum = 0;
    for (const auto& b : buffers_) sum += b.bytes;
    for (const auto& t : textures_) sum += t.bytes;
    return sum;
}

void PortraitGpu::list_memory(std::map<std::string, u64>& bytes_by_name) const {
    for (const auto& b : buffers_) bytes_by_name[b.name] += b.bytes;
    for (const auto& t : textures_) bytes_by_name[t.name] += t.bytes;
}

rhi::BufferHandle PortraitGpu::buffer(std::string_view name, u64 bytes, BufferUse use, std::span<const u8> data) {
    if (!ok()) return {};
    auto b = device_.create_buffer({.size_bytes = bytes, .vertex_buffer = use == BufferUse::Vertex, .index_buffer = use == BufferUse::Index,
                                    .uniform_buffer = use == BufferUse::Uniform,
                                    .storage_buffer = use == BufferUse::Storage || use == BufferUse::Index || use == BufferUse::Indirect,
                                    .cpu_readable = use == BufferUse::Readback, .indirect_buffer = use == BufferUse::Indirect, .debug_name = "portrait_" + std::string(name)});
    if (!b) {
        fail(b.error());
        return {};
    }
    buffers_.push_back({*b, bytes, std::string(name)});
    if (!data.empty()) {
        check(device_.upload_buffer(*b, data));
    } else if (use == BufferUse::Storage) {
        check(device_.upload_buffer(*b, std::vector<u8>(bytes)));
    }
    return *b;
}

rhi::TextureHandle PortraitGpu::texture(const rhi::TextureDesc& desc) {
    if (!ok()) return {};
    auto t = device_.create_texture(desc);
    if (!t) {
        fail(t.error());
        return {};
    }
    constexpr std::string_view kPrefix = "portrait_";
    const std::string_view name = desc.debug_name;
    textures_.push_back({*t, device_.texture_memory_bytes(*t), std::string(name.starts_with(kPrefix) ? name.substr(kPrefix.size()) : name)});
    return *t;
}

void PortraitGpu::upload(rhi::TextureHandle target, std::span<const u8> data, u32 layer) {
    if (ok()) check(device_.upload_texture_slice(target, data, 0, layer));
}

void PortraitGpu::clear(const rhi::TextureDesc& desc, rhi::TextureHandle target) {
    if (!ok()) return;
    const std::vector<u8> zeros(usize{desc.width} * desc.height * 16);
    for (u32 layer = 0; layer < desc.array_size; ++layer) upload(target, zeros, layer);
}

void PortraitGpu::release(rhi::TextureHandle handle) {
    if (std::erase_if(textures_, [&](const auto& t) { return t.handle == handle; }) != 0) device_.destroy_texture(handle);
}

void PortraitGpu::trade(rhi::TextureHandle& mine, PortraitGpu& other, rhi::TextureHandle& theirs) {
    const auto a = std::ranges::find(textures_, mine, &Allocation<rhi::TextureHandle>::handle);
    const auto b = std::ranges::find(other.textures_, theirs, &Allocation<rhi::TextureHandle>::handle);
    if (a == textures_.end() || b == other.textures_.end()) return;
    std::swap(a->handle, b->handle);
    std::swap(mine, theirs);
}

void PortraitGpu::release(rhi::BufferHandle handle) {
    if (std::erase_if(buffers_, [&](const auto& b) { return b.handle == handle; }) != 0) device_.destroy_buffer(handle);
}

rhi::SamplerHandle PortraitGpu::sampler(const rhi::SamplerDesc& desc) {
    if (!ok()) return {};
    auto s = device_.create_sampler(desc);
    if (!s) {
        fail(s.error());
        return {};
    }
    samplers_.push_back(*s);
    return *s;
}

const PortraitGpu::Stage* PortraitGpu::stage(const ShaderPath& path, rhi::ShaderStage kind) {
    std::string key = std::string(path.module) + ":" + std::string(path.entry);
    for (const std::string& d : path.defines) key += ";" + d;
    if (const auto it = stages_.find(key); it != stages_.end()) return &it->second;
    const auto source = (shader_dir_ / (std::string(path.module) + ".slang")).string();
    auto compiled = compiler_->compile({.source_path = source, .entry_point = std::string(path.entry),
                                        .include_dirs = {shader_dir_.string()}, .defines = path.defines, .debug_info = false});
    if (!compiled) {
        fail(compiled.error());
        return nullptr;
    }
    auto used = read_spirv_bindings(compiled->bytecode);
    if (!used) {
        fail(used.error());
        return nullptr;
    }
    Stage s;
    for (const SpirvBinding& b : *used) {
        const auto named = std::ranges::find_if(compiled->bindings, [&](const auto& r) { return r.set == b.set && r.binding == b.binding; });
        if (named == compiled->bindings.end()) {
            fail({.code = ErrorCode::CompilationError, .message = "Portrait shader binding without a name", .detail = key});
            return nullptr;
        }
        s.bindings.push_back({b, named->name});
    }
    auto shader = device_.create_shader({.stage = kind, .spirv = std::move(compiled->bytecode), .debug_name = "portrait_" + key});
    if (!shader) {
        fail(shader.error());
        return nullptr;
    }
    s.shader = *shader;
    return &stages_.emplace(std::move(key), std::move(s)).first->second;
}

namespace {

rhi::ResourceBindingDesc layout_item(const SpirvBinding& b) {
    return {.set = b.set, .binding = b.binding, .is_texture = b.kind == BindingKind::TextureSrv, .kind = b.kind, .slice_as_2d = b.plain_2d};
}

} // namespace

ShaderPath PortraitGpu::variant(ShaderPath shader) const {
    const auto [first, last] = defines_.equal_range(shader.module);
    for (auto it = first; it != last; ++it) shader.defines.push_back(it->second);
    return shader;
}

const PortraitGpu::Program* PortraitGpu::compute_program(const ShaderPath& path) {
    if (pool_ != nullptr) {
        const Program* p = pool_->compute_program(path);
        if (p == nullptr) check(pool_->status());
        return p;
    }
    const Stage* s = stage(path, rhi::ShaderStage::Compute);
    if (s == nullptr) return nullptr;
    std::string key = "c" + std::to_string(reinterpret_cast<std::uintptr_t>(s));
    if (const auto it = programs_.find(key); it != programs_.end()) return &it->second;
    Program p{.bindings = s->bindings};
    rhi::ComputePipelineDesc desc{.compute_shader = s->shader, .debug_name = "portrait_" + std::string(path.module)};
    for (const NamedBinding& b : p.bindings) desc.bindings.push_back(layout_item(b));
    auto pipeline = device_.create_compute_pipeline(desc);
    if (!pipeline) {
        fail(pipeline.error());
        return nullptr;
    }
    p.compute = *pipeline;
    return &programs_.emplace(std::move(key), std::move(p)).first->second;
}

const PortraitGpu::Program* PortraitGpu::graphics_program(const ShaderPath& vertex, std::string_view fragment_entry, const RasterState& state) {
    if (pool_ != nullptr) {
        const Program* p = pool_->graphics_program(vertex, fragment_entry, state);
        if (p == nullptr) check(pool_->status());
        return p;
    }
    // One raster state per shader pair, first colour format and depth write is enough here.
    std::string key = "g" + std::string(vertex.module) + ":" + std::string(vertex.entry) + "+" + std::string(fragment_entry) + ":" +
                      std::to_string(state.colours.empty() ? 0 : static_cast<int>(state.colours[0])) + (state.depth_write ? "w" : "");
    for (const std::string& d : vertex.defines) key += ";" + d;
    if (const auto it = programs_.find(key); it != programs_.end()) return &it->second;
    const Stage* vs = stage(vertex, rhi::ShaderStage::Vertex);
    const Stage* fs = fragment_entry.empty() ? nullptr : stage({vertex.module, fragment_entry, vertex.defines}, rhi::ShaderStage::Fragment);
    if (vs == nullptr || (fs == nullptr && !fragment_entry.empty())) return nullptr;
    Program p{.bindings = vs->bindings};
    if (fs != nullptr) {
        for (const NamedBinding& b : fs->bindings) {
            if (std::ranges::none_of(p.bindings, [&](const NamedBinding& o) { return o.set == b.set && o.binding == b.binding; })) p.bindings.push_back(b);
        }
    }
    rhi::GraphicsPipelineDesc desc{.vertex_shader = vs->shader, .vertex_attributes = state.attributes, .vertex_stride_bytes = state.vertex_stride,
                                   .color_formats = state.colours, .depth_format = state.depth, .depth_test = state.depth != rhi::Format::Unknown,
                                   .depth_write = state.depth != rhi::Format::Unknown && state.depth_write, .cull_back = false,
                                   .debug_name = "portrait_" + std::string(vertex.entry), .blend_enable = state.blend,
                                   .depth_compare = state.depth_compare, .color_write_masks = state.write_masks, .blend_equation = state.equation};
    if (fs != nullptr) desc.fragment_shader = fs->shader;
    for (const NamedBinding& b : p.bindings) desc.bindings.push_back(layout_item(b));
    auto pipeline = device_.create_graphics_pipeline(desc);
    if (!pipeline) {
        fail(pipeline.error());
        return nullptr;
    }
    p.graphics = *pipeline;
    return &programs_.emplace(std::move(key), std::move(p)).first->second;
}

void PortraitGpu::bind_resources(rhi::IRhiCommandList& cmd, const Program& program, const ResourceTable& overrides, std::string_view what) {
    for (const NamedBinding& b : program.bindings) {
        auto it = overrides.find(b.name);
        if (it == overrides.end()) {
            it = table.find(b.name);
            const bool shared = it == table.end() && pool_ != nullptr;
            if (shared) it = pool_->table.find(b.name);
            if (it == (shared ? pool_->table : table).end()) {
                return fail({.code = ErrorCode::InvalidArgument, .message = "Portrait pass misses a resource", .detail = std::string(what) + ": " + b.name});
            }
        }
        const Resource& r = it->second;
        switch (b.kind) {
        case BindingKind::ConstantBuffer:
            cmd.set_uniform_buffer(b.set, b.binding, r.buffer);
            break;
        case BindingKind::StorageBufferSrv:
        case BindingKind::StorageBufferUav:
            cmd.set_storage_buffer(b.set, b.binding, r.buffer);
            break;
        case BindingKind::Sampler:
            cmd.set_sampler(b.set, b.binding, r.sampler);
            break;
        case BindingKind::TextureUav:
            cmd.set_storage_texture(b.set, b.binding, r.texture, r.mip == kAll ? 0 : r.mip, r.layer == kAll ? 0 : r.layer);
            break;
        case BindingKind::TextureSrv:
            if (r.mip == kAll && r.layer == kAll) {
                cmd.set_texture(b.set, b.binding, r.texture);
            } else {
                cmd.set_texture_subresource(b.set, b.binding, r.texture,
                                            {.base_mip = r.mip == kAll ? 0 : r.mip, .mip_levels = 1,
                                             .base_array_slice = r.layer == kAll ? 0 : r.layer, .array_slices = r.layers});
            }
            break;
        default:
            break;
        }
    }
}

std::string PortraitGpu::bind_compute(rhi::IRhiCommandList& cmd, const ShaderPath& shader, const ResourceTable& overrides) {
    if (!ok()) return {};
    const Program* p = compute_program(variant(shader));
    if (p == nullptr) return {};
    cmd.set_compute_pipeline(p->compute);
    bind_resources(cmd, *p, overrides, shader.module);
    return ok() ? std::string(shader.module) + "." + std::string(shader.entry) : std::string{};
}

void PortraitGpu::dispatch(rhi::IRhiCommandList& cmd, const ShaderPath& shader, const ResourceTable& overrides, u32 x, u32 y, u32 z) {
    if (const std::string name = bind_compute(cmd, shader, overrides); !name.empty()) cmd.dispatch(x, y, z, name);
}

void PortraitGpu::dispatch_indirect(rhi::IRhiCommandList& cmd, const ShaderPath& shader, const ResourceTable& overrides,
                                    rhi::BufferHandle arguments, u64 offset) {
    if (const std::string name = bind_compute(cmd, shader, overrides); !name.empty()) cmd.dispatch_indirect(arguments, offset, name);
}

bool PortraitGpu::bind(rhi::IRhiCommandList& cmd, const ShaderPath& vertex, std::string_view fragment_entry, const RasterState& state,
                       const ResourceTable& overrides) {
    if (!ok()) return false;
    const Program* p = graphics_program(variant(vertex), fragment_entry, state);
    if (p == nullptr) return false;
    cmd.set_pipeline(p->graphics);
    bind_resources(cmd, *p, overrides, vertex.entry);
    return ok();
}

} // namespace yr::render::portrait
