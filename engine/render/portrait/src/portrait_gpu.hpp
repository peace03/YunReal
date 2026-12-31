#pragma once

#include "portrait_shaders.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render::portrait {

inline constexpr u32 kAll = ~0u;

/// A buffer, sampler or (part of a) texture that a shader reads by name.
struct Resource {
    rhi::BufferHandle buffer{};
    rhi::SamplerHandle sampler{};
    rhi::TextureHandle texture{};
    u32 mip = kAll;
    u32 layer = kAll;
    u32 layers = 1;

    Resource() = default;
    Resource(rhi::BufferHandle b) : buffer(b) {}   // NOLINT(google-explicit-constructor)
    Resource(rhi::SamplerHandle s) : sampler(s) {} // NOLINT(google-explicit-constructor)
    Resource(rhi::TextureHandle t, u32 mip_level = kAll, u32 first_layer = kAll, u32 layer_count = 1) // NOLINT(google-explicit-constructor)
        : texture(t), mip(mip_level), layer(first_layer), layers(layer_count) {}
};
using ResourceTable = std::map<std::string, Resource, std::less<>>;

struct ShaderPath {
    std::string_view module; ///< file name without .slang
    std::string_view entry;
    std::vector<std::string> defines{};
};

struct RasterState {
    std::vector<rhi::Format> colours;
    rhi::Format depth = rhi::Format::Unknown;
    bool depth_write = true;
    rhi::CompareOp depth_compare = rhi::CompareOp::Greater;
    bool blend = false;
    rhi::BlendEquation equation = rhi::BlendEquation::Alpha;
    std::vector<u8> write_masks{};
    std::vector<rhi::VertexAttribute> attributes{};
    u32 vertex_stride = 0;
};

enum class BufferUse : u8 { Storage, Uniform, Index, Vertex, Indirect, Readback };

/// Owns the portrait's GPU objects and binds resources to shaders by their names. The first error sticks:
/// later calls do nothing and status() reports it, so pass code reads as a list of passes.
class PortraitGpu {
public:
    PortraitGpu(rhi::IRhiDevice& device, std::filesystem::path shader_dir);
    /// GPU objects of one person: programs come from `pool`, and so does every resource this one has no name for.
    explicit PortraitGpu(PortraitGpu& pool) : device_(pool.device_), pool_(&pool) {}
    ~PortraitGpu();
    PortraitGpu(const PortraitGpu&) = delete;
    PortraitGpu& operator=(const PortraitGpu&) = delete;

    [[nodiscard]] rhi::IRhiDevice& device() noexcept { return device_; }
    [[nodiscard]] Result<void> status() const;
    void fail(Error error);
    void check(const Result<void>& r) {
        if (!r) fail(r.error());
    }
    [[nodiscard]] u64 memory_bytes() const noexcept;
    /// Adds the bytes of every living buffer and texture under its name.
    void list_memory(std::map<std::string, u64>& bytes_by_name) const;

    /// Every shader of `module` this object asks for from now on is compiled with `name` defined.
    void define(std::string_view module, std::string_view name) { defines_.emplace(module, name); }

    /// Storage buffers start zeroed when `data` is empty.
    rhi::BufferHandle buffer(std::string_view name, u64 bytes, BufferUse use, std::span<const u8> data = {});
    template <typename T>
    rhi::BufferHandle buffer(std::string_view name, const std::vector<T>& data, BufferUse use = BufferUse::Storage) {
        return buffer(name, data.size() * sizeof(T), use, as_bytes(data));
    }
    template <typename T>
    rhi::BufferHandle uniform(std::string_view name, const T& value) {
        return buffer(name, sizeof(T), BufferUse::Uniform, {reinterpret_cast<const u8*>(&value), sizeof(T)});
    }
    template <typename T>
    void upload(rhi::BufferHandle target, const T& value, u64 offset = 0) {
        if (ok()) check(device_.upload_buffer(target, {reinterpret_cast<const u8*>(&value), sizeof(T)}, offset));
    }
    rhi::TextureHandle texture(const rhi::TextureDesc& desc);
    void upload(rhi::TextureHandle target, std::span<const u8> data, u32 layer = 0);
    /// Copies out of a BufferUse::Readback buffer whose submission has finished.
    void read(rhi::BufferHandle source, std::span<u8> out) {
        if (!ok()) return;
        if (const auto r = device_.read_buffer(source, out); !r) fail(r.error());
    }
    void clear(const rhi::TextureDesc& desc, rhi::TextureHandle target);
    void release(rhi::TextureHandle handle);
    /// `mine` and `theirs` (same size, owned by `other`) change places, owners included.
    void trade(rhi::TextureHandle& mine, PortraitGpu& other, rhi::TextureHandle& theirs);
    void release(rhi::BufferHandle handle);
    rhi::SamplerHandle sampler(const rhi::SamplerDesc& desc);

    /// Resources found by name when a pass does not override them.
    ResourceTable table;

    void dispatch(rhi::IRhiCommandList& cmd, const ShaderPath& shader, const ResourceTable& overrides, u32 x, u32 y = 1, u32 z = 1);
    /// Group counts come from `arguments`, a BufferUse::Indirect buffer.
    void dispatch_indirect(rhi::IRhiCommandList& cmd, const ShaderPath& shader, const ResourceTable& overrides, rhi::BufferHandle arguments, u64 offset);
    /// Binds pipeline and resources inside an open render pass; false when a draw must be skipped.
    [[nodiscard]] bool bind(rhi::IRhiCommandList& cmd, const ShaderPath& vertex, std::string_view fragment_entry,
                            const RasterState& state, const ResourceTable& overrides = {});

    /// Records with `body`, submits and waits.
    template <typename F>
    void run(F&& body) {
        if (!ok()) return;
        auto cmd = device_.create_command_list();
        if (!cmd) return fail(cmd.error());
        (*cmd)->begin();
        body(**cmd);
        (*cmd)->end();
        if (!ok()) return;
        check(device_.submit(**cmd));
        device_.wait_for_submission(device_.last_submission_id());
    }
    [[nodiscard]] bool ok() const noexcept { return !error_; }

private:
    struct NamedBinding : SpirvBinding {
        std::string name;
    };
    struct Stage {
        rhi::ShaderHandle shader{};
        std::vector<NamedBinding> bindings;
    };
    struct Program {
        rhi::ComputePipelineHandle compute{};
        rhi::PipelineHandle graphics{};
        std::vector<NamedBinding> bindings;
    };
    template <typename Handle>
    struct Allocation {
        Handle handle{};
        u64 bytes = 0;
        std::string name;
    };
    template <typename T>
    static std::span<const u8> as_bytes(const std::vector<T>& v) {
        return {reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(T)};
    }
    const Stage* stage(const ShaderPath& path, rhi::ShaderStage kind);
    /// `shader` with the defines of its module.
    [[nodiscard]] ShaderPath variant(ShaderPath shader) const;
    const Program* compute_program(const ShaderPath& path);
    const Program* graphics_program(const ShaderPath& vertex, std::string_view fragment_entry, const RasterState& state);
    /// Name of the pass, empty when it cannot run.
    std::string bind_compute(rhi::IRhiCommandList& cmd, const ShaderPath& shader, const ResourceTable& overrides);
    void bind_resources(rhi::IRhiCommandList& cmd, const Program& program, const ResourceTable& overrides, std::string_view what);

    rhi::IRhiDevice& device_;
    PortraitGpu* pool_ = nullptr;
    std::filesystem::path shader_dir_;
    std::unique_ptr<asset::IShaderCompiler> compiler_;
    std::multimap<std::string, std::string, std::less<>> defines_;
    std::unique_ptr<Error> error_;
    std::map<std::string, Stage> stages_;
    std::map<std::string, Program> programs_;
    std::vector<Allocation<rhi::BufferHandle>> buffers_;
    std::vector<Allocation<rhi::TextureHandle>> textures_;
    std::vector<rhi::SamplerHandle> samplers_;
};

[[nodiscard]] constexpr u32 groups(u32 items, u32 group_size) noexcept {
    return items == 0 ? 1u : (items + group_size - 1u) / group_size;
}

} // namespace yr::render::portrait
