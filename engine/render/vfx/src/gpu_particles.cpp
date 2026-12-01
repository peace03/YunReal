#include "yunreal/render/gpu_particles.hpp"

namespace yr::render {

// Wave 2 (p3-anim-vfx) replaces these stubs with the real compute particle passes.
struct GpuParticles::Impl {
    GpuParticlesDesc desc;
    GpuParticleStats stats;
};

namespace {
std::unexpected<Error> stub_error() {
    return make_error(ErrorCode::NotImplemented, "GpuParticles is a Phase 3 Stage 1 stub.");
}
} // namespace

GpuParticles::GpuParticles() : impl_(std::make_unique<Impl>()) {}
GpuParticles::~GpuParticles() = default;
GpuParticles::GpuParticles(GpuParticles&&) noexcept = default;
GpuParticles& GpuParticles::operator=(GpuParticles&&) noexcept = default;

Result<void> GpuParticles::initialize(rhi::IRhiDevice&, const GpuParticlesDesc& desc) {
    impl_->desc = desc;
    return {};
}
Result<void> GpuParticles::register_with_rdg(RenderGraph&,
                                             const PbrCameraData&,
                                             std::span<const GpuParticleEmitter>,
                                             f32) {
    return stub_error();
}
GpuParticleStats GpuParticles::stats() const noexcept { return impl_->stats; }
void GpuParticles::destroy(rhi::IRhiDevice&) {}

} // namespace yr::render
