// PortraitPerson components: after the scene's frame, every person is drawn by the portrait renderer with the same camera
// and composited over final_ldr. Each person has its own pool, so that its temporal history is its own.
// Not connected: the persons take the DirectionalLight only (no GI, shadows or reflections of the scene), throw no shadow
// into it, and scene geometry hides a person only as a whole depth plane in front of the body.
#include "runtime_internal.hpp"

#include "yunreal/ecs/transform_math.hpp"
#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/render/portrait/portrait_renderer.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <map>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

struct EngineRuntime::Impl::PortraitRuntime {
    struct Person {
        std::string key; ///< what it was created from
        std::shared_ptr<render::PortraitPool> pool;
        std::unique_ptr<render::PortraitRenderer> renderer;
    };
    std::map<u64, Person> persons; ///< by entity
};

void EngineRuntime::Impl::PortraitRuntimeDeleter::operator()(PortraitRuntime* p) const noexcept { delete p; }

Result<void> EngineRuntime::Impl::composite_portraits(const glm::vec3& eye, const glm::mat4& view, const glm::mat4& proj) {
    if (world.raw().count<ecs::PortraitPerson>() == 0) {
        if (portraits) {
            device->wait_idle();
            portraits.reset();
        }
        return {};
    }
    struct Placed {
        u64 id;
        ecs::Transform transform;
        ecs::PortraitPerson person;
    };
    std::vector<Placed> placed;
    world.raw().each([&](flecs::entity e, const ecs::Transform& t, const ecs::PortraitPerson& p) { placed.push_back({e.id(), t, p}); });
    Vec3 to_light(0.0f, 0.0f, 1.0f), colour(1.0f);
    f32 lux = 0.0f;
    world.raw().each([&](const ecs::Transform& t, const ecs::DirectionalLight& light) {
        to_light = Vec3(ecs::euler_yxz_deg_to_mat4(t.rotation_euler_deg) * Vec4(0.0f, 0.0f, 1.0f, 0.0f));
        colour = {light.color[0], light.color[1], light.color[2]};
        lux = light.intensity_lux;
    });

    const auto target = resolve_aov_texture("final_ldr"), depth = resolve_aov_texture("depth");
    if (!target.is_valid() || !depth.is_valid()) return make_error(ErrorCode::NotFound, "PortraitPerson: the frame has no final_ldr or depth.");
    const Vec3 forward = -Vec3(view[0][2], view[1][2], view[2][2]);
    if (!portraits) portraits.reset(new PortraitRuntime());

    // Far persons first, so that near ones cover them.
    const auto distance = [&](const Placed& p) {
        return glm::dot(Vec3(p.transform.position[0], p.transform.position[1], p.transform.position[2]) - eye, forward);
    };
    std::ranges::sort(placed, [&](const Placed& a, const Placed& b) { return distance(a) > distance(b); });
    for (const Placed& p : placed) {
        const std::string key = p.person.pool + '|' + p.person.person + '|' + (p.person.hair ? "h" : "") + '|' + std::to_string(config.width) + 'x' + std::to_string(config.height);
        auto& slot = portraits->persons[p.id];
        if (slot.key != key) {
            device->wait_idle();
            slot = {};
            auto pool = render::PortraitPool::create(*device, {.package = p.person.pool, .shader_dir = p.person.shaders, .width = config.width,
                                                               .height = config.height});
            if (!pool) return std::unexpected(pool.error());
            auto renderer = render::PortraitRenderer::create(*pool, {.person = p.person.person, .hair = p.person.hair});
            if (!renderer) return std::unexpected(renderer.error());
            slot = {.key = key, .pool = std::move(*pool), .renderer = std::move(*renderer)};
        }
        auto& person = *slot.renderer;
        const Vec3 feet(p.transform.position[0], p.transform.position[1], p.transform.position[2]);
        const f32 yaw = glm::radians(p.transform.rotation_euler_deg[1]);
        const Mat3 to_local = Mat3(glm::rotate(Mat4(1.0f), -yaw, Vec3(0.0f, 1.0f, 0.0f)));
        const f32 height = -person.foot_height();
        render::PortraitView shot;
        shot.eye = to_local * (eye - feet) + Vec3(0.0f, -height, 0.0f);
        shot.forward = glm::normalize(to_local * forward);
        shot.tan_half_fov = 1.0f / std::abs(proj[1][1]);
        shot.focus_distance = std::max(0.1f, glm::length(shot.eye));
        shot.aperture = 0.0f;
        shot.backdrop = 0.0f;
        shot.head_pose = person.rest_pose();
        shot.matte = true;
        if (lux > 0.0f) render::set_main_light(shot, to_local * to_light, colour, lux);

        auto cmd = device->create_command_list();
        if (!cmd) return std::unexpected(cmd.error());
        (*cmd)->begin();
        if (auto r = person.record(**cmd, shot); !r) return r;
        // Scene surfaces nearer than the front of the body hide the person (reverse Z).
        const f32 front = std::max(0.05f, glm::dot(feet + Vec3(0.0f, 0.6f * height, 0.0f) - eye, forward) - 0.35f);
        const glm::vec4 clip = proj * glm::vec4(0.0f, 0.0f, -front, 1.0f);
        if (auto r = person.composite(**cmd, target, rhi::Format::RGBA8_UNORM, depth, clip.z / clip.w); !r) return r;
        (*cmd)->end();
        if (auto r = device->submit(**cmd); !r) return r;
    }
    return {};
}

#else

struct EngineRuntime::Impl::PortraitRuntime {};
void EngineRuntime::Impl::PortraitRuntimeDeleter::operator()(PortraitRuntime*) const noexcept {}
Result<void> EngineRuntime::Impl::composite_portraits(const glm::vec3&, const glm::mat4&, const glm::mat4&) { return {}; }

#endif

} // namespace yr::runtime
