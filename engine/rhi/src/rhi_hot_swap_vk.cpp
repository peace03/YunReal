// Phase G2-b: prepare_shader_swap (see rhi_device.hpp).
#include "rhi_device_vk.hpp"

#include <optional>

namespace yr::rhi {

/// New objects held next to the running ones until commit() moves them into their slots.
class ShaderSwapVk final : public IShaderSwap {
public:
    struct Shader {
        ShaderHandle handle;
        InternalShader fresh;
    };
    template <typename Handle, typename Pipeline>
    struct Built {
        Handle handle;
        Pipeline fresh;
    };

    explicit ShaderSwapVk(RhiDeviceVk& device) : device_(device) {}

    [[nodiscard]] const InternalShader* replaced(ShaderHandle h) const {
        const auto it = std::ranges::find(shaders, h, &Shader::handle);
        return it == shaders.end() ? nullptr : &it->fresh;
    }

    /// The module a rebuilt pipeline uses for `h`: the new one, else the running one (mutex held).
    [[nodiscard]] nvrhi::ShaderHandle module(ShaderHandle h) const {
        if (const InternalShader* fresh = replaced(h)) return fresh->shader;
        const InternalShader* running = device_.shaders_.get(h);
        return running != nullptr ? running->shader : nvrhi::ShaderHandle{};
    }

    [[nodiscard]] Result<u32> commit() override {
        device_.wait_idle(); // nothing in flight or recorded refers to the old objects past this point
        const std::scoped_lock lock(device_.shader_pools_mutex_);
        for (Shader& s : shaders) {
            if (InternalShader* slot = device_.shaders_.get(s.handle)) *slot = std::move(s.fresh);
        }
        u32 count = 0;
        const auto put = [&](auto& pool, auto& built) {
            for (auto& b : built) {
                if (auto* slot = pool.get(b.handle)) { // destroyed meanwhile: dropped
                    *slot = std::move(b.fresh);
                    ++count;
                }
            }
        };
        put(device_.pipelines_, graphics);
        put(device_.compute_pipelines_, compute);
        put(device_.meshlet_pipelines_, meshlet);
        // shortcut: a pipeline first created between prepare and commit keeps the old code until the
        // next edit of its shader; rebuild those here if a pass ever creates pipelines that late.
        return count;
    }

    RhiDeviceVk& device_;
    std::vector<Shader> shaders;
    std::vector<Built<PipelineHandle, InternalPipeline>> graphics;
    std::vector<Built<ComputePipelineHandle, InternalComputePipeline>> compute;
    std::vector<Built<MeshletPipelineHandle, InternalMeshletPipeline>> meshlet;
};

Result<std::unique_ptr<IShaderSwap>> RhiDeviceVk::prepare_shader_swap(
    std::span<const ShaderReplacement> replacements) {
    auto swap = std::make_unique<ShaderSwapVk>(*this);
    const u32 errors_before = validation_error_count();

    // 1. Snapshot the affected shader and pipeline descriptions.
    std::vector<std::pair<ShaderHandle, ShaderDesc>> shader_descs;
    {
        const std::scoped_lock lock(shader_pools_mutex_);
        shaders_.for_each([&](ShaderHandle h, InternalShader& s) {
            for (const ShaderReplacement& r : replacements) {
                if (s.desc.spirv != r.old_spirv) continue;
                ShaderDesc desc = s.desc;
                desc.spirv = r.new_spirv;
                shader_descs.emplace_back(h, std::move(desc));
                return;
            }
        });
    }
    for (auto& [handle, desc] : shader_descs) {
        auto module = build_shader(desc);
        if (!module) return std::unexpected(module.error());
        swap->shaders.push_back({handle, {.shader = std::move(*module), .desc = std::move(desc)}});
    }

    struct Graphics {
        PipelineHandle handle;
        GraphicsPipelineDesc desc;
        nvrhi::ShaderHandle vs, fs;
    };
    struct Compute {
        ComputePipelineHandle handle;
        ComputePipelineDesc desc;
        nvrhi::ShaderHandle cs;
    };
    struct Meshlet {
        MeshletPipelineHandle handle;
        MeshletPipelineDesc desc;
        nvrhi::ShaderHandle ts, ms, ps;
    };
    std::vector<Graphics> graphics;
    std::vector<Compute> compute;
    std::vector<Meshlet> meshlet;
    {
        const std::scoped_lock lock(shader_pools_mutex_);
        const auto uses = [&](ShaderHandle h) { return swap->replaced(h) != nullptr; };
        pipelines_.for_each([&](PipelineHandle h, InternalPipeline& p) {
            const auto& d = p.desc;
            if (uses(d.vertex_shader) || uses(d.fragment_shader)) {
                graphics.push_back({h, d, swap->module(d.vertex_shader), swap->module(d.fragment_shader)});
            }
        });
        compute_pipelines_.for_each([&](ComputePipelineHandle h, InternalComputePipeline& p) {
            if (uses(p.desc.compute_shader)) compute.push_back({h, p.desc, swap->module(p.desc.compute_shader)});
        });
        meshlet_pipelines_.for_each([&](MeshletPipelineHandle h, InternalMeshletPipeline& p) {
            const auto& d = p.desc;
            if (uses(d.task_shader) || uses(d.mesh_shader) || uses(d.fragment_shader)) {
                meshlet.push_back({h, d, swap->module(d.task_shader), swap->module(d.mesh_shader),
                                   swap->module(d.fragment_shader)});
            }
        });
    }

    // 2. Driver compiles, outside the lock. A pipeline whose other module was destroyed is skipped.
    std::optional<Error> error;
    const auto keep = [&](auto handle, auto built, const std::string& name, auto& out) {
        if (!built) {
            error = built.error();
            error->message += " (" + name + ")";
            return;
        }
        out.push_back({handle, std::move(*built)});
    };
    for (const Graphics& g : graphics) {
        if (error || !g.vs || !g.fs) continue;
        keep(g.handle, build_graphics(g.desc, g.vs, g.fs), g.desc.debug_name, swap->graphics);
    }
    for (const Compute& c : compute) {
        if (error || !c.cs) continue;
        keep(c.handle, build_compute(c.desc, c.cs), c.desc.debug_name, swap->compute);
    }
    for (const Meshlet& m : meshlet) {
        if (error || !m.ms || !m.ps) continue;
        keep(m.handle, build_meshlet(m.desc, m.ts, m.ms, m.ps), m.desc.debug_name, swap->meshlet);
    }
    if (!error && validation_error_count() != errors_before) {
        error = Error{ErrorCode::RhiError, "the new shaders do not fit their pipelines (Vulkan validation)", {}};
    }
    if (error) return std::unexpected(*error);
    return std::unique_ptr<IShaderSwap>(std::move(swap));
}

} // namespace yr::rhi
