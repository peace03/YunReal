#include "yunreal/editor_overlay/debug_line_batcher.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <system_error>

namespace yr::editor_overlay {

namespace {

struct alignas(16) DebugLineConstants {
    std::array<f32, 16> view_proj{};
    std::array<f32, 2> viewport_size{1280.0f, 720.0f};
    f32 line_width_px = 1.75f;
    f32 depth_bias = 0.00025f;
    u32 line_offset = 0;
    std::array<u32, 3> pad{0, 0, 0};
};
static_assert(sizeof(DebugLineConstants) == 96u, "DebugLineConstants layout mismatch.");
constexpr u64 kDebugUboSliceBytes = 256u;

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::filesystem::path find_debug_line_shader(
    const std::filesystem::path& shader_root) {
    std::error_code ec;
    if (!shader_root.empty()) {
        const auto direct = shader_root / "editor" / "debug_lines.slang";
        if (std::filesystem::is_regular_file(direct, ec) && !ec) {
            return direct.lexically_normal();
        }
        const auto flat = shader_root / "debug_lines.slang";
        if (std::filesystem::is_regular_file(flat, ec) && !ec) {
            return flat.lexically_normal();
        }
    }
    const std::filesystem::path rel = std::filesystem::path("shaders") / "editor" / "debug_lines.slang";
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / rel;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                return candidate.lexically_normal();
            }
            const auto parent = cur.parent_path();
            if (parent == cur) break;
            cur = parent;
        }
        return {};
    };
    if (auto hit = search_up(std::filesystem::current_path(ec)); !hit.empty()) {
        return hit;
    }
    return search_up(yr::source_path(__FILE__).parent_path());
}

[[nodiscard]] u64 pipeline_key(rhi::Format color_fmt, bool with_depth) noexcept {
    return (static_cast<u64>(color_fmt) << 1u) | (with_depth ? 1ull : 0ull);
}

} // namespace

Result<void> DebugLineRenderer::initialize(rhi::IRhiDevice& device,
                                           const std::filesystem::path& shader_root) {
    if (initialized_) {
        destroy(device);
    }

    const std::filesystem::path shader_path = find_debug_line_shader(shader_root);
    if (shader_path.empty()) {
        return make_error(ErrorCode::NotFound, "Could not locate shaders/editor/debug_lines.slang.");
    }

    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) {
        return std::unexpected(compiler_res.error());
    }

    const std::string shader_utf8 = path_to_utf8(shader_path);
    auto vs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "vs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!vs_comp) return std::unexpected(vs_comp.error());

    auto fs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "fs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!fs_comp) return std::unexpected(fs_comp.error());

    auto vs_res = device.create_shader({
        .stage = rhi::ShaderStage::Vertex,
        .spirv = std::move(vs_comp->bytecode),
        .entry_point = "main",
        .debug_name = "debug_lines_vs",
    });
    if (!vs_res) {
        destroy(device);
        return std::unexpected(vs_res.error());
    }
    vs_shader_ = *vs_res;

    auto fs_res = device.create_shader({
        .stage = rhi::ShaderStage::Fragment,
        .spirv = std::move(fs_comp->bytecode),
        .entry_point = "main",
        .debug_name = "debug_lines_fs",
    });
    if (!fs_res) {
        destroy(device);
        return std::unexpected(fs_res.error());
    }
    fs_shader_ = *fs_res;

    for (u32 i = 0; i < kFrameSlots; ++i) {
        auto ubo = device.create_buffer({
            .size_bytes = kDebugUboSliceBytes * 2u,
            .uniform_buffer = true,
            .debug_name = "debug_lines_ubo",
        });
        if (!ubo) {
            destroy(device);
            return std::unexpected(ubo.error());
        }
        slots_[i].ubo = *ubo;
    }

    auto cmd = device.create_command_list();
    if (!cmd) {
        destroy(device);
        return std::unexpected(cmd.error());
    }
    cmd_list_ = std::move(*cmd);

    initialized_ = true;
    return {};
}

void DebugLineRenderer::destroy(rhi::IRhiDevice& device) {
    device.wait_idle();
    cmd_list_.reset();

    for (auto& r : retired_) {
        if (r.handle.is_valid()) device.destroy_buffer(r.handle);
    }
    retired_.clear();

    for (auto& slot : slots_) {
        if (slot.line_ssbo.is_valid()) device.destroy_buffer(slot.line_ssbo);
        if (slot.ubo.is_valid()) device.destroy_buffer(slot.ubo);
        slot = FrameSlot{};
    }
    for (auto& [k, pipe] : pipelines_) {
        (void)k;
        if (pipe.is_valid()) device.destroy_pipeline(pipe);
    }
    pipelines_.clear();

    if (fs_shader_.is_valid()) {
        device.destroy_shader(fs_shader_);
        fs_shader_ = {};
    }
    if (vs_shader_.is_valid()) {
        device.destroy_shader(vs_shader_);
        vs_shader_ = {};
    }
    slot_cursor_ = 0;
    initialized_ = false;
}

void DebugLineRenderer::collect_retired(rhi::IRhiDevice& device) {
    const u64 completed = device.completed_submission_count();
    auto it = retired_.begin();
    while (it != retired_.end()) {
        if (it->retire_after_epoch <= completed) {
            if (it->handle.is_valid()) device.destroy_buffer(it->handle);
            it = retired_.erase(it);
        } else {
            ++it;
        }
    }
}

Result<rhi::PipelineHandle> DebugLineRenderer::get_or_create_pipeline(
    rhi::IRhiDevice& device,
    rhi::Format color_format,
    bool with_depth_test) {
    const u64 key = pipeline_key(color_format, with_depth_test);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) {
        return it->second;
    }

    rhi::GraphicsPipelineDesc desc{};
    desc.vertex_shader = vs_shader_;
    desc.fragment_shader = fs_shader_;
    desc.bindings = {
        {.set = 0, .binding = 0, .is_texture = false, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = false, .kind = rhi::BindingKind::StorageBufferSrv},
    };
    desc.color_formats = {color_format};
    desc.depth_format = with_depth_test ? rhi::Format::D32_FLOAT : rhi::Format::Unknown;
    desc.depth_test = with_depth_test;
    desc.depth_write = false;
    desc.depth_compare = rhi::CompareOp::GreaterOrEqual; // Reversed-Z scene depth buffer.
    desc.cull_back = false;
    desc.blend_enable = true;
    desc.blend_equation = rhi::BlendEquation::Alpha;
    desc.debug_name = with_depth_test ? "debug_lines_depth_tested" : "debug_lines_xray";

    auto pipe = device.create_graphics_pipeline(desc);
    if (!pipe) return std::unexpected(pipe.error());
    pipelines_.emplace(key, *pipe);
    return *pipe;
}

Result<void> DebugLineRenderer::ensure_line_buffer(rhi::IRhiDevice& device,
                                                   FrameSlot& slot,
                                                   u64 required_bytes) {
    if (slot.line_ssbo.is_valid() && slot.ssbo_capacity_bytes >= required_bytes) {
        return {};
    }
    if (slot.line_ssbo.is_valid()) {
        retired_.push_back(RetiredBuffer{
            .handle = slot.line_ssbo,
            .retire_after_epoch = slot.last_submit_epoch,
        });
        slot.line_ssbo = {};
        slot.ssbo_capacity_bytes = 0;
    }
    const u64 alloc_bytes = (std::max)(u64{4096}, required_bytes + required_bytes / 2u);
    auto buf = device.create_buffer({
        .size_bytes = alloc_bytes,
        .storage_buffer = true,
        .debug_name = "debug_lines_ssbo",
    });
    if (!buf) return std::unexpected(buf.error());
    slot.line_ssbo = *buf;
    slot.ssbo_capacity_bytes = alloc_bytes;
    return {};
}

Result<DebugLineRenderStats> DebugLineRenderer::render(
    rhi::IRhiDevice& device,
    rhi::TextureHandle color_target,
    rhi::Format color_format,
    rhi::TextureHandle depth_target,
    u32 width,
    u32 height,
    const std::array<f32, 16>& view_proj,
    const DebugLineBatcher& batcher,
    bool depth_test_enabled,
    f32 line_width_px) {
    DebugLineRenderStats stats{};
    if (!initialized_ || !cmd_list_ || !color_target.is_valid() || width == 0u || height == 0u) {
        return stats;
    }
    const auto depth_lines = batcher.depth_lines();
    const auto overlay_lines = batcher.overlay_lines();
    const usize total = depth_lines.size() + overlay_lines.size();
    if (total == 0u) {
        return stats;
    }

    collect_retired(device);

    const u32 slot_idx = slot_cursor_;
    slot_cursor_ = (slot_cursor_ + 1u) % kFrameSlots;
    FrameSlot& slot = slots_[slot_idx];
    if (slot.last_submit_epoch > device.completed_submission_count()) {
        device.wait_idle();
        collect_retired(device);
    }

    const u64 ssbo_bytes = static_cast<u64>(total) * sizeof(DebugLineSegment);
    if (auto r = ensure_line_buffer(device, slot, ssbo_bytes); !r) {
        return std::unexpected(r.error());
    }

    std::vector<u8> packed(static_cast<usize>(ssbo_bytes));
    usize offset = 0;
    if (!depth_lines.empty()) {
        const usize bytes = depth_lines.size() * sizeof(DebugLineSegment);
        std::memcpy(packed.data(), depth_lines.data(), bytes);
        offset += bytes;
    }
    if (!overlay_lines.empty()) {
        const usize bytes = overlay_lines.size() * sizeof(DebugLineSegment);
        std::memcpy(packed.data() + offset, overlay_lines.data(), bytes);
    }
    if (auto r = device.upload_buffer(slot.line_ssbo, packed); !r) {
        return std::unexpected(r.error());
    }

    const bool can_depth_test = depth_test_enabled && depth_target.is_valid();
    const u32 xray_first = can_depth_test ? static_cast<u32>(depth_lines.size()) : 0u;
    const u32 xray_count = can_depth_test ? static_cast<u32>(overlay_lines.size())
                                          : static_cast<u32>(total);

    DebugLineConstants ubo_depth{};
    ubo_depth.view_proj = view_proj;
    ubo_depth.viewport_size = {static_cast<f32>(width), static_cast<f32>(height)};
    ubo_depth.line_width_px = std::clamp(line_width_px, 1.0f, 8.0f);
    ubo_depth.depth_bias = 0.0003f;
    ubo_depth.line_offset = 0u;

    DebugLineConstants ubo_overlay = ubo_depth;
    ubo_overlay.line_offset = xray_first;
    ubo_overlay.line_width_px = std::clamp(line_width_px + (can_depth_test ? 0.75f : 0.0f), 1.0f, 8.0f);

    std::array<u8, kDebugUboSliceBytes * 2u> ubo_bytes{};
    std::memcpy(ubo_bytes.data(), &ubo_depth, sizeof(ubo_depth));
    std::memcpy(ubo_bytes.data() + kDebugUboSliceBytes, &ubo_overlay, sizeof(ubo_overlay));
    if (auto r = device.upload_buffer(slot.ubo, ubo_bytes); !r) {
        return std::unexpected(r.error());
    }

    rhi::IRhiCommandList& cmd = *cmd_list_;
    cmd.begin();

    // Pass 1: Depth-tested scene lines (when enabled and scene depth target is provided).
    if (!depth_lines.empty() && can_depth_test) {
        auto pipe = get_or_create_pipeline(device, color_format, true);
        if (!pipe) return std::unexpected(pipe.error());
        cmd.begin_render_pass({
            .color_targets = {color_target},
            .clear_colors = {{.rgba = {0, 0, 0, 0}, .should_clear = false}},
            .depth_target = depth_target,
            .clear_depth = false,
            .width = width,
            .height = height,
            .debug_name = "DebugLinesDepthTested",
        });
        cmd.set_pipeline(*pipe);
        cmd.set_uniform_buffer(0, 0, slot.ubo, 0, kDebugUboSliceBytes);
        cmd.set_storage_buffer(0, 1, slot.line_ssbo, 0, ssbo_bytes);
        cmd.draw({
            .vertex_count = 6u,
            .instance_count = static_cast<u32>(depth_lines.size()),
            .first_vertex = 0u,
            .first_instance = 0u,
        });
        cmd.end_render_pass();
        stats.depth_tested_segments = static_cast<u32>(depth_lines.size());
        stats.used_hardware_depth = true;
        ++stats.draw_calls;
    }

    // Pass 2: X-ray lines (all depth_lines when depth_test is OFF, plus always-on-top overlay_lines).
    if (xray_count > 0u) {
        auto pipe = get_or_create_pipeline(device, color_format, false);
        if (!pipe) return std::unexpected(pipe.error());
        cmd.begin_render_pass({
            .color_targets = {color_target},
            .clear_colors = {{.rgba = {0, 0, 0, 0}, .should_clear = false}},
            .width = width,
            .height = height,
            .debug_name = "DebugLinesOverlay",
        });
        cmd.set_pipeline(*pipe);
        cmd.set_uniform_buffer(0, 0, slot.ubo, kDebugUboSliceBytes, kDebugUboSliceBytes);
        cmd.set_storage_buffer(0, 1, slot.line_ssbo, 0, ssbo_bytes);
        cmd.draw({
            .vertex_count = 6u,
            .instance_count = xray_count,
            .first_vertex = 0u,
            .first_instance = 0u,
        });
        cmd.end_render_pass();
        stats.overlay_segments = xray_count;
        ++stats.draw_calls;
    }

    cmd.end();
    if (auto sub = device.submit(cmd); !sub) {
        return std::unexpected(sub.error());
    }
    slot.last_submit_epoch = device.completed_submission_count();
    return stats;
}

} // namespace yr::editor_overlay
