#pragma once

#include "yunreal/rhi/rhi_device.hpp"

#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace yr::render::test {

class MockCommandList final : public yr::rhi::IRhiCommandList {
public:
    void begin() override {}
    void begin_render_pass(const yr::rhi::RenderPassDesc&) override {}
    void set_pipeline(yr::rhi::PipelineHandle) override {}
    void set_vertex_buffer(yr::u32, yr::rhi::BufferHandle, yr::u64) override {}
    void set_index_buffer(yr::rhi::BufferHandle, yr::u64, bool) override {}
    void set_uniform_buffer(yr::u32, yr::u32, yr::rhi::BufferHandle, yr::u64, yr::u64) override {}
    void set_texture(yr::u32, yr::u32, yr::rhi::TextureHandle) override {}
    void set_sampler(yr::u32, yr::u32, yr::rhi::SamplerHandle) override {}
    void set_texture_subresource(yr::u32,
                                 yr::u32,
                                 yr::rhi::TextureHandle,
                                 yr::rhi::TextureSubresource) override {}
    void set_storage_texture(yr::u32, yr::u32, yr::rhi::TextureHandle, yr::u32, yr::u32) override {}
    void set_storage_buffer(yr::u32, yr::u32, yr::rhi::BufferHandle, yr::u64, yr::u64) override {}
    void draw_indexed(const yr::rhi::DrawIndexedDesc&) override {}
    void draw(const yr::rhi::DrawDesc&) override {}
    void end_render_pass() override {}
    void set_compute_pipeline(yr::rhi::ComputePipelineHandle) override {}
    void dispatch(yr::u32, yr::u32, yr::u32, std::string_view) override {}
    void copy_texture(yr::rhi::TextureHandle, yr::rhi::TextureHandle) override {}
    void end() override {}
};

class MockRhiDevice final : public yr::rhi::IRhiDevice {
public:
    yr::rhi::DeviceCapabilities caps{};
    yr::u32 next_index = 1;
    std::unordered_map<yr::u32, yr::rhi::TextureDesc> live_textures;
    yr::u32 total_created = 0;
    yr::u32 total_destroyed = 0;

    [[nodiscard]] const yr::rhi::DeviceCapabilities& capabilities() const noexcept override {
        return caps;
    }

    [[nodiscard]] yr::Result<yr::rhi::TextureHandle> create_texture(
        const yr::rhi::TextureDesc& desc) override {
        const yr::u32 id = next_index++;
        live_textures.emplace(id, desc);
        ++total_created;
        return yr::rhi::TextureHandle{.index = id, .generation = 1};
    }

    [[nodiscard]] yr::Result<yr::rhi::BufferHandle> create_buffer(
        const yr::rhi::BufferDesc&) override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }
    [[nodiscard]] yr::Result<yr::rhi::ShaderHandle> create_shader(
        const yr::rhi::ShaderDesc&) override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }
    [[nodiscard]] yr::Result<yr::rhi::PipelineHandle> create_graphics_pipeline(
        const yr::rhi::GraphicsPipelineDesc&) override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }
    [[nodiscard]] yr::Result<yr::rhi::SamplerHandle> create_sampler(
        const yr::rhi::SamplerDesc&) override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }
    [[nodiscard]] yr::Result<yr::rhi::ComputePipelineHandle> create_compute_pipeline(
        const yr::rhi::ComputePipelineDesc&) override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }

    void destroy_texture(yr::rhi::TextureHandle handle) override {
        const auto it = live_textures.find(handle.index);
        if (it != live_textures.end()) {
            live_textures.erase(it);
            ++total_destroyed;
        }
    }
    void destroy_buffer(yr::rhi::BufferHandle) override {}
    void destroy_shader(yr::rhi::ShaderHandle) override {}
    void destroy_pipeline(yr::rhi::PipelineHandle) override {}
    void destroy_sampler(yr::rhi::SamplerHandle) override {}
    void destroy_compute_pipeline(yr::rhi::ComputePipelineHandle) override {}

    [[nodiscard]] yr::Result<void> upload_buffer(yr::rhi::BufferHandle,
                                                 std::span<const yr::u8>,
                                                 yr::u64) override {
        return {};
    }
    [[nodiscard]] yr::Result<void> upload_texture(yr::rhi::TextureHandle,
                                                  std::span<const yr::u8>,
                                                  yr::u32) override {
        return {};
    }
    [[nodiscard]] yr::Result<std::unique_ptr<yr::rhi::IRhiCommandList>> create_command_list()
        override {
        return std::make_unique<MockCommandList>();
    }
    [[nodiscard]] yr::Result<void> submit(yr::rhi::IRhiCommandList&) override { return {}; }
    [[nodiscard]] yr::Result<yr::rhi::TextureHandle> begin_swapchain_frame() override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }
    [[nodiscard]] yr::Result<void> present_swapchain() override { return {}; }
    [[nodiscard]] yr::Result<std::vector<yr::u8>> readback_texture(
        yr::rhi::TextureHandle) override {
        return yr::make_error(yr::ErrorCode::NotImplemented, "mock");
    }
    [[nodiscard]] std::vector<yr::rhi::GpuPassTiming> last_pass_timings() const override {
        return {};
    }
    [[nodiscard]] yr::u32 validation_error_count() const noexcept override { return 0; }
    void wait_idle() override {}
};

} // namespace yr::render::test
