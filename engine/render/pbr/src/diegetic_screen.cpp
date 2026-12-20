// Item 195 (Phase C2): diegetic RTT screens (diegetic_screen.hpp). Shader: shaders/pbr/diegetic_screen.slang.
#include "yunreal/render/diegetic_screen.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <unordered_map>

namespace yr::render {

namespace {

constexpr u64 kUboSlotBytes = 256;
constexpr u32 kUboSlots = 128;
constexpr u32 kMaxCells = 128u * 64u;
constexpr u64 kCellSlotBytes = u64{kMaxCells} * 4u;
constexpr u32 kCellSlots = 64; // fresh slot per dispatch: a recorded frame never sees a later upload

struct alignas(16) ScreenConstantsGpu {
    u32 width = 1, height = 1, columns = 1, rows = 1;
    u32 atlas_columns = 1, cell_w = 1, cell_h = 1, pad_px = 0;
    f32 px_range = 4.0f, brightness = 1.0f, scanlines = 0.0f, vignette = 0.0f;
    i32 cursor_cell = -1;
    f32 time_seconds = 0.0f;
    u32 atlas_width = 1, atlas_height = 1;
    std::array<f32, 4> text_color{}, accent_color{}, alert_color{}, background{};
};
static_assert(sizeof(ScreenConstantsGpu) <= kUboSlotBytes);

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<std::filesystem::path> shader_path() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "pbr" / "diegetic_screen.slang";
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    std::error_code ec;
    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/pbr/diegetic_screen.slang.");
}

[[nodiscard]] std::array<f32, 4> v4(const std::array<f32, 3>& c) {
    const auto f = [](f32 v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 64.0f) : 0.0f; };
    return {f(c[0]), f(c[1]), f(c[2]), 0.0f};
}

} // namespace

struct DiegeticScreens::Impl {
    asset::MsdfAtlas atlas;
    bool ready = false;
    rhi::TextureHandle atlas_tex;
    rhi::BufferHandle ubo, cells;
    rhi::ShaderHandle cs;
    rhi::ComputePipelineHandle pipe;
    rhi::SamplerHandle sampler;
    struct Screen {
        rhi::TextureHandle tex;
        u32 width = 0, height = 0;
    };
    std::unordered_map<std::string, Screen> screens;
    u32 next_ubo = 0;
    u32 next_cells = 0;
    DiegeticScreenStats stats;

    void release(rhi::IRhiDevice& device) {
        for (auto& [name, s] : screens) {
            if (s.tex.is_valid()) device.destroy_texture(s.tex);
        }
        screens.clear();
        if (atlas_tex.is_valid()) device.destroy_texture(atlas_tex);
        for (auto* b : {&ubo, &cells}) {
            if (b->is_valid()) device.destroy_buffer(*b);
            *b = {};
        }
        if (cs.is_valid()) device.destroy_shader(cs);
        if (pipe.is_valid()) device.destroy_compute_pipeline(pipe);
        if (sampler.is_valid()) device.destroy_sampler(sampler);
        atlas_tex = {};
        cs = {};
        pipe = {};
        sampler = {};
        ready = false;
    }

    Result<void> create(rhi::IRhiDevice& device) {
        auto t = device.create_texture({.width = atlas.width, .height = atlas.height, .format = rhi::Format::RGBA8_UNORM,
                                        .debug_name = "diegetic_msdf_atlas"});
        if (!t) return std::unexpected(t.error());
        atlas_tex = *t;
        if (auto r = device.upload_texture(atlas_tex, atlas.rgba, 0); !r) return r;
        auto u = device.create_buffer({.size_bytes = kUboSlotBytes * kUboSlots, .uniform_buffer = true,
                                       .debug_name = "diegetic_screen_ubo"});
        if (!u) return std::unexpected(u.error());
        ubo = *u;
        auto c = device.create_buffer({.size_bytes = kCellSlotBytes * kCellSlots, .storage_buffer = true,
                                       .debug_name = "diegetic_screen_cells"});
        if (!c) return std::unexpected(c.error());
        cells = *c;
        auto path = shader_path();
        if (!path) return std::unexpected(path.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        auto code = (*compiler)->compile({.source_path = utf8(*path), .entry_point = "cs_main",
                                          .target = asset::ShaderTarget::SpirV});
        if (!code) return std::unexpected(code.error());
        auto s = device.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(code->bytecode),
                                       .entry_point = "main", .debug_name = "diegetic_screen_cs"});
        if (!s) return std::unexpected(s.error());
        cs = *s;
        using rhi::BindingKind;
        using B = rhi::ResourceBindingDesc;
        auto p = device.create_compute_pipeline(
            {.compute_shader = cs,
             .bindings = {B{.binding = 0, .kind = BindingKind::ConstantBuffer},
                          B{.binding = 1, .is_texture = true, .kind = BindingKind::TextureSrv},
                          B{.binding = 2, .kind = BindingKind::StorageBufferSrv},
                          B{.binding = 3, .kind = BindingKind::Sampler},
                          B{.binding = 4, .is_texture = true, .kind = BindingKind::TextureUav}},
             .debug_name = "diegetic_screens"});
        if (!p) return std::unexpected(p.error());
        pipe = *p;
        auto smp = device.create_sampler({.mip_filter = rhi::FilterMode::Linear, .debug_name = "diegetic_linear_clamp"});
        if (!smp) return std::unexpected(smp.error());
        sampler = *smp;
        return {};
    }
};

DiegeticScreens::DiegeticScreens() : impl_(std::make_unique<Impl>()) {}
DiegeticScreens::~DiegeticScreens() = default;
DiegeticScreens::DiegeticScreens(DiegeticScreens&&) noexcept = default;
DiegeticScreens& DiegeticScreens::operator=(DiegeticScreens&&) noexcept = default;

Result<void> DiegeticScreens::initialize(rhi::IRhiDevice& device, const asset::MsdfAtlas& atlas) {
    if (atlas.width == 0 || atlas.height == 0 || atlas.rgba.size() != usize{atlas.width} * atlas.height * 4) {
        return make_error(ErrorCode::InvalidArgument, "Diegetic screens need a built MSDF atlas.");
    }
    destroy(device);
    impl_->atlas = atlas;
    if (auto r = impl_->create(device); !r) {
        device.wait_idle();
        impl_->release(device);
        return r;
    }
    impl_->ready = true;
    impl_->stats.atlas_width = atlas.width;
    impl_->stats.atlas_height = atlas.height;
    impl_->stats.atlas_build_ms = atlas.build_ms;
    return {};
}

bool DiegeticScreens::initialized() const noexcept { return impl_ && impl_->ready; }

const asset::MsdfAtlas& DiegeticScreens::atlas() const noexcept { return impl_->atlas; }

Result<rhi::TextureHandle> DiegeticScreens::ensure_screen(rhi::IRhiDevice& device, const std::string& name, u32 width,
                                                          u32 height) {
    width = std::clamp(width, 16u, 2048u);
    height = std::clamp(height, 16u, 2048u);
    Impl::Screen& s = impl_->screens[name];
    if (s.tex.is_valid() && s.width == width && s.height == height) return s.tex;
    if (s.tex.is_valid()) {
        device.wait_idle();
        device.destroy_texture(s.tex);
    }
    auto t = device.create_texture({.width = width, .height = height, .format = rhi::Format::RGBA8_UNORM, .uav = true,
                                    .debug_name = "diegetic_screen_" + name});
    if (!t) {
        impl_->screens.erase(name);
        return std::unexpected(t.error());
    }
    s = {.tex = *t, .width = width, .height = height};
    // Defined contents before the first dispatch (black screen).
    const std::vector<u8> black(usize{width} * height * 4, 0);
    if (auto r = device.upload_texture(s.tex, black, 0); !r) return std::unexpected(r.error());
    return s.tex;
}

rhi::TextureHandle DiegeticScreens::texture(const std::string& name) const noexcept {
    const auto it = impl_->screens.find(name);
    return it != impl_->screens.end() ? it->second.tex : rhi::TextureHandle{};
}

Result<u32> DiegeticScreens::register_with_rdg(RenderGraph& graph, std::span<const DiegeticScreenFrame> frames,
                                               const std::string& insert_before) {
    Impl* impl = impl_.get();
    impl->stats.screens = static_cast<u32>(impl->screens.size());
    impl->stats.redrawn = 0;
    if (!impl->ready || frames.empty()) return 0u;
    struct Job {
        rhi::TextureHandle tex;
        ScreenConstantsGpu c;
        std::vector<u32> cells;
        u64 ubo_offset = 0;
        u64 cell_offset = 0;
    };
    std::vector<Job> jobs;
    for (const DiegeticScreenFrame& f : frames) {
        const auto it = impl->screens.find(f.name);
        if (it == impl->screens.end() || !it->second.tex.is_valid()) continue;
        const u32 cols = std::clamp(f.columns, 1u, 128u);
        const u32 rows = std::clamp(f.rows, 1u, 64u);
        Job j;
        j.tex = it->second.tex;
        const asset::MsdfAtlas& a = impl->atlas;
        j.c = {.width = it->second.width, .height = it->second.height, .columns = cols, .rows = rows,
               .atlas_columns = a.columns, .cell_w = a.cell_width_px, .cell_h = a.cell_height_px, .pad_px = a.pad_px,
               .px_range = a.px_range,
               .brightness = std::isfinite(f.brightness) ? std::clamp(f.brightness, 0.0f, 64.0f) : 1.0f,
               .scanlines = std::isfinite(f.scanlines) ? std::clamp(f.scanlines, 0.0f, 1.0f) : 0.0f,
               .vignette = std::isfinite(f.vignette) ? std::clamp(f.vignette, 0.0f, 1.0f) : 0.0f,
               .cursor_cell = f.cursor_cell, .time_seconds = std::isfinite(f.time_seconds) ? f.time_seconds : 0.0f,
               .atlas_width = a.width, .atlas_height = a.height,
               .text_color = v4(f.text_color), .accent_color = v4(f.accent_color), .alert_color = v4(f.alert_color),
               .background = v4(f.background)};
        j.cells.assign(usize{cols} * rows, 0u);
        std::copy_n(f.cells.begin(), std::min(f.cells.size(), j.cells.size()), j.cells.begin());
        j.ubo_offset = u64{impl->next_ubo} * kUboSlotBytes;
        j.cell_offset = u64{impl->next_cells} * kCellSlotBytes;
        impl->next_ubo = (impl->next_ubo + 1u) % kUboSlots;
        impl->next_cells = (impl->next_cells + 1u) % kCellSlots;
        jobs.push_back(std::move(j));
    }
    if (jobs.empty()) return 0u;
    impl->stats.redrawn = static_cast<u32>(jobs.size());
    std::vector<rhi::TextureHandle> cb_targets;
    for (const Job& j : jobs) cb_targets.push_back(j.tex);
    auto cb = [impl, jobs = std::move(jobs)](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        for (const Job& j : jobs) {
            if (auto r = ctx.device->upload_buffer(impl->ubo, {reinterpret_cast<const u8*>(&j.c), sizeof(j.c)},
                                                   j.ubo_offset);
                !r) {
                return r;
            }
            if (auto r = ctx.device->upload_buffer(
                    impl->cells, {reinterpret_cast<const u8*>(j.cells.data()), j.cells.size() * sizeof(u32)},
                    j.cell_offset);
                !r) {
                return r;
            }
            cmd.set_compute_pipeline(impl->pipe);
            cmd.set_uniform_buffer(0, 0, impl->ubo, j.ubo_offset, kUboSlotBytes);
            cmd.set_texture(0, 1, impl->atlas_tex);
            cmd.set_storage_buffer(0, 2, impl->cells, j.cell_offset, kCellSlotBytes);
            cmd.set_sampler(0, 3, impl->sampler);
            cmd.set_storage_texture(0, 4, j.tex);
            cmd.dispatch((j.c.width + 7u) / 8u, (j.c.height + 7u) / 8u, 1u, "diegetic_screen");
        }
        return {};
    };
    // The screen textures are graph outputs (external), so the pass is never culled.
    RdgPassDesc desc{.name = "diegetic_screens", .type = RdgPassType::Compute,
                     .shader = "shaders/pbr/diegetic_screen.slang"};
    for (usize i = 0; i < cb_targets.size(); ++i) {
        const std::string res = "diegetic_rtt_" + std::to_string(i);
        if (auto r = graph.import_external_texture(res, cb_targets[i]); !r) return std::unexpected(r.error());
        desc.writes.push_back(res);
    }
    auto added = graph.add_pass_before(insert_before, desc, cb);
    if (!added && added.error().code == ErrorCode::NotFound) added = graph.add_pass(desc, std::move(cb));
    if (!added) return std::unexpected(added.error());
    return impl->stats.redrawn;
}

void DiegeticScreens::retain(rhi::IRhiDevice& device, std::span<const std::string> alive) {
    bool waited = false;
    for (auto it = impl_->screens.begin(); it != impl_->screens.end();) {
        if (std::ranges::find(alive, it->first) != alive.end()) {
            ++it;
            continue;
        }
        if (!waited) {
            device.wait_idle();
            waited = true;
        }
        if (it->second.tex.is_valid()) device.destroy_texture(it->second.tex);
        it = impl_->screens.erase(it);
    }
}

DiegeticScreenStats DiegeticScreens::stats() const noexcept { return impl_ ? impl_->stats : DiegeticScreenStats{}; }

void DiegeticScreens::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    if (impl_->ready || !impl_->screens.empty()) device.wait_idle();
    impl_->release(device);
    impl_->stats = {};
}

} // namespace yr::render
