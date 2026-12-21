// Item 214 (Phase E4): Effekseer runtime spike (see effekseer_effects.hpp). The real backend is
// compiled only with YR_ENABLE_EFFEKSEER (YR_HAS_EFFEKSEER); the stub keeps the API linkable.

#include "yunreal/render/effekseer_effects.hpp"

#include <algorithm>
#include <cctype>

#if YR_HAS_EFFEKSEER
#include "effekseer_backend.hpp"
#endif

namespace yr::render {

bool is_effekseer_effect_path(std::string_view path) noexcept {
    const auto ends_with = [&](std::string_view ext) {
        if (path.size() < ext.size()) return false;
        const std::string_view tail = path.substr(path.size() - ext.size());
        return std::ranges::equal(tail, ext, [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
    };
    return ends_with(".efkefc") || ends_with(".efk");
}

#if YR_HAS_EFFEKSEER

struct EffekseerEffects::Impl : effekseer_detail::Backend {};

bool EffekseerEffects::available() noexcept { return true; }

#else

struct EffekseerEffects::Impl {};

bool EffekseerEffects::available() noexcept { return false; }

#endif

EffekseerEffects::EffekseerEffects() : impl_(std::make_unique<Impl>()) {}
EffekseerEffects::~EffekseerEffects() = default;

#if YR_HAS_EFFEKSEER

Result<void> EffekseerEffects::initialize(rhi::IRhiDevice& device, const EffekseerEffectsDesc& desc) { return impl_->initialize(device, desc); }
Result<void> EffekseerEffects::preload(const std::string& path) { return impl_->load(path).transform([](auto) {}); }
Result<bool> EffekseerEffects::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera, std::span<const EffekseerInstance> instances,
                                                 f32 dt) {
    return impl_->register_with_rdg(graph, camera, instances, dt);
}
Result<u32> EffekseerEffects::prewarm(rhi::IRhiDevice& device) { return impl_->prewarm(device); }
void EffekseerEffects::release_effects() { impl_->release_effects(); }
EffekseerStats EffekseerEffects::stats() const noexcept { return impl_->stats(); }
bool EffekseerEffects::initialized() const noexcept { return impl_->ready(); }
void EffekseerEffects::destroy(rhi::IRhiDevice& device) { impl_->destroy(device); }

#else

namespace {
[[nodiscard]] std::unexpected<Error> unsupported() {
    return make_error(ErrorCode::UnsupportedFeature, "Effekseer is not built in (configure with -DYR_ENABLE_EFFEKSEER=ON).");
}
} // namespace

Result<void> EffekseerEffects::initialize(rhi::IRhiDevice&, const EffekseerEffectsDesc&) { return unsupported(); }
Result<void> EffekseerEffects::preload(const std::string&) { return unsupported(); }
Result<bool> EffekseerEffects::register_with_rdg(RenderGraph&, const PbrCameraData&, std::span<const EffekseerInstance>, f32) {
    return unsupported();
}
Result<u32> EffekseerEffects::prewarm(rhi::IRhiDevice&) { return unsupported(); }
void EffekseerEffects::release_effects() {}
EffekseerStats EffekseerEffects::stats() const noexcept { return {}; }
bool EffekseerEffects::initialized() const noexcept { return false; }
void EffekseerEffects::destroy(rhi::IRhiDevice&) {}

#endif

} // namespace yr::render
