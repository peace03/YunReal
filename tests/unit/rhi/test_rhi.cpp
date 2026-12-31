#include <catch2/catch_test_macros.hpp>

#include "yunreal/platform/file_watch.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "rhi_phase3_spirv.hpp"
#include "test_temp.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

// SPIR-V bytecode generated from:
// layout(location = 0) in vec4 inPos;
// layout(location = 1) in vec4 inColor;
// layout(location = 0) out vec4 outColor;
// void main() { gl_Position = inPos; outColor = inColor; }
const uint32_t kVertexShaderSpirv[] = {
    0x07230203, 0x00010000, 0x000d000b, 0x00000018,
    0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e,
    0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0009000f, 0x00000000, 0x00000004, 0x6e69616d,
    0x00000000, 0x0000000d, 0x00000011, 0x00000015,
    0x00000016, 0x00030003, 0x00000002, 0x000001c2,
    0x000a0004, 0x475f4c47, 0x4c474f4f, 0x70635f45,
    0x74735f70, 0x5f656c79, 0x656e696c, 0x7269645f,
    0x69746365, 0x00006576, 0x00080004, 0x475f4c47,
    0x4c474f4f, 0x6e695f45, 0x64756c63, 0x69645f65,
    0x74636572, 0x00657669, 0x00040005, 0x00000004,
    0x6e69616d, 0x00000000, 0x00060005, 0x0000000b,
    0x505f6c67, 0x65567265, 0x78657472, 0x00000000,
    0x00060006, 0x0000000b, 0x00000000, 0x505f6c67,
    0x7469736f, 0x006e6f69, 0x00070006, 0x0000000b,
    0x00000001, 0x505f6c67, 0x746e696f, 0x657a6953,
    0x00000000, 0x00070006, 0x0000000b, 0x00000002,
    0x435f6c67, 0x4470696c, 0x61747369, 0x0065636e,
    0x00070006, 0x0000000b, 0x00000003, 0x435f6c67,
    0x446c6c75, 0x61747369, 0x0065636e, 0x00030005,
    0x0000000d, 0x00000000, 0x00040005, 0x00000011,
    0x6f506e69, 0x00000073, 0x00050005, 0x00000015,
    0x4374756f, 0x726f6c6f, 0x00000000, 0x00040005,
    0x00000016, 0x6f436e69, 0x00726f6c, 0x00030047,
    0x0000000b, 0x00000002, 0x00050048, 0x0000000b,
    0x00000000, 0x0000000b, 0x00000000, 0x00050048,
    0x0000000b, 0x00000001, 0x0000000b, 0x00000001,
    0x00050048, 0x0000000b, 0x00000002, 0x0000000b,
    0x00000003, 0x00050048, 0x0000000b, 0x00000003,
    0x0000000b, 0x00000004, 0x00040047, 0x00000011,
    0x0000001e, 0x00000000, 0x00040047, 0x00000015,
    0x0000001e, 0x00000000, 0x00040047, 0x00000016,
    0x0000001e, 0x00000001, 0x00020013, 0x00000002,
    0x00030021, 0x00000003, 0x00000002, 0x00030016,
    0x00000006, 0x00000020, 0x00040017, 0x00000007,
    0x00000006, 0x00000004, 0x00040015, 0x00000008,
    0x00000020, 0x00000000, 0x0004002b, 0x00000008,
    0x00000009, 0x00000001, 0x0004001c, 0x0000000a,
    0x00000006, 0x00000009, 0x0006001e, 0x0000000b,
    0x00000007, 0x00000006, 0x0000000a, 0x0000000a,
    0x00040020, 0x0000000c, 0x00000003, 0x0000000b,
    0x0004003b, 0x0000000c, 0x0000000d, 0x00000003,
    0x00040015, 0x0000000e, 0x00000020, 0x00000001,
    0x0004002b, 0x0000000e, 0x0000000f, 0x00000000,
    0x00040020, 0x00000010, 0x00000001, 0x00000007,
    0x0004003b, 0x00000010, 0x00000011, 0x00000001,
    0x00040020, 0x00000013, 0x00000003, 0x00000007,
    0x0004003b, 0x00000013, 0x00000015, 0x00000003,
    0x0004003b, 0x00000010, 0x00000016, 0x00000001,
    0x00050036, 0x00000002, 0x00000004, 0x00000000,
    0x00000003, 0x000200f8, 0x00000005, 0x0004003d,
    0x00000007, 0x00000012, 0x00000011, 0x00050041,
    0x00000013, 0x00000014, 0x0000000d, 0x0000000f,
    0x0003003e, 0x00000014, 0x00000012, 0x0004003d,
    0x00000007, 0x00000017, 0x00000016, 0x0003003e,
    0x00000015, 0x00000017, 0x000100fd, 0x00010038,
};

// SPIR-V bytecode generated from:
// layout(location = 0) in vec4 inColor;
// layout(location = 0) out vec4 fragColor;
// void main() { fragColor = inColor; }
const uint32_t kFragmentShaderSpirv[] = {
    0x07230203, 0x00010000, 0x000d000b, 0x0000000d,
    0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e,
    0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000004, 0x00000004, 0x6e69616d,
    0x00000000, 0x00000009, 0x0000000b, 0x00030010,
    0x00000004, 0x00000007, 0x00030003, 0x00000002,
    0x000001c2, 0x000a0004, 0x475f4c47, 0x4c474f4f,
    0x70635f45, 0x74735f70, 0x5f656c79, 0x656e696c,
    0x7269645f, 0x69746365, 0x00006576, 0x00080004,
    0x475f4c47, 0x4c474f4f, 0x6e695f45, 0x64756c63,
    0x69645f65, 0x74636572, 0x00657669, 0x00040005,
    0x00000004, 0x6e69616d, 0x00000000, 0x00050005,
    0x00000009, 0x67617266, 0x6f6c6f43, 0x00000072,
    0x00040005, 0x0000000b, 0x6f436e69, 0x00726f6c,
    0x00040047, 0x00000009, 0x0000001e, 0x00000000,
    0x00040047, 0x0000000b, 0x0000001e, 0x00000000,
    0x00020013, 0x00000002, 0x00030021, 0x00000003,
    0x00000002, 0x00030016, 0x00000006, 0x00000020,
    0x00040017, 0x00000007, 0x00000006, 0x00000004,
    0x00040020, 0x00000008, 0x00000003, 0x00000007,
    0x0004003b, 0x00000008, 0x00000009, 0x00000003,
    0x00040020, 0x0000000a, 0x00000001, 0x00000007,
    0x0004003b, 0x0000000a, 0x0000000b, 0x00000001,
    0x00050036, 0x00000002, 0x00000004, 0x00000000,
    0x00000003, 0x000200f8, 0x00000005, 0x0004003d,
    0x00000007, 0x0000000c, 0x0000000b, 0x0003003e,
    0x00000009, 0x0000000c, 0x000100fd, 0x00010038,
};

struct TestVertex {
    float pos[4];
    float color[4];
};

} // namespace

TEST_CASE("FileWatcher detects real filesystem modifications", "[platform][filewatch]") {
    const auto temp_dir = yr::test::unique_temp_dir("yr_filewatcher_unit_test");
    const auto test_file = temp_dir / "yunreal_filewatcher_unit_test.txt";

    // Create initial test file
    {
        std::ofstream ofs(test_file);
        ofs << "Initial state\n";
    }

    yr::platform::FileWatcher watcher;
    watcher.watch(test_file.string());
    REQUIRE(watcher.tracked_count() == 1);

    // Initial poll should have no changes
    auto initial_changes = watcher.poll_changes();
    REQUIRE(initial_changes.empty());

    // Sleep briefly to ensure filesystem last_write_time tick changes
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Modify the file
    {
        std::ofstream ofs(test_file, std::ios::app);
        ofs << "Appended modification\n";
    }

    auto modified_changes = watcher.poll_changes();
    REQUIRE_FALSE(modified_changes.empty());
    REQUIRE(modified_changes[0] == test_file.string());

    // Next poll without changes should be empty
    auto second_poll = watcher.poll_changes();
    REQUIRE(second_poll.empty());

    watcher.unwatch(test_file.string());
    REQUIRE(watcher.tracked_count() == 0);

    std::error_code ec;
    std::filesystem::remove(test_file, ec);
}

TEST_CASE("RHI Device creation and hardware capabilities query", "[rhi][device]") {
    yr::rhi::RhiDeviceDesc desc;
    desc.headless = true;
    desc.enable_validation = true;
    desc.enable_gpu_timestamps = true;

    auto result = yr::rhi::create_rhi_device(desc);
    REQUIRE(result.has_value());

    auto device = std::move(result.value());
    REQUIRE(device != nullptr);

    const auto& caps = device->capabilities();
    REQUIRE_FALSE(caps.adapter_name.empty());
    REQUIRE(caps.dedicated_vram_bytes > 0);
    REQUIRE(caps.backend == yr::rhi::BackendKind::Vulkan);
    REQUIRE(caps.bindless_supported == true);

    REQUIRE(device->validation_error_count() == 0);
    // validation_errors == 0 proves something only with the Khronos layer really loaded. Runs that
    // must prove it set YR_REQUIRE_VALIDATION_LAYER=1 (scripts/vulkan_env.ps1 does when it finds
    // the SDK layer), so a layer that silently drops out fails here instead of passing everything.
    const char* require = std::getenv("YR_REQUIRE_VALIDATION_LAYER");
    if (require != nullptr && std::string_view(require) == "1") {
        REQUIRE(device->validation_layer_active());
    }
}

TEST_CASE("RHI device without validation reports no validation layer", "[rhi][device][validation]") {
    auto device = yr::rhi::create_rhi_device({.backend = yr::rhi::BackendKind::Vulkan, .headless = true,
                                              .enable_validation = false});
    REQUIRE(device.has_value());
    CHECK_FALSE((*device)->validation_layer_active());
}

TEST_CASE("RHI Offscreen indexed triangle draw, readback and GPU profiling", "[rhi][rendering]") {
    yr::rhi::RhiDeviceDesc desc;
    desc.headless = true;
    desc.enable_validation = true;
    desc.enable_gpu_timestamps = true;

    auto dev_ret = yr::rhi::create_rhi_device(desc);
    REQUIRE(dev_ret.has_value());
    auto device = std::move(dev_ret.value());

    constexpr yr::u32 kWidth = 64;
    constexpr yr::u32 kHeight = 64;

    // 1. Create 64x64 RGBA8_UNORM render target
    yr::rhi::TextureDesc rt_desc;
    rt_desc.width = kWidth;
    rt_desc.height = kHeight;
    rt_desc.format = yr::rhi::Format::RGBA8_UNORM;
    rt_desc.render_target = true;
    rt_desc.debug_name = "TestRenderTarget";

    auto tex_ret = device->create_texture(rt_desc);
    REQUIRE(tex_ret.has_value());
    yr::rhi::TextureHandle rt_texture = tex_ret.value();

    // 2. Create Shaders
    yr::rhi::ShaderDesc vs_desc;
    vs_desc.stage = yr::rhi::ShaderStage::Vertex;
    const auto* vs_bytes = reinterpret_cast<const yr::u8*>(kVertexShaderSpirv);
    vs_desc.spirv.assign(vs_bytes, vs_bytes + sizeof(kVertexShaderSpirv));
    vs_desc.entry_point = "main";
    vs_desc.debug_name = "TestVS";

    auto vs_ret = device->create_shader(vs_desc);
    REQUIRE(vs_ret.has_value());
    yr::rhi::ShaderHandle vs_shader = vs_ret.value();

    yr::rhi::ShaderDesc fs_desc;
    fs_desc.stage = yr::rhi::ShaderStage::Fragment;
    const auto* fs_bytes = reinterpret_cast<const yr::u8*>(kFragmentShaderSpirv);
    fs_desc.spirv.assign(fs_bytes, fs_bytes + sizeof(kFragmentShaderSpirv));
    fs_desc.entry_point = "main";
    fs_desc.debug_name = "TestFS";

    auto fs_ret = device->create_shader(fs_desc);
    REQUIRE(fs_ret.has_value());
    yr::rhi::ShaderHandle fs_shader = fs_ret.value();

    // 3. Create Graphics Pipeline
    yr::rhi::GraphicsPipelineDesc pipe_desc;
    pipe_desc.vertex_shader = vs_shader;
    pipe_desc.fragment_shader = fs_shader;
    pipe_desc.vertex_stride_bytes = sizeof(TestVertex);
    pipe_desc.color_formats = {yr::rhi::Format::RGBA8_UNORM};
    pipe_desc.cull_back = false;
    pipe_desc.depth_test = false;
    pipe_desc.depth_write = false;
    pipe_desc.debug_name = "TestPipeline";

    pipe_desc.vertex_attributes = {
        yr::rhi::VertexAttribute{
            .semantic_name = "inPos",
            .format = yr::rhi::Format::RGBA32_FLOAT,
            .offset_bytes = offsetof(TestVertex, pos),
            .buffer_slot = 0,
        },
        yr::rhi::VertexAttribute{
            .semantic_name = "inColor",
            .format = yr::rhi::Format::RGBA32_FLOAT,
            .offset_bytes = offsetof(TestVertex, color),
            .buffer_slot = 0,
        },
    };

    auto pipe_ret = device->create_graphics_pipeline(pipe_desc);
    REQUIRE(pipe_ret.has_value());
    yr::rhi::PipelineHandle pipeline = pipe_ret.value();

    // 4. Create Vertex & Index Buffers
    // Red triangle covering center of the screen
    const TestVertex vertices[] = {
        {{-0.8f, -0.8f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, // Red
        {{ 0.8f, -0.8f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        {{ 0.0f,  0.8f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
    };
    const yr::u32 indices[] = {0, 1, 2};

    yr::rhi::BufferDesc vb_desc;
    vb_desc.size_bytes = sizeof(vertices);
    vb_desc.vertex_buffer = true;
    vb_desc.debug_name = "TestVB";

    auto vb_ret = device->create_buffer(vb_desc);
    REQUIRE(vb_ret.has_value());
    yr::rhi::BufferHandle vb = vb_ret.value();
    auto upload_vb_ret = device->upload_buffer(
        vb, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(vertices), sizeof(vertices)));
    REQUIRE(upload_vb_ret.has_value());

    yr::rhi::BufferDesc ib_desc;
    ib_desc.size_bytes = sizeof(indices);
    ib_desc.index_buffer = true;
    ib_desc.debug_name = "TestIB";

    auto ib_ret = device->create_buffer(ib_desc);
    REQUIRE(ib_ret.has_value());
    yr::rhi::BufferHandle ib = ib_ret.value();
    auto upload_ib_ret = device->upload_buffer(
        ib, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(indices), sizeof(indices)));
    REQUIRE(upload_ib_ret.has_value());

    // 5. Record render commands
    auto cmd_ret = device->create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = *cmd_ret.value();

    cmd.begin();

    // Render pass with clear color = Blue (0, 0, 1, 1)
    yr::rhi::RenderPassDesc pass_desc;
    pass_desc.color_targets = {rt_texture};
    pass_desc.clear_colors = {yr::rhi::ClearColor{.rgba = {0.0f, 0.0f, 1.0f, 1.0f}, .should_clear = true}};
    pass_desc.width = kWidth;
    pass_desc.height = kHeight;
    pass_desc.debug_name = "TrianglePass";

    cmd.begin_render_pass(pass_desc);
    cmd.set_pipeline(pipeline);
    cmd.set_vertex_buffer(0, vb, 0);
    cmd.set_index_buffer(ib, 0, true);
    cmd.draw_indexed(yr::rhi::DrawIndexedDesc{
        .index_count = 3,
        .instance_count = 1,
        .first_index = 0,
        .vertex_offset = 0,
        .first_instance = 0,
    });
    cmd.end_render_pass();
    cmd.end();

    // 6. Submit and wait for idle
    auto submit_ret = device->submit(cmd);
    REQUIRE(submit_ret.has_value());
    device->wait_idle();

    // 7. Read back texture
    auto readback_ret = device->readback_texture(rt_texture);
    REQUIRE(readback_ret.has_value());
    const std::vector<yr::u8>& pixels = readback_ret.value();
    REQUIRE(pixels.size() == kWidth * kHeight * 4);

    // Center pixel (32, 32) should match drawn red triangle (R=255, G=0, B=0, A=255)
    constexpr size_t center_x = 32;
    constexpr size_t center_y = 32;
    const size_t center_offset = (center_y * kWidth + center_x) * 4;
    const yr::u8 center_r = pixels[center_offset + 0];
    const yr::u8 center_g = pixels[center_offset + 1];
    const yr::u8 center_b = pixels[center_offset + 2];
    const yr::u8 center_a = pixels[center_offset + 3];

    REQUIRE(center_r == 255);
    REQUIRE(center_g == 0);
    REQUIRE(center_b == 0);
    REQUIRE(center_a == 255);

    // Corner pixel (0, 0) should match clear blue color (R=0, G=0, B=255, A=255)
    constexpr size_t corner_x = 0;
    constexpr size_t corner_y = 0;
    const size_t corner_offset = (corner_y * kWidth + corner_x) * 4;
    const yr::u8 corner_r = pixels[corner_offset + 0];
    const yr::u8 corner_g = pixels[corner_offset + 1];
    const yr::u8 corner_b = pixels[corner_offset + 2];
    const yr::u8 corner_a = pixels[corner_offset + 3];

    REQUIRE(corner_r == 0);
    REQUIRE(corner_g == 0);
    REQUIRE(corner_b == 255);
    REQUIRE(corner_a == 255);

    // 8. Verify GPU pass timings recorded
    const auto timings = device->last_pass_timings();
    REQUIRE_FALSE(timings.empty());
    REQUIRE(timings[0].pass_name == "TrianglePass");
    REQUIRE(timings[0].draw_calls == 1);
    REQUIRE(timings[0].triangles == 1);
    REQUIRE(timings[0].gpu_time_ms >= 0.0);

    // 9. Mandatory merge gate: ZERO validation errors!
    REQUIRE(device->validation_error_count() == 0);
}

TEST_CASE("FileWatcher deletion and recreation transitions", "[platform][filewatch][regression]") {
    const auto temp_file = yr::test::unique_temp_path("yunreal_filewatch_recreate.txt");
    {
        std::ofstream ofs(temp_file);
        ofs << "v1\n";
    }

    yr::platform::FileWatcher watcher;
    watcher.watch(temp_file.string());
    REQUIRE(watcher.poll_changes().empty());

    std::error_code ec;
    std::filesystem::remove(temp_file, ec);
    REQUIRE_FALSE(std::filesystem::exists(temp_file, ec));
    REQUIRE(watcher.poll_changes().empty());

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    {
        std::ofstream ofs(temp_file);
        ofs << "v2\n";
    }
    const auto changes = watcher.poll_changes();
    REQUIRE(changes.size() == 1);
    REQUIRE(changes[0] == temp_file.string());

    std::filesystem::remove(temp_file, ec);
}

TEST_CASE("RHI texture initialState, odd buffer upload, command validation, and multi-frame GC",
          "[rhi][regression]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_ret.has_value());
    auto device = std::move(dev_ret.value());

    SECTION("Sampled non-RT texture upload and readback preserves pixels with zero validation errors") {
        constexpr yr::u32 w = 8;
        constexpr yr::u32 h = 8;
        auto tex_ret = device->create_texture({
            .width = w,
            .height = h,
            .format = yr::rhi::Format::RGBA8_UNORM,
            .render_target = false,
            .debug_name = "SampledUploadTest",
        });
        REQUIRE(tex_ret.has_value());

        std::vector<yr::u8> src_pixels(w * h * 4);
        for (size_t i = 0; i < src_pixels.size(); ++i) {
            src_pixels[i] = static_cast<yr::u8>((i * 29 + 7) % 256);
        }

        REQUIRE(device->upload_texture(*tex_ret, src_pixels).has_value());
        auto rb = device->readback_texture(*tex_ret);
        REQUIRE(rb.has_value());
        REQUIRE(*rb == src_pixels);
        device->destroy_texture(*tex_ret);
        REQUIRE(device->validation_error_count() == 0);
    }

    SECTION("R32_FLOAT Texture2DArray slice uploads target their own slice") {
        constexpr yr::u32 w = 5; // odd width: tight rows are not 256-byte aligned
        constexpr yr::u32 h = 3;
        constexpr yr::u32 slices = 4;
        auto tex_ret = device->create_texture({
            .width = w,
            .height = h,
            .format = yr::rhi::Format::R32_FLOAT,
            .debug_name = "HeightSliceArray",
            .array_size = slices,
        });
        REQUIRE(tex_ret.has_value());
        auto slice_bytes = [&](yr::u32 slice) {
            std::vector<float> v(w * h);
            for (yr::u32 i = 0; i < v.size(); ++i) {
                v[i] = static_cast<float>(slice) * 1000.0f + static_cast<float>(i) * 0.25f - 3.5f;
            }
            std::vector<yr::u8> bytes(v.size() * sizeof(float));
            std::memcpy(bytes.data(), v.data(), bytes.size());
            return bytes;
        };
        const auto slice0 = slice_bytes(0);
        REQUIRE(device->upload_texture_slice(*tex_ret, slice0, 0, 0).has_value());
        // Later uploads to the other slices must leave slice 0 untouched.
        for (yr::u32 s = 1; s < slices; ++s) {
            REQUIRE(device->upload_texture_slice(*tex_ret, slice_bytes(s), 0, s).has_value());
        }
        auto rb = device->readback_texture(*tex_ret); // reads slice 0
        REQUIRE(rb.has_value());
        REQUIRE(*rb == slice0);

        const auto bad_slice = device->upload_texture_slice(*tex_ret, slice0, 0, slices);
        REQUIRE_FALSE(bad_slice.has_value());
        REQUIRE(bad_slice.error().code == yr::ErrorCode::InvalidArgument);
        const auto bad_mip = device->upload_texture_slice(*tex_ret, slice0, 1, 0);
        REQUIRE_FALSE(bad_mip.has_value());
        const auto short_payload =
            device->upload_texture_slice(*tex_ret, std::span<const yr::u8>(slice0).first(8), 0, 1);
        REQUIRE_FALSE(short_payload.has_value());
        device->destroy_texture(*tex_ret);
        REQUIRE(device->validation_error_count() == 0);
    }

    SECTION("copy_buffer into a ring of staging buffers reads back without waiting") {
        constexpr yr::u64 kBytes = 1024;
        constexpr yr::u32 kFrames = 7;
        constexpr yr::u32 kRing = 3;
        auto src = device->create_buffer({.size_bytes = kBytes * kFrames, .storage_buffer = true,
                                          .debug_name = "ReadbackSrc"});
        REQUIRE(src.has_value());
        std::array<yr::rhi::BufferHandle, kRing> ring{};
        for (auto& r : ring) {
            auto b = device->create_buffer({.size_bytes = kBytes + 32, .cpu_readable = true,
                                            .debug_name = "ReadbackRing"});
            REQUIRE(b.has_value());
            r = *b;
        }
        auto pattern = [&](yr::u32 frame) {
            std::vector<yr::u8> v(kBytes);
            for (std::size_t i = 0; i < v.size(); ++i) {
                v[i] = static_cast<yr::u8>((i * 13u + frame * 71u + 5u) % 251u);
            }
            return v;
        };
        std::vector<yr::u8> out(kBytes + 32);
        // Never copied: not ready (and no wait). Non-readable buffers are rejected.
        auto fresh = device->read_buffer(ring[0], out);
        REQUIRE(fresh.has_value());
        CHECK_FALSE(*fresh);
        CHECK_FALSE(device->read_buffer(*src, out).has_value());

        auto cmd = device->create_command_list();
        REQUIRE(cmd.has_value());
        std::array<yr::u32, kRing> slot_frame{};
        yr::u32 ready_reads = 0;
        for (yr::u32 f = 0; f < kFrames; ++f) {
            // Each frame writes its own source range, so in-flight copies never see newer data.
            REQUIRE(device->upload_buffer(*src, pattern(f), kBytes * f).has_value());
            const yr::u32 slot = f % kRing;
            if (f >= kRing) {
                // The slot about to be reused holds frame f - kRing once its copy completed.
                auto ready = device->read_buffer(ring[slot], out);
                REQUIRE(ready.has_value());
                if (*ready) {
                    ++ready_reads;
                    CHECK(std::equal(out.begin() + 32, out.end(), pattern(slot_frame[slot]).begin()));
                }
            }
            (*cmd)->begin();
            (*cmd)->copy_buffer(*src, ring[slot], kBytes, kBytes * f, 32);
            (*cmd)->end();
            REQUIRE(device->submit_async(**cmd).has_value());
            slot_frame[slot] = f;
            device->wait_for_submission(device->last_submission_id() > 1 ? device->last_submission_id() - 1 : 0);
        }
        device->wait_for_submission(device->last_submission_id());
        for (yr::u32 s = 0; s < kRing; ++s) {
            auto ready = device->read_buffer(ring[s], out);
            REQUIRE(ready.has_value());
            REQUIRE(*ready);
            CHECK(std::equal(out.begin() + 32, out.end(), pattern(slot_frame[s]).begin()));
        }
        INFO("ring slots ready before reuse: " << ready_reads);
        CHECK(ready_reads > 0u); // pacing to one frame in flight leaves 3-frame-old slots done

        // Out-of-range copies fail at submit.
        (*cmd)->begin();
        (*cmd)->copy_buffer(*src, ring[0], kBytes * 2);
        (*cmd)->end();
        CHECK_FALSE(device->submit(**cmd).has_value());
        // Overlapping ranges inside one buffer are rejected (vkCmdCopyBuffer forbids them).
        for (const auto [from, to] : {std::pair<yr::u64, yr::u64>{0, 512}, {512, 0}, {256, 256}}) {
            (*cmd)->begin();
            (*cmd)->copy_buffer(*src, *src, kBytes, from, to);
            (*cmd)->end();
            const auto overlap = device->submit(**cmd);
            REQUIRE_FALSE(overlap.has_value());
            CHECK(overlap.error().code == yr::ErrorCode::InvalidArgument);
        }
        device->wait_idle();
        for (auto r : ring) device->destroy_buffer(r);
        device->destroy_buffer(*src);
        REQUIRE(device->validation_error_count() == 0);
    }

    SECTION("Depth texture readback is rejected cleanly") {
        auto depth_ret = device->create_texture({
            .width = 16,
            .height = 16,
            .format = yr::rhi::Format::D32_FLOAT,
            .render_target = true,
            .debug_name = "DepthRejectTest",
        });
        REQUIRE(depth_ret.has_value());
        auto rb = device->readback_texture(*depth_ret);
        REQUIRE_FALSE(rb.has_value());
        REQUIRE(rb.error().code == yr::ErrorCode::InvalidArgument);
        device->destroy_texture(*depth_ret);
        REQUIRE(device->validation_error_count() == 0);
    }

    SECTION("Odd-byte small buffer upload succeeds and out-of-bounds upload is rejected") {
        auto buf_ret = device->create_buffer({
            .size_bytes = 5,
            .storage_buffer = true,
            .debug_name = "OddSmallBuffer",
        });
        REQUIRE(buf_ret.has_value());

        const std::vector<yr::u8> five_bytes{1, 2, 3, 4, 5};
        REQUIRE(device->upload_buffer(*buf_ret, five_bytes, 0).has_value());

        const std::vector<yr::u8> six_bytes{1, 2, 3, 4, 5, 6};
        auto oob = device->upload_buffer(*buf_ret, six_bytes, 0);
        REQUIRE_FALSE(oob.has_value());
        REQUIRE(oob.error().code == yr::ErrorCode::InvalidArgument);

        device->destroy_buffer(*buf_ret);
        REQUIRE(device->validation_error_count() == 0);
    }

    SECTION("Command list validation errors propagate on submit without validation errors") {
        auto ubo_ret = device->create_buffer({
            .size_bytes = 512,
            .uniform_buffer = true,
            .debug_name = "AlignTestUBO",
        });
        REQUIRE(ubo_ret.has_value());

        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = *cmd_ret.value();

        cmd.begin();
        cmd.set_uniform_buffer(0, 0, *ubo_ret, 16, 64);
        cmd.end();
        auto sub = device->submit(cmd);
        REQUIRE_FALSE(sub.has_value());
        REQUIRE(sub.error().code == yr::ErrorCode::InvalidArgument);

        // Also record an unsubmitted command list and drop it without leak
        {
            auto dropped_ret = device->create_command_list();
            REQUIRE(dropped_ret.has_value());
            dropped_ret.value()->begin();
            dropped_ret.value()->set_uniform_buffer(0, 0, *ubo_ret, 0, 256);
            dropped_ret.value()->end();
        }

        device->destroy_buffer(*ubo_ret);
        REQUIRE(device->validation_error_count() == 0);
    }

    SECTION("Multi-frame create render submit destroy loop runs clean GC") {
        auto vs_ret = device->create_shader({
            .stage = yr::rhi::ShaderStage::Vertex,
            .spirv = std::vector<yr::u8>(
                reinterpret_cast<const yr::u8*>(kVertexShaderSpirv),
                reinterpret_cast<const yr::u8*>(kVertexShaderSpirv) + sizeof(kVertexShaderSpirv)),
            .entry_point = "main",
        });
        auto fs_ret = device->create_shader({
            .stage = yr::rhi::ShaderStage::Fragment,
            .spirv = std::vector<yr::u8>(
                reinterpret_cast<const yr::u8*>(kFragmentShaderSpirv),
                reinterpret_cast<const yr::u8*>(kFragmentShaderSpirv) + sizeof(kFragmentShaderSpirv)),
            .entry_point = "main",
        });
        REQUIRE(vs_ret.has_value());
        REQUIRE(fs_ret.has_value());

        auto pipe_ret = device->create_graphics_pipeline({
            .vertex_shader = *vs_ret,
            .fragment_shader = *fs_ret,
            .vertex_attributes = {
                {.semantic_name = "inPos",
                 .format = yr::rhi::Format::RGBA32_FLOAT,
                 .offset_bytes = offsetof(TestVertex, pos)},
                {.semantic_name = "inColor",
                 .format = yr::rhi::Format::RGBA32_FLOAT,
                 .offset_bytes = offsetof(TestVertex, color)},
            },
            .vertex_stride_bytes = sizeof(TestVertex),
            .color_formats = {yr::rhi::Format::RGBA8_UNORM},
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
        });
        REQUIRE(pipe_ret.has_value());

        const TestVertex verts[] = {
            {{-0.5f, -0.5f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
            {{0.5f, -0.5f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
            {{0.0f, 0.5f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
        };
        const yr::u32 inds[] = {0, 1, 2};

        for (int frame = 0; frame < 8; ++frame) {
            auto rt = device->create_texture({
                .width = 32,
                .height = 32,
                .format = yr::rhi::Format::RGBA8_UNORM,
                .render_target = true,
            });
            auto vb = device->create_buffer({.size_bytes = sizeof(verts), .vertex_buffer = true});
            auto ib = device->create_buffer({.size_bytes = sizeof(inds), .index_buffer = true});
            REQUIRE(rt.has_value());
            REQUIRE(vb.has_value());
            REQUIRE(ib.has_value());
            REQUIRE(device->upload_buffer(
                        *vb, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(verts), sizeof(verts)))
                        .has_value());
            REQUIRE(device->upload_buffer(
                        *ib, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(inds), sizeof(inds)))
                        .has_value());

            auto cmd_ret = device->create_command_list();
            REQUIRE(cmd_ret.has_value());
            auto& cmd = *cmd_ret.value();
            cmd.begin();
            cmd.begin_render_pass({
                .color_targets = {*rt},
                .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true}},
                .width = 32,
                .height = 32,
                .debug_name = "LoopPass",
            });
            cmd.set_pipeline(*pipe_ret);
            cmd.set_vertex_buffer(0, *vb, 0);
            cmd.set_index_buffer(*ib, 0, true);
            cmd.draw_indexed({.index_count = 3});
            cmd.end_render_pass();
            cmd.end();
            REQUIRE(device->submit(cmd).has_value());

            device->destroy_buffer(*ib);
            device->destroy_buffer(*vb);
            device->destroy_texture(*rt);
        }

        device->wait_idle();
        device->destroy_pipeline(*pipe_ret);
        device->destroy_shader(*fs_ret);
        device->destroy_shader(*vs_ret);
        REQUIRE(device->validation_error_count() == 0);
    }
}

TEST_CASE("RHI Phase 2 compute dispatch UAV, sampler, 2DArray/3D textures, copy_texture, and non-indexed draw",
          "[rhi][phase2]") {
    static constexpr yr::u32 kComputeFillSpirv[] = {
        0x07230203, 0x00010500, 0x00280000, 0x00000019, 0x00000000, 0x00020011, 0x00000037, 0x00020011,
        0x00000038, 0x00020011, 0x00000001, 0x0003000E, 0x00000000, 0x00000001, 0x0007000F, 0x00000005,
        0x00000002, 0x6E69616D, 0x00000000, 0x00000010, 0x00000009, 0x00060010, 0x00000002, 0x00000011,
        0x00000008, 0x00000008, 0x00000001, 0x00030003, 0x0000000B, 0x00000001, 0x00040005, 0x00000010,
        0x74754F67, 0x00000000, 0x00040005, 0x00000002, 0x6E69616D, 0x00000000, 0x00040047, 0x00000009,
        0x0000000B, 0x0000001C, 0x00040047, 0x00000010, 0x00000021, 0x00000000, 0x00040047, 0x00000010,
        0x00000022, 0x00000000, 0x00020013, 0x00000001, 0x00030021, 0x00000003, 0x00000001, 0x00040015,
        0x00000005, 0x00000020, 0x00000000, 0x00040017, 0x00000006, 0x00000005, 0x00000003, 0x00040020,
        0x00000008, 0x00000001, 0x00000006, 0x00040017, 0x0000000A, 0x00000005, 0x00000002, 0x00030016,
        0x0000000C, 0x00000020, 0x00090019, 0x0000000D, 0x0000000C, 0x00000001, 0x00000002, 0x00000000,
        0x00000000, 0x00000002, 0x00000000, 0x00040020, 0x0000000F, 0x00000000, 0x0000000D, 0x00040017,
        0x00000011, 0x0000000C, 0x00000004, 0x0004002B, 0x0000000C, 0x00000013, 0x3E800000, 0x0004002B,
        0x0000000C, 0x00000014, 0x3F000000, 0x0004002B, 0x0000000C, 0x00000015, 0x3F400000, 0x0004002B,
        0x0000000C, 0x00000016, 0x3F800000, 0x0007002C, 0x00000011, 0x00000012, 0x00000013, 0x00000014,
        0x00000015, 0x00000016, 0x0004003B, 0x00000008, 0x00000009, 0x00000001, 0x0004003B, 0x0000000F,
        0x00000010, 0x00000000, 0x00050036, 0x00000001, 0x00000002, 0x00000000, 0x00000003, 0x000200F8,
        0x00000004, 0x0004003D, 0x00000006, 0x00000007, 0x00000009, 0x0007004F, 0x0000000A, 0x0000000B,
        0x00000007, 0x00000007, 0x00000000, 0x00000001, 0x0004003D, 0x0000000D, 0x0000000E, 0x00000010,
        0x00040063, 0x0000000E, 0x0000000B, 0x00000012, 0x000100FD, 0x00010038};

    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    if (!dev_ret) {
        WARN("Skipping Phase 2 GPU RHI test because Vulkan device creation failed: "
             << dev_ret.error().message);
        return;
    }
    auto& device = *dev_ret;

    auto cs_ret = device->create_shader({
        .stage = yr::rhi::ShaderStage::Compute,
        .spirv = std::vector<yr::u8>(
            reinterpret_cast<const yr::u8*>(kComputeFillSpirv),
            reinterpret_cast<const yr::u8*>(kComputeFillSpirv) + sizeof(kComputeFillSpirv)),
        .entry_point = "main",
        .debug_name = "ComputeFillCS",
    });
    REQUIRE(cs_ret.has_value());

    auto cp_ret = device->create_compute_pipeline({
        .compute_shader = *cs_ret,
        .bindings = {{
            .set = 0,
            .binding = 0,
            .is_texture = true,
            .kind = yr::rhi::BindingKind::TextureUav,
        }},
        .debug_name = "ComputeFillPipe",
    });
    REQUIRE(cp_ret.has_value());

    auto uav_tex = device->create_texture({
        .width = 16,
        .height = 16,
        .format = yr::rhi::Format::RGBA8_UNORM,
        .uav = true,
        .debug_name = "ComputeOutTex",
    });
    auto copy_dst = device->create_texture({
        .width = 16,
        .height = 16,
        .format = yr::rhi::Format::RGBA8_UNORM,
        .render_target = true,
        .debug_name = "CopyDstTex",
    });
    REQUIRE(uav_tex.has_value());
    REQUIRE(copy_dst.has_value());

    auto cmd_ret = device->create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = *cmd_ret.value();
    cmd.begin();
    cmd.set_compute_pipeline(*cp_ret);
    cmd.set_storage_texture(0, 0, *uav_tex);
    cmd.dispatch(2, 2, 1, "ComputeFillPass");
    cmd.copy_texture(*copy_dst, *uav_tex);
    cmd.end();
    REQUIRE(device->submit(cmd).has_value());

    const auto uav_pixels = device->readback_texture(*uav_tex);
    const auto dst_pixels = device->readback_texture(*copy_dst);
    REQUIRE(uav_pixels.has_value());
    REQUIRE(dst_pixels.has_value());
    REQUIRE(uav_pixels->size() == 16u * 16u * 4u);
    REQUIRE(dst_pixels->size() == uav_pixels->size());

    auto near_byte = [](yr::u8 actual, int expected) {
        return std::abs(static_cast<int>(actual) - expected) <= 2;
    };
    REQUIRE(near_byte((*uav_pixels)[0], 64));
    REQUIRE(near_byte((*uav_pixels)[1], 128));
    REQUIRE(near_byte((*uav_pixels)[2], 191));
    REQUIRE(near_byte((*uav_pixels)[3], 255));
    REQUIRE(*dst_pixels == *uav_pixels);

    auto linear_sampler = device->create_sampler({
        .min_filter = yr::rhi::FilterMode::Linear,
        .mag_filter = yr::rhi::FilterMode::Linear,
        .address_u = yr::rhi::AddressMode::Repeat,
        .address_v = yr::rhi::AddressMode::Repeat,
        .debug_name = "LinearRepeatSampler",
    });
    auto cmp_sampler = device->create_sampler({
        .min_filter = yr::rhi::FilterMode::Linear,
        .mag_filter = yr::rhi::FilterMode::Linear,
        .comparison_enable = true,
        .compare_op = yr::rhi::CompareOp::LessOrEqual,
        .debug_name = "ShadowCmpSampler",
    });
    REQUIRE(linear_sampler.has_value());
    REQUIRE(cmp_sampler.has_value());

    auto tex_array = device->create_texture({
        .width = 64,
        .height = 64,
        .mip_levels = 2,
        .format = yr::rhi::Format::R32_FLOAT,
        .render_target = true,
        .debug_name = "CascadeArray",
        .array_size = 4,
    });
    auto tex_cube = device->create_texture({
        .width = 32,
        .height = 32,
        .mip_levels = 4,
        .format = yr::rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .debug_name = "EnvCubemap",
        .array_size = 6,
        .is_cubemap = true,
    });
    auto tex_3d = device->create_texture({
        .width = 16,
        .height = 8,
        .depth = 8,
        .format = yr::rhi::Format::R16_FLOAT,
        .uav = true,
        .debug_name = "FroxelVolume3D",
    });
    auto tex_r11g11b10 = device->create_texture({
        .width = 32,
        .height = 32,
        .format = yr::rhi::Format::R11G11B10_FLOAT,
        .render_target = true,
        .uav = true,
        .debug_name = "HdrBuffer",
    });
    auto storage_buf = device->create_buffer({
        .size_bytes = 256,
        .storage_buffer = true,
        .debug_name = "StorageBuf",
    });
    REQUIRE(tex_array.has_value());
    REQUIRE(tex_cube.has_value());
    REQUIRE(tex_3d.has_value());
    REQUIRE(tex_r11g11b10.has_value());
    REQUIRE(storage_buf.has_value());

    // Non-indexed draw check
    auto vs_ret = device->create_shader({
        .stage = yr::rhi::ShaderStage::Vertex,
        .spirv = std::vector<yr::u8>(
            reinterpret_cast<const yr::u8*>(kVertexShaderSpirv),
            reinterpret_cast<const yr::u8*>(kVertexShaderSpirv) + sizeof(kVertexShaderSpirv)),
        .entry_point = "main",
    });
    auto fs_ret = device->create_shader({
        .stage = yr::rhi::ShaderStage::Fragment,
        .spirv = std::vector<yr::u8>(
            reinterpret_cast<const yr::u8*>(kFragmentShaderSpirv),
            reinterpret_cast<const yr::u8*>(kFragmentShaderSpirv) + sizeof(kFragmentShaderSpirv)),
        .entry_point = "main",
    });
    REQUIRE(vs_ret.has_value());
    REQUIRE(fs_ret.has_value());

    auto pipe_ret = device->create_graphics_pipeline({
        .vertex_shader = *vs_ret,
        .fragment_shader = *fs_ret,
        .vertex_attributes = {
            {.semantic_name = "inPos",
             .format = yr::rhi::Format::RGBA32_FLOAT,
             .offset_bytes = offsetof(TestVertex, pos)},
            {.semantic_name = "inColor",
             .format = yr::rhi::Format::RGBA32_FLOAT,
             .offset_bytes = offsetof(TestVertex, color)},
        },
        .vertex_stride_bytes = sizeof(TestVertex),
        .color_formats = {yr::rhi::Format::RGBA8_UNORM},
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .blend_enable = true,
    });
    REQUIRE(pipe_ret.has_value());

    const TestVertex verts[] = {
        {{-1.0f, -1.0f, 0.0f, 1.0f}, {0.0f, 0.5f, 1.0f, 1.0f}},
        {{3.0f, -1.0f, 0.0f, 1.0f}, {0.0f, 0.5f, 1.0f, 1.0f}},
        {{-1.0f, 3.0f, 0.0f, 1.0f}, {0.0f, 0.5f, 1.0f, 1.0f}},
    };
    auto vb = device->create_buffer({.size_bytes = sizeof(verts), .vertex_buffer = true});
    REQUIRE(vb.has_value());
    REQUIRE(device->upload_buffer(
                *vb, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(verts), sizeof(verts)))
                .has_value());

    auto draw_rt = device->create_texture({
        .width = 16,
        .height = 16,
        .format = yr::rhi::Format::RGBA8_UNORM,
        .render_target = true,
    });
    REQUIRE(draw_rt.has_value());

    auto draw_cmd_ret = device->create_command_list();
    REQUIRE(draw_cmd_ret.has_value());
    auto& draw_cmd = *draw_cmd_ret.value();
    draw_cmd.begin();
    draw_cmd.begin_render_pass({
        .color_targets = {*draw_rt},
        .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true}},
        .width = 16,
        .height = 16,
        .debug_name = "NonIndexedDrawPass",
    });
    draw_cmd.set_pipeline(*pipe_ret);
    draw_cmd.set_vertex_buffer(0, *vb, 0);
    draw_cmd.draw({.vertex_count = 3});
    draw_cmd.end_render_pass();
    draw_cmd.end();
    REQUIRE(device->submit(draw_cmd).has_value());

    const auto draw_pixels = device->readback_texture(*draw_rt);
    REQUIRE(draw_pixels.has_value());
    REQUIRE(draw_pixels->size() == 16u * 16u * 4u);
    REQUIRE(near_byte((*draw_pixels)[1], 128));
    REQUIRE(near_byte((*draw_pixels)[2], 255));

    device->wait_idle();
    device->destroy_texture(*draw_rt);
    device->destroy_buffer(*vb);
    device->destroy_pipeline(*pipe_ret);
    device->destroy_shader(*fs_ret);
    device->destroy_shader(*vs_ret);
    device->destroy_buffer(*storage_buf);
    device->destroy_texture(*tex_r11g11b10);
    device->destroy_texture(*tex_3d);
    device->destroy_texture(*tex_cube);
    device->destroy_texture(*tex_array);
    device->destroy_sampler(*cmp_sampler);
    device->destroy_sampler(*linear_sampler);
    device->destroy_texture(*copy_dst);
    device->destroy_texture(*uav_tex);
    device->destroy_compute_pipeline(*cp_ret);
    device->destroy_shader(*cs_ret);
    REQUIRE(device->validation_error_count() == 0);
}

TEST_CASE("RHI blend equations and draw_indirect", "[rhi][blend]") {
    auto dev_ret = yr::rhi::create_rhi_device({.backend = yr::rhi::BackendKind::Vulkan, .headless = true,
                                               .enable_validation = true, .enable_gpu_timestamps = false});
    if (!dev_ret) {
        WARN("Skipping blend test: " << dev_ret.error().message);
        return;
    }
    auto& device = *dev_ret;
    const auto spirv = [](const uint32_t* words, size_t bytes) {
        return std::vector<yr::u8>(reinterpret_cast<const yr::u8*>(words), reinterpret_cast<const yr::u8*>(words) + bytes);
    };
    auto vs = device->create_shader({.stage = yr::rhi::ShaderStage::Vertex,
                                     .spirv = spirv(kVertexShaderSpirv, sizeof(kVertexShaderSpirv)), .entry_point = "main"});
    auto fs = device->create_shader({.stage = yr::rhi::ShaderStage::Fragment,
                                     .spirv = spirv(kFragmentShaderSpirv, sizeof(kFragmentShaderSpirv)), .entry_point = "main"});
    REQUIRE(vs.has_value());
    REQUIRE(fs.has_value());
    // Full-screen triangle of colour (0, 0.5, 1) with alpha 0.5 over a cleared (0.2, 0.2, 0.2, 1).
    const TestVertex verts[] = {{{-1.0f, -1.0f, 0.0f, 1.0f}, {0.0f, 0.5f, 1.0f, 0.5f}},
                                {{3.0f, -1.0f, 0.0f, 1.0f}, {0.0f, 0.5f, 1.0f, 0.5f}},
                                {{-1.0f, 3.0f, 0.0f, 1.0f}, {0.0f, 0.5f, 1.0f, 0.5f}}};
    auto vb = device->create_buffer({.size_bytes = sizeof(verts), .vertex_buffer = true});
    REQUIRE(vb.has_value());
    REQUIRE(device->upload_buffer(*vb, {reinterpret_cast<const yr::u8*>(verts), sizeof(verts)}).has_value());
    auto rt = device->create_texture({.width = 8, .height = 8, .format = yr::rhi::Format::RGBA8_UNORM, .render_target = true});
    REQUIRE(rt.has_value());

    // Two argument sets for draw_indirect: no instance, then the whole triangle.
    auto indirect = device->create_buffer({.size_bytes = 32, .indirect_buffer = true, .debug_name = "DrawArgs"});
    REQUIRE(indirect.has_value());
    const std::array<yr::u32, 8> arguments{3, 0, 0, 0, 3, 1, 0, 0};
    REQUIRE(device->upload_buffer(*indirect, {reinterpret_cast<const yr::u8*>(arguments.data()), sizeof(arguments)}).has_value());

    const auto draw = [&](bool blend, yr::rhi::BlendEquation mode, std::optional<yr::u64> indirect_offset = {}) {
        yr::rhi::GraphicsPipelineDesc d{
            .vertex_shader = *vs,
            .fragment_shader = *fs,
            .vertex_attributes = {{.semantic_name = "inPos", .format = yr::rhi::Format::RGBA32_FLOAT, .offset_bytes = 0},
                                  {.semantic_name = "inColor", .format = yr::rhi::Format::RGBA32_FLOAT,
                                   .offset_bytes = offsetof(TestVertex, color)}},
            .vertex_stride_bytes = sizeof(TestVertex),
            .color_formats = {yr::rhi::Format::RGBA8_UNORM},
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .blend_enable = blend,
            .blend_equation = mode,
        };
        auto pso = device->create_graphics_pipeline(d);
        REQUIRE(pso.has_value());
        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        cmd.begin_render_pass({.color_targets = {*rt}, .clear_colors = {{.rgba = {0.2f, 0.2f, 0.2f, 1.0f}, .should_clear = true}},
                               .width = 8, .height = 8, .debug_name = "BlendModePass"});
        cmd.set_pipeline(*pso);
        cmd.set_vertex_buffer(0, *vb, 0);
        if (indirect_offset) {
            cmd.draw_indirect(*indirect, *indirect_offset);
        } else {
            cmd.draw({.vertex_count = 3});
        }
        cmd.end_render_pass();
        cmd.end();
        REQUIRE(device->submit(cmd).has_value());
        auto px = device->readback_texture(*rt);
        REQUIRE(px.has_value());
        device->wait_idle();
        device->destroy_pipeline(*pso);
        return std::array<int, 4>{(*px)[0], (*px)[1], (*px)[2], (*px)[3]};
    };
    const auto near = [](std::array<int, 4> got, std::array<int, 4> want) {
        for (int i = 0; i < 4; ++i) {
            if (std::abs(got[i] - want[i]) > 2) return false;
        }
        return true;
    };
    CHECK(near(draw(false, yr::rhi::BlendEquation::Additive), {0, 128, 255, 128}));            // mode ignored without blend
    CHECK(near(draw(true, yr::rhi::BlendEquation::Alpha), {26, 89, 153, 255}));                 // 0.1, 0.35, 0.6; alpha 0.5 + 1 * 0.5
    CHECK(near(draw(true, yr::rhi::GraphicsPipelineDesc{}.blend_equation), {26, 89, 153, 255})); // default = alpha
    CHECK(near(draw(true, yr::rhi::BlendEquation::Additive), {51, 115, 179, 255}));             // 0.2, 0.45, 0.7, dst alpha kept
    CHECK(near(draw(true, yr::rhi::BlendEquation::Premultiplied), {26, 153, 255, 255}));        // src + 0.5 * dst: 0.1, 0.6, 1.0

    CHECK(near(draw(true, yr::rhi::BlendEquation::Additive, 16), {51, 115, 179, 255}));
    CHECK(near(draw(true, yr::rhi::BlendEquation::Additive, 0), {51, 51, 51, 255})); // zero instances draw nothing
    {
        auto bad = device->create_command_list();
        REQUIRE(bad.has_value());
        (*bad)->begin();
        (*bad)->draw_indirect(*indirect, 0); // outside a render pass
        (*bad)->end();
        CHECK_FALSE(device->submit(**bad).has_value());
    }

    device->destroy_buffer(*indirect);
    device->destroy_texture(*rt);
    device->destroy_buffer(*vb);
    device->destroy_shader(*fs);
    device->destroy_shader(*vs);
    CHECK(device->validation_error_count() == 0);
}

// ---------------------------------------------------------------------------
// Phase 3 Stage 1: indirect dispatch, mesh shaders, ray query acceleration structures.
// ---------------------------------------------------------------------------
namespace {

using namespace yr::rhi;

std::unique_ptr<IRhiDevice> make_phase3_device() {
    auto dev_ret = create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev_ret) {
        WARN("Skipping Phase 3 GPU test, Vulkan device creation failed: " << dev_ret.error().message);
        return nullptr;
    }
    return std::move(*dev_ret);
}

template <size_t N>
ShaderDesc make_shader_desc(ShaderStage stage, const yr::u32 (&words)[N], const char* name) {
    const auto* bytes = reinterpret_cast<const yr::u8*>(words);
    return ShaderDesc{.stage = stage,
                      .spirv = std::vector<yr::u8>(bytes, bytes + sizeof(words)),
                      .entry_point = "main",
                      .debug_name = name};
}

void upload_u32(IRhiDevice& dev, BufferHandle buf, std::initializer_list<yr::u32> values) {
    std::vector<yr::u32> data(values);
    REQUIRE(dev.upload_buffer(buf, std::span<const yr::u8>(
                                       reinterpret_cast<const yr::u8*>(data.data()),
                                       data.size() * sizeof(yr::u32)))
                .has_value());
}

// Returns RGBA bytes of pixel (x, y) in a width-wide RGBA8 readback.
std::array<yr::u8, 4> pixel_at(const std::vector<yr::u8>& px, yr::u32 width, yr::u32 x, yr::u32 y) {
    const size_t i = (static_cast<size_t>(y) * width + x) * 4;
    return {px[i], px[i + 1], px[i + 2], px[i + 3]};
}

// Clears `tex` to opaque black via an empty render pass.
void record_clear(IRhiCommandList& cmd, TextureHandle tex) {
    cmd.begin_render_pass({.color_targets = {tex},
                           .clear_colors = {{.rgba = {0, 0, 0, 1}, .should_clear = true}},
                           .debug_name = "ClearPass"});
    cmd.end_render_pass();
}

using Rgba = std::array<yr::u8, 4>;

} // namespace

TEST_CASE("RHI Phase 3 dispatch_indirect runs only the indirect group count", "[rhi][phase3]") {
    auto device = make_phase3_device();
    if (!device) {
        return;
    }
    auto shader = device->create_shader(
        make_shader_desc(ShaderStage::Compute, test_spirv::kFillRedComputeSpirv, "FillRedCS"));
    REQUIRE(shader.has_value());
    auto pipe = device->create_compute_pipeline(
        {.compute_shader = *shader,
         .bindings = {{.set = 0, .binding = 0, .kind = BindingKind::TextureUav}},
         .debug_name = "FillRedPipe"});
    REQUIRE(pipe.has_value());
    auto tex = device->create_texture({.width = 16, .height = 16, .format = Format::RGBA8_UNORM,
                                       .render_target = true, .uav = true, .debug_name = "IndirectOut"});
    REQUIRE(tex.has_value());

    auto args = device->create_buffer({.size_bytes = 12, .indirect_buffer = true,
                                       .debug_name = "DispatchArgs"});
    REQUIRE(args.has_value());
    upload_u32(*device, *args, {2, 1, 1}); // 16x8 pixels only

    auto cmd_ret = device->create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    record_clear(cmd, *tex);
    cmd.set_compute_pipeline(*pipe);
    cmd.set_storage_texture(0, 0, *tex);
    cmd.dispatch_indirect(*args, 0);
    cmd.end();
    REQUIRE(device->submit(cmd).has_value());

    auto px = device->readback_texture(*tex);
    REQUIRE(px.has_value());
    CHECK(pixel_at(*px, 16, 0, 0) == Rgba{255, 0, 0, 255});
    CHECK(pixel_at(*px, 16, 15, 7) == Rgba{255, 0, 0, 255});
    CHECK(pixel_at(*px, 16, 0, 8) == Rgba{0, 0, 0, 255});

    // Buffer without indirect usage must be rejected at record time.
    auto plain = device->create_buffer({.size_bytes = 12, .storage_buffer = true});
    REQUIRE(plain.has_value());
    auto bad_ret = device->create_command_list();
    REQUIRE(bad_ret.has_value());
    auto& bad = **bad_ret;
    bad.begin();
    bad.set_compute_pipeline(*pipe);
    bad.set_storage_texture(0, 0, *tex);
    bad.dispatch_indirect(*plain, 0);
    bad.end();
    auto bad_submit = device->submit(bad);
    REQUIRE_FALSE(bad_submit.has_value());
    CHECK(bad_submit.error().code == yr::ErrorCode::InvalidArgument);

    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("RHI Phase 3 mesh shader dispatch_mesh and dispatch_mesh_indirect", "[rhi][phase3][mesh]") {
    auto device = make_phase3_device();
    if (!device) {
        return;
    }

    if (!device->capabilities().mesh_shaders_supported) {
        auto pipe = device->create_meshlet_pipeline({});
        REQUIRE_FALSE(pipe.has_value());
        CHECK(pipe.error().code == yr::ErrorCode::UnsupportedFeature);

        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        cmd.dispatch_mesh(1, 1, 1);
        cmd.end();
        auto submit = device->submit(cmd);
        REQUIRE_FALSE(submit.has_value());
        CHECK(submit.error().code == yr::ErrorCode::UnsupportedFeature);
        CHECK(device->validation_error_count() == 0);
        return;
    }

    auto ms = device->create_shader(
        make_shader_desc(ShaderStage::Mesh, test_spirv::kTriangleMeshSpirv, "TriMS"));
    auto fs = device->create_shader(
        make_shader_desc(ShaderStage::Fragment, test_spirv::kGreenFragmentSpirv, "GreenFS"));
    REQUIRE(ms.has_value());
    REQUIRE(fs.has_value());
    auto pipe = device->create_meshlet_pipeline({.mesh_shader = *ms,
                                                 .fragment_shader = *fs,
                                                 .color_formats = {Format::RGBA8_UNORM},
                                                 .cull_mode = CullMode::None,
                                                 .debug_name = "TriMeshPipe"});
    REQUIRE(pipe.has_value());

    auto rt = device->create_texture({.width = 32, .height = 32, .format = Format::RGBA8_UNORM,
                                      .render_target = true, .debug_name = "MeshRT"});
    REQUIRE(rt.has_value());
    auto args = device->create_buffer({.size_bytes = 12, .indirect_buffer = true});
    REQUIRE(args.has_value());
    upload_u32(*device, *args, {1, 1, 1});

    for (const bool indirect : {false, true}) {
        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        cmd.begin_render_pass({.color_targets = {*rt},
                               .clear_colors = {{.rgba = {0, 0, 0, 1}, .should_clear = true}},
                               .debug_name = "MeshPass"});
        cmd.set_meshlet_pipeline(*pipe);
        if (indirect) {
            cmd.dispatch_mesh_indirect(*args, 0, 1);
        } else {
            cmd.dispatch_mesh(1, 1, 1);
        }
        cmd.end_render_pass();
        cmd.end();
        REQUIRE(device->submit(cmd).has_value());

        auto px = device->readback_texture(*rt);
        REQUIRE(px.has_value());
        CHECK(pixel_at(*px, 32, 16, 16) == Rgba{0, 255, 0, 255});
        CHECK(pixel_at(*px, 32, 1, 1) == Rgba{0, 255, 0, 255});
    }

    device->destroy_meshlet_pipeline(*pipe);
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("RHI Phase 3 ray query BLAS/TLAS build and compute trace", "[rhi][phase3][rt]") {
    auto device = make_phase3_device();
    if (!device) {
        return;
    }

    if (!device->capabilities().ray_query_supported) {
        auto blas = device->create_bottom_level_as({});
        REQUIRE_FALSE(blas.has_value());
        CHECK(blas.error().code == yr::ErrorCode::UnsupportedFeature);
        auto tlas = device->create_top_level_as({});
        REQUIRE_FALSE(tlas.has_value());
        CHECK(tlas.error().code == yr::ErrorCode::UnsupportedFeature);
        CHECK(device->validation_error_count() == 0);
        return;
    }

    const float verts[] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f};
    const yr::u32 indices[] = {0, 1, 2};
    auto vb = device->create_buffer({.size_bytes = sizeof(verts), .accel_struct_build_input = true,
                                     .debug_name = "BlasVB"});
    auto ib = device->create_buffer({.size_bytes = sizeof(indices), .index_buffer = true,
                                     .accel_struct_build_input = true, .debug_name = "BlasIB"});
    REQUIRE(vb.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(device->upload_buffer(*vb, std::span<const yr::u8>(
                                           reinterpret_cast<const yr::u8*>(verts), sizeof(verts)))
                .has_value());
    REQUIRE(device->upload_buffer(*ib, std::span<const yr::u8>(
                                           reinterpret_cast<const yr::u8*>(indices), sizeof(indices)))
                .has_value());

    auto blas = device->create_bottom_level_as(
        {.geometries = {{.vertex_buffer = *vb, .vertex_count = 3, .index_buffer = *ib, .index_count = 3}},
         .debug_name = "TriBLAS"});
    REQUIRE(blas.has_value());
    auto tlas = device->create_top_level_as({.max_instances = 4, .debug_name = "SceneTLAS"});
    REQUIRE(tlas.has_value());

    auto shader = device->create_shader(
        make_shader_desc(ShaderStage::Compute, test_spirv::kRayQueryComputeSpirv, "RayQueryCS"));
    REQUIRE(shader.has_value());
    auto pipe = device->create_compute_pipeline(
        {.compute_shader = *shader,
         .bindings = {{.set = 0, .binding = 0, .kind = BindingKind::AccelStruct},
                      {.set = 0, .binding = 1, .kind = BindingKind::TextureUav}},
         .debug_name = "RayQueryPipe"});
    REQUIRE(pipe.has_value());
    auto out = device->create_texture({.width = 16, .height = 16, .format = Format::RGBA8_UNORM,
                                       .uav = true, .debug_name = "RayQueryOut"});
    REQUIRE(out.has_value());

    // Passing a BLAS handle to the TLAS build is rejected before encoding anything.
    auto bad_ret = device->create_command_list();
    REQUIRE(bad_ret.has_value());
    auto& bad = **bad_ret;
    bad.begin();
    bad.build_top_level_as(*blas, {});
    bad.end();
    auto bad_submit = device->submit(bad);
    REQUIRE_FALSE(bad_submit.has_value());
    CHECK(bad_submit.error().code == yr::ErrorCode::InvalidArgument);

    auto cmd_ret = device->create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    cmd.build_bottom_level_as(*blas);
    const TlasInstanceDesc instance{.blas = *blas};
    cmd.build_top_level_as(*tlas, std::span<const TlasInstanceDesc>(&instance, 1));
    cmd.set_compute_pipeline(*pipe);
    cmd.set_accel_struct(0, 0, *tlas);
    cmd.set_storage_texture(0, 1, *out);
    cmd.dispatch(2, 2, 1, "RayQueryPass");
    cmd.end();
    REQUIRE(device->submit(cmd).has_value());

    auto px = device->readback_texture(*out);
    REQUIRE(px.has_value());
    CHECK(pixel_at(*px, 16, 8, 8) == Rgba{0, 0, 255, 255});  // inside triangle
    CHECK(pixel_at(*px, 16, 0, 0) == Rgba{0, 0, 0, 255});    // miss
    CHECK(pixel_at(*px, 16, 15, 15) == Rgba{0, 0, 0, 255});  // miss

    device->destroy_accel_struct(*tlas);
    device->destroy_accel_struct(*blas);
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("RHI rejects out-of-bounds BLAS ranges and misaligned indirect offsets",
          "[rhi][phase3][hardening]") {
    auto device = make_phase3_device();
    if (!device) {
        SKIP("Vulkan device unavailable.");
    }

    SECTION("misaligned dispatch_indirect offset fails at record time") {
        auto shader = device->create_shader(
            make_shader_desc(ShaderStage::Compute, test_spirv::kFillRedComputeSpirv, "FillRedCS"));
        REQUIRE(shader.has_value());
        auto pipe = device->create_compute_pipeline(
            {.compute_shader = *shader,
             .bindings = {{.set = 0, .binding = 0, .kind = BindingKind::TextureUav}}});
        REQUIRE(pipe.has_value());
        auto tex = device->create_texture({.width = 16, .height = 16, .format = Format::RGBA8_UNORM,
                                           .render_target = true, .uav = true});
        REQUIRE(tex.has_value());
        auto args = device->create_buffer({.size_bytes = 32, .indirect_buffer = true});
        REQUIRE(args.has_value());

        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        cmd.set_compute_pipeline(*pipe);
        cmd.set_storage_texture(0, 0, *tex);
        cmd.dispatch_indirect(*args, 2); // not 4-byte aligned
        cmd.end();
        auto r = device->submit(cmd);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == yr::ErrorCode::InvalidArgument);
    }

    SECTION("BLAS vertex/index range beyond buffer size is rejected") {
        if (!device->capabilities().ray_query_supported) {
            SKIP("Ray query unavailable.");
        }
        auto vb = device->create_buffer({.size_bytes = 36, .accel_struct_build_input = true});
        auto ib = device->create_buffer({.size_bytes = 12, .index_buffer = true,
                                         .accel_struct_build_input = true});
        REQUIRE(vb.has_value());
        REQUIRE(ib.has_value());
        auto too_many_verts = device->create_bottom_level_as(
            {.geometries = {{.vertex_buffer = *vb, .vertex_count = 4, .index_buffer = *ib,
                             .index_count = 3}}});
        REQUIRE_FALSE(too_many_verts.has_value());
        CHECK(too_many_verts.error().code == yr::ErrorCode::InvalidArgument);
        auto too_many_idx = device->create_bottom_level_as(
            {.geometries = {{.vertex_buffer = *vb, .vertex_count = 3, .index_buffer = *ib,
                             .index_count = 6}}});
        REQUIRE_FALSE(too_many_idx.has_value());
        CHECK(too_many_idx.error().code == yr::ErrorCode::InvalidArgument);
    }
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("ECR-U08: VSync toggles and window modes are safe no-ops without a swapchain",
          "[rhi][vsync][ecr-u08]") {
    auto window = yr::platform::create_window({.headless = true});
    REQUIRE(window.has_value());
    for (const auto mode : {yr::platform::WindowMode::Borderless, yr::platform::WindowMode::Fullscreen,
                            yr::platform::WindowMode::Windowed}) {
        (*window)->set_window_mode(mode);
        CHECK((*window)->window_mode() == yr::platform::WindowMode::Windowed); // headless: no-op
    }
    (*window)->set_size(640, 360);

    auto dev = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) {
        SKIP("Headless Vulkan unavailable: " << dev.error().message);
    }
    for (int i = 0; i < 4; ++i) {
        (*dev)->set_vsync(i % 2 == 0);
    }
    (*dev)->wait_idle();
    CHECK((*dev)->validation_error_count() == 0u);
}

TEST_CASE("Swapchain: a minimized window (0 in any axis) is not drawable", "[rhi][swapchain]") {
    CHECK_FALSE(yr::rhi::swapchain_extent_drawable(yr::UVec2(0u, 0u)));
    CHECK_FALSE(yr::rhi::swapchain_extent_drawable(yr::UVec2(0u, 600u)));
    CHECK_FALSE(yr::rhi::swapchain_extent_drawable(yr::UVec2(800u, 0u)));
    CHECK(yr::rhi::swapchain_extent_drawable(yr::UVec2(1u, 1u)));
}

TEST_CASE("Swapchain: creation needs a drawable window and a queried non-empty surface", "[rhi][swapchain]") {
    using yr::UVec2;
    using yr::rhi::swapchain_create_allowed;
    CHECK(swapchain_create_allowed(UVec2(800u, 600u), true, UVec2(800u, 600u)));
    // Window size lags while minimizing (SDL reports the last size), the surface is already 0x0.
    CHECK_FALSE(swapchain_create_allowed(UVec2(800u, 600u), true, UVec2(0u, 0u)));
    // Capability query failed: never build from an unknown extent, retry next frame.
    CHECK_FALSE(swapchain_create_allowed(UVec2(800u, 600u), false, UVec2(800u, 600u)));
    CHECK_FALSE(swapchain_create_allowed(UVec2(0u, 0u), true, UVec2(800u, 600u)));
}

TEST_CASE("RHI: BC formats are an optional feature; without it BC textures are refused", "[rhi][vulkan][bc]") {
    for (const bool prefer : {true, false}) {
        auto dev = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true, .prefer_bc_compression = prefer});
        if (!dev) {
            SKIP("Headless Vulkan unavailable: " << dev.error().message);
        }
        const bool bc = (*dev)->capabilities().bc_compression_supported;
        CHECK((prefer || !bc));
        auto tex = (*dev)->create_texture({.width = 8, .height = 8, .format = yr::rhi::Format::BC1_UNORM, .debug_name = "bc"});
        CHECK(tex.has_value() == bc);
        if (tex) {
            const std::vector<yr::u8> blocks(4u * 8u, 0u); // 2x2 blocks
            CHECK((*dev)->upload_texture(*tex, blocks).has_value());
            (*dev)->wait_idle();
            (*dev)->destroy_texture(*tex);
        }
        CHECK((*dev)->validation_error_count() == 0u);
    }
}

TEST_CASE("RHI: each draw and dispatch reads its own UBO range as uploaded by submit time", "[rhi][ubo]") {
    // Graphics pipelines bind constant buffers as volatile buffers filled from the CPU shadow when
    // the list is encoded; compute keeps plain constant buffers. Every draw (one pixel of a 4x1
    // R32_UINT target per draw, chosen by `slot`) and dispatch (g_out[slot]) must read its own
    // (buffer, offset) range, including data uploaded after recording.
    auto dev = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) {
        SKIP("Headless Vulkan unavailable: " << dev.error().message);
    }
    auto& device = **dev;
    const auto path = yr::test::unique_temp_path("yr_rhi_ubo_offsets.slang");
    std::ofstream(path) << R"(
struct C { uint slot; uint value; };
[[vk::binding(0, 0)]] ConstantBuffer<C> g_c;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> g_out;
[shader("compute")][numthreads(1, 1, 1)]
void csMain() { g_out[g_c.slot] = g_c.value; }
[shader("vertex")]
float4 vsMain(uint id : SV_VertexID) : SV_Position {
    // A thin triangle over the center of pixel `slot` only.
    const float cx = -1.0f + (float(g_c.slot) + 0.5f) * 0.5f;
    const float2 p = id == 0 ? float2(cx - 0.2f, -1.0f) : (id == 1 ? float2(cx + 0.2f, -1.0f) : float2(cx, 3.0f));
    return float4(p, 0.0f, 1.0f);
}
[shader("fragment")]
uint psMain() : SV_Target { return g_c.value; }
)";
    auto compiler = yr::asset::create_slang_compiler();
    REQUIRE(compiler.has_value());
    const auto make = [&](const char* entry, yr::rhi::ShaderStage stage) {
        auto code = (*compiler)->compile({.source_path = path.string(), .entry_point = entry, .use_cache = false});
        REQUIRE(code.has_value());
        auto sh = device.create_shader({.stage = stage, .spirv = code->bytecode, .entry_point = "main", .debug_name = entry});
        REQUIRE(sh.has_value());
        return *sh;
    };
    const auto cs = make("csMain", yr::rhi::ShaderStage::Compute);
    const auto vs = make("vsMain", yr::rhi::ShaderStage::Vertex);
    const auto ps = make("psMain", yr::rhi::ShaderStage::Fragment);
    std::filesystem::remove(path);
    auto gfx = device.create_graphics_pipeline({.vertex_shader = vs,
                                                .fragment_shader = ps,
                                                .bindings = {{.set = 0, .binding = 0, .kind = yr::rhi::BindingKind::ConstantBuffer}},
                                                .color_formats = {yr::rhi::Format::R32_UINT},
                                                .depth_test = false,
                                                .depth_write = false,
                                                .cull_back = false,
                                                .debug_name = "UboOffsetsGfx"});
    REQUIRE(gfx.has_value());
    auto rt = device.create_texture({.width = 4, .height = 1, .format = yr::rhi::Format::R32_UINT,
                                     .render_target = true, .debug_name = "UboOffsetsRt"});
    REQUIRE(rt.has_value());
    auto pipe = device.create_compute_pipeline(
        {.compute_shader = cs,
         .bindings = {{.set = 0, .binding = 0, .kind = yr::rhi::BindingKind::ConstantBuffer},
                      {.set = 0, .binding = 1, .kind = yr::rhi::BindingKind::StorageBufferUav}},
         .debug_name = "UboOffsetsPipe"});
    REQUIRE(pipe.has_value());

    constexpr yr::u64 kBigSlots = 1100; // > 1024 versions of 256 B per list: spills to instance 1
    auto ubo = device.create_buffer({.size_bytes = 1024, .uniform_buffer = true, .debug_name = "UboOffsets"});
    auto ubo2 = device.create_buffer({.size_bytes = 256, .uniform_buffer = true, .debug_name = "UboOffsets2"});
    auto big = device.create_buffer({.size_bytes = kBigSlots * 256, .uniform_buffer = true, .debug_name = "UboBig"});
    auto out = device.create_buffer({.size_bytes = 16, .storage_buffer = true, .debug_name = "UboOut"});
    auto staging = device.create_buffer({.size_bytes = 16, .cpu_readable = true, .debug_name = "UboStaging"});
    REQUIRE((ubo && ubo2 && big && out && staging));
    const auto put = [&](yr::rhi::BufferHandle buf, yr::u64 offset, yr::u32 slot, yr::u32 value) {
        const std::array<yr::u32, 2> c{slot, value};
        REQUIRE(device.upload_buffer(buf, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(c.data()), 8), offset)
                    .has_value());
    };
    using U4 = std::array<yr::u32, 4>;
    const auto pixels = [&] {
        auto bytes = device.readback_texture(*rt);
        REQUIRE(bytes.has_value());
        REQUIRE(bytes->size() == 16u);
        U4 got{};
        std::memcpy(got.data(), bytes->data(), 16);
        return got;
    };
    const auto outputs = [&] {
        U4 got{};
        auto ready = device.read_buffer(*staging, std::span<yr::u8>(reinterpret_cast<yr::u8*>(got.data()), 16));
        REQUIRE(ready.has_value());
        REQUIRE(*ready);
        return got;
    };
    struct Op {
        bool draw = true;
        yr::rhi::BufferHandle buffer;
        yr::u64 offset = 0;
    };
    // Consecutive draws share one render pass (loads, no clear); dispatches go between passes.
    const auto record = [&](yr::rhi::IRhiCommandList& cmd, const std::vector<Op>& ops) {
        cmd.begin();
        for (std::size_t i = 0; i < ops.size(); ++i) {
            const Op& op = ops[i];
            cmd.set_uniform_buffer(0, 0, op.buffer, op.offset, 256);
            if (!op.draw) {
                cmd.set_compute_pipeline(*pipe);
                cmd.set_storage_buffer(0, 1, *out);
                cmd.dispatch(1, 1, 1);
                continue;
            }
            if (i == 0 || !ops[i - 1].draw) {
                cmd.begin_render_pass({.color_targets = {*rt},
                                       .clear_colors = {{.should_clear = false}},
                                       .width = 4,
                                       .height = 1,
                                       .debug_name = "UboDraw"});
                cmd.set_pipeline(*gfx);
            }
            cmd.draw({.vertex_count = 3, .instance_count = 1});
            if (i + 1 == ops.size() || !ops[i + 1].draw) {
                cmd.end_render_pass();
            }
        }
        cmd.copy_buffer(*out, *staging, 16);
        cmd.end();
    };
    const auto run = [&](const std::vector<Op>& ops, auto&& after_record) {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        record(**cmd, ops);
        after_record();
        REQUIRE(device.submit(**cmd).has_value());
    };
    const auto D = [](yr::rhi::BufferHandle b, yr::u64 offset) { return Op{.draw = true, .buffer = b, .offset = offset}; };
    const auto X = [](yr::rhi::BufferHandle b, yr::u64 offset) { return Op{.draw = false, .buffer = b, .offset = offset}; };
    const auto u = *ubo;

    put(u, 0, 0, 100);
    put(u, 256, 1, 101);
    put(u, 512, 2, 102);
    SECTION("ranges, repeats and uploads after recording") {
        // Offset 256 twice in a row (the same source is written once); 768 uploaded after recording.
        run({X(u, 0), X(u, 256), X(u, 256), X(u, 512), X(u, 768)}, [&] { put(u, 768, 3, 777); });
        CHECK(outputs() == U4{100, 101, 102, 777});
        run({D(u, 0), D(u, 256), D(u, 256), D(u, 512), D(u, 768)}, [] {});
        CHECK(pixels() == U4{100, 101, 102, 777});
        // A new list with the same bindings (cached binding sets) reads the new upload at offset 0.
        put(u, 0, 0, 500);
        run({D(u, 0)}, [] {});
        CHECK(pixels() == U4{500, 101, 102, 777});
        // Same slot, same offset, another buffer right after: written, not skipped.
        put(*ubo2, 0, 1, 901);
        run({D(u, 0), D(*ubo2, 0)}, [] {});
        CHECK(pixels() == U4{500, 901, 102, 777});
    }
    SECTION("graphics and compute interleaved") {
        put(u, 768, 3, 703);
        run({D(u, 768)}, [] {});
        put(u, 0, 0, 600);
        put(u, 256, 1, 601);
        put(u, 512, 2, 602);
        // The draw after a dispatch of the same range rewrites its volatile slot (NVRHI rebinds
        // the graphics state after a compute bind).
        run({D(u, 0), X(u, 256), D(u, 256), X(u, 0), D(u, 512)}, [] {});
        CHECK(pixels() == U4{600, 601, 602, 703});
        const U4 got = outputs();
        CHECK(got[0] == 600u);
        CHECK(got[1] == 601u);
    }
    SECTION("more versions than one instance holds") {
        // 1027 distinct ranges in one list: draws 1024.. go to the slot's next instance.
        std::vector<Op> ops;
        for (yr::u32 i = 0; i < 1027; ++i) {
            put(*big, yr::u64{i} * 256, i % 4, 1000 + i);
            ops.push_back(D(*big, yr::u64{i} * 256));
        }
        run(ops, [] {});
        CHECK(pixels() == U4{2024, 2025, 2026, 2023});
    }
    SECTION("more lists in flight than the version budget assumes") {
        // 12 async lists of 1024 versions each into one instance: submit must pace them.
        std::vector<std::unique_ptr<yr::rhi::IRhiCommandList>> lists;
        for (yr::u32 k = 0; k < 12; ++k) {
            std::vector<Op> ops;
            for (yr::u32 i = 0; i < 1024; ++i) {
                put(*big, yr::u64{i} * 256, i % 4, k * 10000 + i);
                ops.push_back(D(*big, yr::u64{i} * 256));
            }
            auto cmd = device.create_command_list();
            REQUIRE(cmd.has_value());
            record(**cmd, ops);
            REQUIRE(device.submit_async(**cmd).has_value());
            lists.push_back(std::move(*cmd));
        }
        device.wait_idle();
        CHECK(pixels() == U4{111020, 111021, 111022, 111023});
    }
    SECTION("constant buffers the shadow cannot follow are rejected") {
        CHECK_FALSE(device.create_buffer({.size_bytes = 256, .uniform_buffer = true, .storage_buffer = true}).has_value());
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        (*cmd)->copy_buffer(*out, u, 16);
        (*cmd)->end();
        CHECK_FALSE(device.submit(**cmd).has_value());
        // A range past maxUniformBufferRange (64 KiB here) fails as it did for plain buffers.
        (*cmd)->begin();
        (*cmd)->set_uniform_buffer(0, 0, *big, 0, 65536 + 256);
        (*cmd)->begin_render_pass({.color_targets = {*rt}, .clear_colors = {{.should_clear = false}}, .width = 4, .height = 1});
        (*cmd)->set_pipeline(*gfx);
        (*cmd)->draw({.vertex_count = 3, .instance_count = 1});
        (*cmd)->end_render_pass();
        (*cmd)->end();
        CHECK_FALSE(device.submit(**cmd).has_value());
    }
    CHECK(device.validation_error_count() == 0u);
}
