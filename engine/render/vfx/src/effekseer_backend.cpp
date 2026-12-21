// Item 214 (Phase E4): Effekseer 1.80.8 (MIT) on the engine's VkDevice. Effekseer's Vulkan renderer
// records into NVRHI's command buffer inside our own VkRenderPass (hdr_lit load/store + read-only
// scene depth), whose formats match the renderer's RenderPassInformation so its pipelines are
// compatible. Reversed-Z: EffekseerRendererVulkan::Create() hard-codes LessEqual, so the protected
// isReversedDepth_ flag of the LLGI renderer is set before the first (lazy) pipeline creation.

// Included in every build so the Effekseer-off translation unit still records a header dependency
// (scripts/build.ps1 treats a TU with #include lines and zero recorded deps as lost dependencies).
#include "effekseer_backend.hpp"

#if YR_HAS_EFFEKSEER

#include "yunreal/core/log.hpp"
#include "yunreal/core/profile.hpp"

#include <Effekseer.h>
#include <EffekseerRendererCommon/EffekseerRenderer.Renderer_Impl.h>
#include <EffekseerRendererLLGI/EffekseerRendererLLGI.RendererImplemented.h>
#include <EffekseerRendererVulkan.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>

namespace yr::render::effekseer_detail {

namespace {

/// Protected-member access of the LLGI renderer (pointer to member named through a derived class).
struct LlgiAccess : EffekseerRendererLLGI::RendererImplemented {
    static void set_reversed_depth(EffekseerRendererLLGI::RendererImplemented& r) {
        r.*(&LlgiAccess::isReversedDepth_) = true;
    }
    [[nodiscard]] static usize pipelines(EffekseerRendererLLGI::RendererImplemented& r) {
        return (r.*(&LlgiAccess::piplineStates_)).size();
    }
};

[[nodiscard]] Effekseer::Matrix44 to_efk(const std::array<f32, 16>& column_major) {
    // glm column-major (column vectors) has the memory layout of Effekseer's row-vector matrix.
    Effekseer::Matrix44 m;
    std::memcpy(m.Values, column_major.data(), sizeof(m.Values));
    return m;
}

constexpr VkFormat kColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;

} // namespace

struct Native {
    VkDevice device = VK_NULL_HANDLE;
    VkCommandPool transfer_pool = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    std::map<std::array<u64, 4>, VkFramebuffer> framebuffers;
    Effekseer::ManagerRef manager;
    EffekseerRenderer::RendererRef renderer;
    Effekseer::RefPtr<EffekseerRenderer::SingleFrameMemoryPool> memory_pool;
    Effekseer::RefPtr<EffekseerRenderer::CommandList> command_list;
    std::vector<Effekseer::EffectRef> effects;
    bool warned_format = false;
    f32 time = 0.0f;
};

Backend::Backend() = default;
Backend::~Backend() = default;

Result<void> Backend::initialize(rhi::IRhiDevice& device, const EffekseerEffectsDesc& desc) {
    if (native_) return {};
    const rhi::NativeVulkanDevice nv = device.native_vulkan();
    if (!nv.valid()) return make_error(ErrorCode::UnsupportedFeature, "Effekseer needs the Vulkan RHI backend.");
    install_heap_hooks();
    desc_ = desc;
    auto n = std::make_unique<Native>();
    n->device = reinterpret_cast<VkDevice>(nv.device);
    const VkCommandPoolCreateInfo pool_info{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                            .queueFamilyIndex = nv.graphics_queue_family};
    if (vkCreateCommandPool(n->device, &pool_info, nullptr, &n->transfer_pool) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Effekseer: vkCreateCommandPool failed.");
    }
    // Render pass compatible with the renderer's pipelines: same formats, one subpass. hdr_lit is
    // loaded and stored, the depth is read-only (no store).
    const std::array<VkAttachmentDescription, 2> att{
        VkAttachmentDescription{.format = kColorFormat, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        VkAttachmentDescription{.format = kDepthFormat, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                .storeOp = VK_ATTACHMENT_STORE_OP_NONE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                .initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
    const VkAttachmentReference color_ref{.attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depth_ref{.attachment = 1, .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkSubpassDescription sub{.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
                                   .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    // Render pass compatibility includes the subpass dependencies: the same four LLGI declares for an
    // off-screen pass (RenderPassPipelineStateCacheVulkan, colour then depth, before / after).
    constexpr VkPipelineStageFlags kDepthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags kDepthAccess = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const std::array<VkSubpassDependency, 4> deps{
        VkSubpassDependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT},
        VkSubpassDependency{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT},
        VkSubpassDependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, kDepthStages, VK_ACCESS_SHADER_READ_BIT, kDepthAccess,
                            VK_DEPENDENCY_BY_REGION_BIT},
        VkSubpassDependency{0, VK_SUBPASS_EXTERNAL, kDepthStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, kDepthAccess, VK_ACCESS_SHADER_READ_BIT,
                            VK_DEPENDENCY_BY_REGION_BIT}};
    const VkRenderPassCreateInfo rp{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = att.data(),
                                    .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = static_cast<u32>(deps.size()),
                                    .pDependencies = deps.data()};
    if (vkCreateRenderPass(n->device, &rp, nullptr, &n->render_pass) != VK_SUCCESS) {
        vkDestroyCommandPool(n->device, n->transfer_pool, nullptr);
        return make_error(ErrorCode::RhiError, "Effekseer: vkCreateRenderPass failed.");
    }
    native_ = std::move(n);
    Native& e = *native_;
    auto gd = EffekseerRendererVulkan::CreateGraphicsDevice(reinterpret_cast<VkPhysicalDevice>(nv.physical_device), e.device,
                                                            reinterpret_cast<VkQueue>(nv.graphics_queue), e.transfer_pool,
                                                            static_cast<int32_t>(desc.swap_buffers));
    EffekseerRendererVulkan::RenderPassInformation info;
    info.DoesPresentToScreen = false;
    info.RenderTextureCount = 1;
    info.RenderTextureFormats[0] = kColorFormat;
    info.DepthFormat = kDepthFormat;
    e.renderer = gd ? EffekseerRendererVulkan::Create(gd, info, static_cast<int32_t>(desc.max_squares)) : nullptr;
    if (!e.renderer) {
        destroy(device);
        return make_error(ErrorCode::RhiError, "Effekseer: renderer creation failed.");
    }
    auto* llgi = static_cast<EffekseerRendererLLGI::RendererImplemented*>(e.renderer.Get());
    LlgiAccess::set_reversed_depth(*llgi);
    e.renderer->GetImpl()->isDepthReversed = true;
    e.renderer->SetMaintainGammaColorInLinearColorSpace(true);
    e.memory_pool = EffekseerRenderer::CreateSingleFrameMemoryPool(e.renderer->GetGraphicsDevice());
    e.command_list = EffekseerRenderer::CreateCommandList(e.renderer->GetGraphicsDevice(), e.memory_pool);
    e.manager = Effekseer::Manager::Create(static_cast<int32_t>(desc.max_instances));
    e.manager->SetSpriteRenderer(e.renderer->CreateSpriteRenderer());
    e.manager->SetRibbonRenderer(e.renderer->CreateRibbonRenderer());
    e.manager->SetRingRenderer(e.renderer->CreateRingRenderer());
    e.manager->SetTrackRenderer(e.renderer->CreateTrackRenderer());
    e.manager->SetModelRenderer(e.renderer->CreateModelRenderer());
    e.manager->SetTextureLoader(e.renderer->CreateTextureLoader());
    e.manager->SetModelLoader(e.renderer->CreateModelLoader());
    e.manager->SetMaterialLoader(e.renderer->CreateMaterialLoader());
    e.manager->SetCurveLoader(Effekseer::MakeRefPtr<Effekseer::CurveLoader>());
    if (e.manager && desc.worker_threads > 0) e.manager->LaunchWorkerThreads(desc.worker_threads);
    if (!e.memory_pool || !e.command_list || !e.manager) {
        destroy(device);
        return make_error(ErrorCode::RhiError, "Effekseer: manager / command list creation failed.");
    }
    return {};
}

Result<u32> Backend::load(const std::string& path) {
    if (!native_) return make_error(ErrorCode::InvalidArgument, "Effekseer is not initialized.");
    if (auto it = effect_index_.find(path); it != effect_index_.end()) return it->second;
    const auto t0 = std::chrono::steady_clock::now();
    const std::filesystem::path p(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec)) return make_error(ErrorCode::NotFound, "Effekseer effect not found.", path);
    const std::u16string wide = p.u16string();
    Effekseer::EffectRef fx = Effekseer::Effect::Create(native_->manager, wide.c_str());
    stats_.load_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!fx) return make_error(ErrorCode::ParseError, "Effekseer could not load the effect.", path);
    const u32 slot = static_cast<u32>(native_->effects.size());
    native_->effects.push_back(fx);
    effect_index_.emplace(path, slot);
    stats_.loaded_effects = static_cast<u32>(native_->effects.size());
    return slot;
}

Result<bool> Backend::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera, std::span<const EffekseerInstance> instances,
                                        f32 dt) {
    if (!native_) return make_error(ErrorCode::InvalidArgument, "Effekseer is not initialized.");
    YR_PROFILE_SCOPE("effekseer_update");
    Native& e = *native_;
    const auto t0 = std::chrono::steady_clock::now();
    std::map<u64, bool> seen;
    for (const EffekseerInstance& inst : instances) {
        auto slot = load(inst.path);
        if (!slot) {
            static std::once_flag warned;
            std::call_once(warned, [&] { log_warn("Effekseer effect skipped: " + describe(slot.error())); });
            continue;
        }
        seen[inst.id] = true;
        auto it = playing_.find(inst.id);
        // Looping: an effect whose instances all ended is played again with the same seed.
        if (it == playing_.end() || playing_effect_[inst.id] != *slot || !e.manager->Exists(it->second)) {
            if (it != playing_.end()) e.manager->StopEffect(it->second);
            const Effekseer::Handle h = e.manager->Play(e.effects[*slot], inst.position[0], inst.position[1], inst.position[2]);
            e.manager->SetRandomSeed(h, inst.seed);
            playing_[inst.id] = h;
            playing_effect_[inst.id] = *slot;
        } else {
            e.manager->SetLocation(it->second, inst.position[0], inst.position[1], inst.position[2]);
        }
    }
    for (auto it = playing_.begin(); it != playing_.end();) {
        if (!seen.contains(it->first)) {
            e.manager->StopEffect(it->second);
            playing_effect_.erase(it->first);
            it = playing_.erase(it);
        } else {
            ++it;
        }
    }
    Effekseer::Manager::LayerParameter layer;
    layer.ViewerPosition = Effekseer::Vector3D(camera.position[0], camera.position[1], camera.position[2]);
    e.manager->SetLayerParameter(0, layer);
    Effekseer::Manager::UpdateParameter up;
    up.DeltaFrame = dt * 60.0f; // Effekseer steps in 60 Hz frames
    e.manager->Update(up);
    e.time += dt;
    stats_.update_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    stats_.playing = static_cast<u32>(playing_.size());
    stats_.instances = static_cast<u32>(e.manager->GetTotalInstanceCount());
    if (playing_.empty()) return false;

    const std::string color = desc_.output_resource;
    const std::string depth = desc_.depth_resource;
    const RdgPassDesc pass{.name = "effekseer_draw", .type = RdgPassType::Graphics, .reads = {depth}, .writes = {color}};
    auto cb = [this, camera, color, depth](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        const std::array<rhi::NativeTextureAccess, 2> access{
            rhi::NativeTextureAccess{.texture = ctx.texture(color), .use = rhi::NativeTextureUse::RenderTarget},
            rhi::NativeTextureAccess{.texture = ctx.texture(depth), .use = rhi::NativeTextureUse::DepthRead}};
        PbrCameraData cam = camera;
        cam.width = ctx.width;
        cam.height = ctx.height;
        cmd.execute_native("effekseer_draw", access, [this, cam](const rhi::NativeCommandContext& n) { draw(n.command_buffer, n.textures, cam); });
        return {};
    };
    auto added = graph.add_pass_before(desc_.insert_before, pass, cb);
    if (!added && added.error().code == ErrorCode::NotFound) added = graph.add_pass(pass, cb);
    if (!added) return std::unexpected(added.error());
    return true;
}

void Backend::draw(u64 command_buffer, std::span<const rhi::NativeTextureInfo> tex, const PbrCameraData& camera) {
    Native& e = *native_;
    const auto t0 = std::chrono::steady_clock::now();
    if (tex.size() != 2 || tex[0].format != static_cast<u32>(kColorFormat) || tex[1].format != static_cast<u32>(kDepthFormat)) {
        if (!e.warned_format) log_warn("Effekseer: hdr_lit / depth formats differ from RGBA16F / D32, effects not drawn.");
        e.warned_format = true;
        return;
    }
    const VkCommandBuffer vk = reinterpret_cast<VkCommandBuffer>(command_buffer);
    const std::array<u64, 4> key{tex[0].view, tex[1].view, tex[0].width, tex[0].height};
    VkFramebuffer& fb = e.framebuffers[key];
    if (fb == VK_NULL_HANDLE) {
        const std::array<VkImageView, 2> views{reinterpret_cast<VkImageView>(tex[0].view), reinterpret_cast<VkImageView>(tex[1].view)};
        const VkFramebufferCreateInfo fi{.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = e.render_pass, .attachmentCount = 2,
                                         .pAttachments = views.data(), .width = tex[0].width, .height = tex[0].height, .layers = 1};
        if (vkCreateFramebuffer(e.device, &fi, nullptr, &fb) != VK_SUCCESS) {
            e.framebuffers.erase(key);
            return;
        }
    }
    const VkRenderPassBeginInfo bi{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = e.render_pass, .framebuffer = fb,
                                   .renderArea = {{0, 0}, {tex[0].width, tex[0].height}}};
    vkCmdBeginRenderPass(vk, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0.0f, 0.0f, static_cast<f32>(tex[0].width), static_cast<f32>(tex[0].height), 0.0f, 1.0f};
    const VkRect2D sc{{0, 0}, {tex[0].width, tex[0].height}};
    vkCmdSetViewport(vk, 0, 1, &vp);
    vkCmdSetScissor(vk, 0, 1, &sc);

    e.memory_pool->NewFrame();
    EffekseerRendererVulkan::BeginCommandList(e.command_list, vk);
    e.renderer->SetCommandList(e.command_list);
    e.renderer->SetCameraMatrix(to_efk(camera.view));
    e.renderer->SetProjectionMatrix(to_efk(camera.proj));
    e.renderer->SetTime(e.time);
    e.renderer->ResetDrawCallCount();
    e.renderer->ResetDrawVertexCount();
    e.renderer->BeginRendering();
    Effekseer::Manager::DrawParameter dp;
    dp.ViewProjectionMatrix = e.renderer->GetCameraProjectionMatrix();
    dp.ZNear = 0.0f;
    dp.ZFar = 1.0f;
    dp.CameraPosition = Effekseer::Vector3D(camera.position[0], camera.position[1], camera.position[2]);
    e.manager->Draw(dp);
    e.renderer->EndRendering();
    e.renderer->SetCommandList(nullptr);
    EffekseerRendererVulkan::EndCommandList(e.command_list);
    vkCmdEndRenderPass(vk);

    const Effekseer::Manager::DrawTime dt_us = e.manager->GetDrawTimeBreakdown();
    stats_.draw_wait_ms = static_cast<f64>(dt_us.WorkerThreadWait) / 1000.0;
    stats_.draw_sets_ms = static_cast<f64>(dt_us.DrawSets) / 1000.0;
    stats_.draw_calls = static_cast<u32>(e.renderer->GetDrawCallCount());
    stats_.draw_vertices = static_cast<u32>(e.renderer->GetDrawVertexCount());
    stats_.pipelines = static_cast<u32>(LlgiAccess::pipelines(*static_cast<EffekseerRendererLLGI::RendererImplemented*>(e.renderer.Get())));
    stats_.record_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++stats_.frames;
}

Result<u32> Backend::prewarm(rhi::IRhiDevice& device) {
    if (!native_) return make_error(ErrorCode::InvalidArgument, "Effekseer is not initialized.");
    Native& e = *native_;
    if (e.effects.empty()) return 0u;
    const u32 before = static_cast<u32>(LlgiAccess::pipelines(*static_cast<EffekseerRendererLLGI::RendererImplemented*>(e.renderer.Get())));
    // Every loaded effect plays 12 frames at the origin and draws once into a 16x16 target, so
    // Effekseer's lazy pipelines exist before the scene's first frame. Nothing stays playing.
    auto color = device.create_texture({.width = 16, .height = 16, .format = rhi::Format::RGBA16_FLOAT, .render_target = true,
                                        .debug_name = "effekseer_prewarm_color"});
    if (!color) return std::unexpected(color.error());
    auto depth = device.create_texture({.width = 16, .height = 16, .format = rhi::Format::D32_FLOAT, .render_target = true,
                                        .debug_name = "effekseer_prewarm_depth"});
    if (!depth) {
        device.destroy_texture(*color);
        return std::unexpected(depth.error());
    }
    std::vector<Effekseer::Handle> handles;
    for (const auto& fx : e.effects) handles.push_back(e.manager->Play(fx, 0.0f, 0.0f, 0.0f));
    Effekseer::Manager::UpdateParameter up;
    up.DeltaFrame = 1.0f;
    for (int i = 0; i < 12; ++i) e.manager->Update(up);
    PbrCameraData cam;
    cam.view = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, -6, 1};          // eye (0, 1, 6) looking down -Z
    cam.proj = {1.732f, 0, 0, 0, 0, 1.732f, 0, 0, 0, 0, 0, -1, 0, 0, 0.1f, 0}; // 60 deg, infinite reversed Z
    cam.position = {0.0f, 1.0f, 6.0f};
    cam.width = 16;
    cam.height = 16;
    Result<void> run = {};
    auto cmd = device.create_command_list();
    if (!cmd) {
        run = std::unexpected(cmd.error());
    } else {
        const std::array<rhi::NativeTextureAccess, 2> access{
            rhi::NativeTextureAccess{.texture = *color, .use = rhi::NativeTextureUse::RenderTarget},
            rhi::NativeTextureAccess{.texture = *depth, .use = rhi::NativeTextureUse::DepthRead}};
        (*cmd)->begin();
        (*cmd)->execute_native("effekseer_prewarm", access, [this, cam](const rhi::NativeCommandContext& n) { draw(n.command_buffer, n.textures, cam); });
        (*cmd)->end();
        run = device.submit(**cmd);
        device.wait_idle();
    }
    for (Effekseer::Handle h : handles) e.manager->StopEffect(h);
    e.manager->Update(Effekseer::Manager::UpdateParameter{});
    for (const auto& [k, fb] : e.framebuffers) vkDestroyFramebuffer(e.device, fb, nullptr);
    e.framebuffers.clear();
    device.destroy_texture(*depth);
    device.destroy_texture(*color);
    if (!run) return std::unexpected(run.error());
    const u32 after = static_cast<u32>(LlgiAccess::pipelines(*static_cast<EffekseerRendererLLGI::RendererImplemented*>(e.renderer.Get())));
    stats_.frames = 0;
    stats_.record_ms = 0.0;
    stats_.prewarm_pipelines = after;
    return after - before;
}

void Backend::release_effects() {
    if (!native_) return;
    native_->manager->StopAllEffects();
    playing_.clear();
    playing_effect_.clear();
    stats_.playing = 0;
}

EffekseerStats Backend::stats() const noexcept {
    EffekseerStats s = stats_;
    s.heap_bytes = heap_bytes();
    s.heap_peak_bytes = heap_peak_bytes();
    return s;
}

void Backend::destroy(rhi::IRhiDevice& device) {
    if (!native_) return;
    device.wait_idle();
    Native& e = *native_;
    playing_.clear();
    playing_effect_.clear();
    e.effects.clear();
    if (e.manager) e.manager->StopAllEffects();
    e.manager.Reset();
    e.command_list.Reset();
    e.memory_pool.Reset();
    e.renderer.Reset();
    for (auto& [k, fb] : e.framebuffers) vkDestroyFramebuffer(e.device, fb, nullptr);
    if (e.render_pass) vkDestroyRenderPass(e.device, e.render_pass, nullptr);
    if (e.transfer_pool) vkDestroyCommandPool(e.device, e.transfer_pool, nullptr);
    native_.reset();
    effect_index_.clear();
    stats_ = {};
}

} // namespace yr::render::effekseer_detail

#endif // YR_HAS_EFFEKSEER
