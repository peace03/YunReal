#include "editor_inspector.hpp"
#include "editor_math.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace yr::editor {

namespace {

/// The ImGui controls with their label in the fixed left column. "Radius##pl" shows "Radius"; the
/// whole string stays the ImGui id, so two components can use the same label.
namespace row {

template <typename Control>
bool labelled(const char* label, Control&& control) {
    editor_overlay::tool_style::field_label(label);
    return control(("##" + std::string(label)).c_str());
}
#define YR_LABELLED_ROW(name)                                                                       \
    template <typename... Args>                                                                     \
    bool name(const char* label, Args... args) {                                                    \
        return labelled(label, [&](const char* id) { return ImGui::name(id, args...); });            \
    }
YR_LABELLED_ROW(DragFloat)
YR_LABELLED_ROW(DragFloat3)
YR_LABELLED_ROW(DragInt)
YR_LABELLED_ROW(SliderFloat)
YR_LABELLED_ROW(ColorEdit3)
YR_LABELLED_ROW(ColorEdit4)
YR_LABELLED_ROW(Checkbox)
YR_LABELLED_ROW(Combo)
YR_LABELLED_ROW(InputText)
#undef YR_LABELLED_ROW

} // namespace row

template <typename T>
void commit_component_patch(EditorApp& app,
                            std::string_view entity_id,
                            std::string_view component_key,
                            const T& value) {
    std::string encoded;
    if (glz::write_json(value, encoded)) {
        app.set_status_message("Failed to serialize component: " + std::string(component_key));
        return;
    }
    if (auto res = app.patch_entity_component_json(entity_id, component_key, encoded); !res) {
        app.set_status_message("Patch failed: " + res.error().message);
    }
}

[[nodiscard]] flecs::entity find_entity_by_id(const ecs::World& world,
                                              std::string_view entity_id) {
    if (entity_id.empty()) {
        return {};
    }
    flecs::entity found{};
    world.raw().each([&](flecs::entity e) {
        if (found.is_valid() || !detail::is_user_scene_entity(e)) {
            return;
        }
        const char* cname = e.name().c_str();
        if (cname && entity_id == std::string_view(cname)) {
            found = e;
        }
    });
    return found;
}

bool input_text_string(const char* label, std::string& value, size_t max_len = 256) {
    std::vector<char> buf(max_len, '\0');
    const size_t copy_len = (std::min)(value.size(), max_len - 1u);
    if (copy_len > 0) {
        std::memcpy(buf.data(), value.data(), copy_len);
    }
    if (row::InputText(label, buf.data(), buf.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
        value = std::string(buf.data());
        return true;
    }
    return false;
}

void draw_transform_section(EditorApp& app, std::string_view eid, flecs::entity e) {
    if (!e.has<ecs::Transform>() ||
        !ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ecs::Transform tr = e.get<ecs::Transform>();
    bool changed = false;
    changed |= row::DragFloat3("Position", tr.position.data(), 0.05f);
    changed |= row::DragFloat3("Rotation (deg)", tr.rotation_euler_deg.data(), 0.5f);
    changed |= row::DragFloat3("Scale", tr.scale.data(), 0.05f, 0.01f, 100.0f);
    if (changed) {
        commit_component_patch(app, eid, "Transform", tr);
    }
}

void draw_lighting_sections(EditorApp& app, std::string_view eid, flecs::entity e) {
    if (e.has<ecs::DirectionalLight>() &&
        ImGui::CollapsingHeader("DirectionalLight", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::DirectionalLight dl = e.get<ecs::DirectionalLight>();
        bool changed = false;
        changed |= row::ColorEdit3("Sun Color", dl.color.data());
        changed |= row::DragFloat("Intensity (lux)", &dl.intensity_lux, 500.0f, 0.0f, 500000.0f);
        changed |= row::Checkbox("Cast Shadows##dir", &dl.cast_shadows);
        changed |= row::DragFloat("Shadow Distance (m)", &dl.shadow_max_distance, 1.0f, 0.0f, 2000.0f);
        if (changed) {
            commit_component_patch(app, eid, "DirectionalLight", dl);
        }
    }

    if (e.has<ecs::PointLight>() &&
        ImGui::CollapsingHeader("PointLight", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::PointLight pl = e.get<ecs::PointLight>();
        bool changed = false;
        changed |= row::ColorEdit3("Light Color", pl.color.data());
        changed |= row::DragFloat("Intensity (lm)", &pl.intensity_lumens, 25.0f, 0.0f, 100000.0f);
        changed |= row::DragFloat("Radius##pl", &pl.radius, 0.1f, 0.05f, 200.0f);
        if (changed) {
            commit_component_patch(app, eid, "PointLight", pl);
        }
    }
}

void draw_environment_sections(EditorApp& app, std::string_view eid, flecs::entity e) {
    if (e.has<ecs::SkyAtmosphere>() &&
        ImGui::CollapsingHeader("SkyAtmosphere", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::SkyAtmosphere sky = e.get<ecs::SkyAtmosphere>();
        bool changed = false;
        changed |= row::DragFloat("Sun Intensity", &sky.sun_intensity, 0.2f, 0.0f, 100.0f);
        changed |= row::DragFloat3("Rayleigh", sky.rayleigh_scattering.data(), 1e-6f, 0.0f, 1e-3f,
                                     "%.7f");
        changed |= row::DragFloat("Mie Scattering", &sky.mie_scattering, 1e-6f, 0.0f, 1e-3f,
                                    "%.7f");
        changed |= row::SliderFloat("Mie Anisotropy", &sky.mie_anisotropy, 0.0f, 0.99f);
        changed |= row::DragFloat("Planet Radius (km)", &sky.planet_radius_km, 10.0f, 100.0f,
                                    50000.0f);
        changed |= row::DragFloat("Atmosphere Height (km)", &sky.atmosphere_height_km, 1.0f, 1.0f,
                                    500.0f);
        changed |= row::SliderFloat("Ozone Density", &sky.ozone_density, 0.0f, 4.0f);
        if (changed) {
            commit_component_patch(app, eid, "SkyAtmosphere", sky);
        }
    }

    if (e.has<ecs::PostProcessVolume>() &&
        ImGui::CollapsingHeader("PostProcessVolume", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::PostProcessVolume pp = e.get<ecs::PostProcessVolume>();
        bool changed = false;
        changed |= row::Checkbox("Bloom Enabled", &pp.bloom_enabled);
        changed |= row::SliderFloat("Bloom Intensity", &pp.bloom_intensity, 0.0f, 2.0f);
        changed |= row::DragFloat("Bloom Threshold", &pp.bloom_threshold, 0.05f, 0.0f, 20.0f);
        changed |= row::Checkbox("TAA Enabled", &pp.taa_enabled);
        changed |= row::SliderFloat("Exposure (EV)", &pp.exposure_ev, -6.0f, 6.0f);
        changed |= row::Checkbox("Volumetric Fog", &pp.volumetric_fog_enabled);
        changed |= row::DragFloat("Fog Density", &pp.fog_density, 0.001f, 0.0f, 1.0f, "%.4f");
        changed |= row::SliderFloat("Fog Anisotropy", &pp.fog_anisotropy, -0.9f, 0.9f);
        changed |= row::DragFloat("GTAO Radius", &pp.gtao_radius, 0.05f, 0.05f, 10.0f);
        changed |= row::SliderFloat("GTAO Intensity", &pp.gtao_intensity, 0.0f, 3.0f);
        changed |= row::DragFloat("Fog Max Distance", &pp.fog_max_distance, 1.0f, 1.0f, 5000.0f, "%.0f");
        changed |= row::DragFloat("Fog Height Falloff", &pp.fog_height_falloff, 0.001f, 0.0f, 1.0f, "%.4f");
        changed |= row::DragFloat("Fog Base Height", &pp.fog_base_height, 0.1f, -1000.0f, 1000.0f);
        changed |= row::SliderFloat("Aerial Perspective", &pp.aerial_perspective_strength, 0.0f, 4.0f);
        changed |= row::SliderFloat("Tonemap Contrast", &pp.tonemap_contrast, 0.5f, 2.0f);
        changed |= row::SliderFloat("Tonemap Saturation", &pp.tonemap_saturation, 0.0f, 2.0f);
        {
            constexpr std::array<const char*, 2> kLooks = {"Default", "Punchy"};
            int look = pp.tonemap_look == 1u ? 1 : 0;
            if (row::Combo("Tonemap Look", &look, kLooks.data(), static_cast<int>(kLooks.size()))) {
                pp.tonemap_look = static_cast<u32>(look);
                changed = true;
            }
        }
        if (changed) {
            commit_component_patch(app, eid, "PostProcessVolume", pp);
        }
    }
}

void draw_physics_sections(EditorApp& app, std::string_view eid, flecs::entity e) {
    if (e.has<ecs::RigidBody>() &&
        ImGui::CollapsingHeader("RigidBody", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::RigidBody rb = e.get<ecs::RigidBody>();
        bool changed = false;
        constexpr std::array<const char*, 3> kMotionTypes = {"static", "kinematic", "dynamic"};
        int motion_idx = 2;
        for (int i = 0; i < 3; ++i) {
            if (rb.motion_type == kMotionTypes[static_cast<usize>(i)]) {
                motion_idx = i;
                break;
            }
        }
        if (row::Combo("Motion Type", &motion_idx, kMotionTypes.data(), 3)) {
            rb.motion_type = kMotionTypes[static_cast<usize>(motion_idx)];
            changed = true;
        }
        changed |= row::DragFloat("Mass", &rb.mass, 0.1f, 0.0f, 10000.0f);
        changed |= row::SliderFloat("Linear Damping", &rb.linear_damping, 0.0f, 5.0f);
        changed |= row::SliderFloat("Angular Damping", &rb.angular_damping, 0.0f, 5.0f);
        changed |= row::DragFloat("Gravity Factor", &rb.gravity_factor, 0.05f, -5.0f, 5.0f);
        changed |= row::Checkbox("Allow Sleeping", &rb.allow_sleeping);
        if (changed) {
            commit_component_patch(app, eid, "RigidBody", rb);
        }
    }

    if (e.has<ecs::Collider>() &&
        ImGui::CollapsingHeader("Collider", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::Collider col = e.get<ecs::Collider>();
        bool changed = false;
        constexpr std::array<const char*, 3> kShapes = {"box", "sphere", "capsule"};
        int shape_idx = 0;
        for (int i = 0; i < 3; ++i) {
            if (col.shape == kShapes[static_cast<usize>(i)]) {
                shape_idx = i;
                break;
            }
        }
        if (row::Combo("Shape", &shape_idx, kShapes.data(), 3)) {
            col.shape = kShapes[static_cast<usize>(shape_idx)];
            changed = true;
        }
        changed |= row::DragFloat3("Half Extents", col.half_extents.data(), 0.05f, 0.01f, 100.0f);
        changed |= row::DragFloat("Radius##col", &col.radius, 0.05f, 0.01f, 100.0f);
        changed |= row::DragFloat("Height##col", &col.height, 0.05f, 0.01f, 100.0f);
        changed |= row::SliderFloat("Friction", &col.friction, 0.0f, 2.0f);
        changed |= row::SliderFloat("Restitution", &col.restitution, 0.0f, 1.0f);
        changed |= row::Checkbox("Is Trigger", &col.is_trigger);
        if (changed) {
            commit_component_patch(app, eid, "Collider", col);
        }
    }
}

void draw_vfx_audio_anim_sections(EditorApp& app, std::string_view eid, flecs::entity e) {
    if (e.has<ecs::ParticleEmitter>() &&
        ImGui::CollapsingHeader("ParticleEmitter", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::ParticleEmitter pe = e.get<ecs::ParticleEmitter>();
        bool changed = false;
        changed |= row::Checkbox("Enabled##pe", &pe.enabled);
        changed |= row::DragFloat("Rate / sec", &pe.rate_per_sec, 1.0f, 0.0f, 10000.0f);
        changed |= row::DragFloat("Lifetime (s)", &pe.lifetime_sec, 0.05f, 0.01f, 30.0f);
        changed |= row::DragFloat("Start Speed", &pe.start_speed, 0.05f, 0.0f, 100.0f);
        changed |= row::DragFloat("Start Size", &pe.start_size, 0.01f, 0.005f, 10.0f);
        changed |= row::ColorEdit4("Start Color", pe.start_color.data());
        changed |= row::DragFloat3("Gravity##pe", pe.gravity.data(), 0.1f);
        int max_p = static_cast<int>(pe.max_particles);
        if (row::DragInt("Max Particles", &max_p, 32.0f, 16, 65536)) {
            pe.max_particles = static_cast<u32>((std::max)(16, max_p));
            changed = true;
        }
        if (changed) {
            commit_component_patch(app, eid, "ParticleEmitter", pe);
        }
    }

    if (e.has<ecs::AudioSource>() &&
        ImGui::CollapsingHeader("AudioSource", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::AudioSource as = e.get<ecs::AudioSource>();
        bool changed = false;
        changed |= input_text_string("Clip##audio", as.clip);
        changed |= row::SliderFloat("Volume", &as.volume, 0.0f, 2.0f);
        changed |= row::SliderFloat("Pitch", &as.pitch, 0.25f, 4.0f);
        changed |= row::Checkbox("Looping##audio", &as.looping);
        changed |= row::Checkbox("Play On Start", &as.play_on_start);
        changed |= row::Checkbox("Spatial", &as.spatial);
        changed |= row::DragFloat("Min Distance", &as.min_distance, 0.1f, 0.01f, 500.0f);
        changed |= row::DragFloat("Max Distance", &as.max_distance, 0.5f, 0.1f, 2000.0f);
        if (changed) {
            commit_component_patch(app, eid, "AudioSource", as);
        }
    }

    if (e.has<ecs::AnimationPlayer>() &&
        ImGui::CollapsingHeader("AnimationPlayer", ImGuiTreeNodeFlags_DefaultOpen)) {
        ecs::AnimationPlayer ap = e.get<ecs::AnimationPlayer>();
        bool changed = false;
        changed |= input_text_string("Skeleton", ap.skeleton);
        changed |= input_text_string("Clip##anim", ap.clip);
        changed |= row::DragFloat("Speed", &ap.speed, 0.05f, 0.0f, 10.0f);
        changed |= row::DragFloat("Time (s)", &ap.time_sec, 0.01f, 0.0f, 1000.0f);
        changed |= row::Checkbox("Looping##anim", &ap.looping);
        changed |= row::Checkbox("Playing##anim", &ap.playing);
        if (changed) {
            commit_component_patch(app, eid, "AnimationPlayer", ap);
        }
    }
}

void draw_additional_sections(EditorApp& app, std::string_view eid, flecs::entity e) {
    if (e.has<ecs::Camera>() && ImGui::CollapsingHeader("Camera")) {
        ecs::Camera cam = e.get<ecs::Camera>();
        bool changed = false;
        changed |= row::SliderFloat("FOV (deg)", &cam.fov_deg, 15.0f, 120.0f);
        changed |= row::DragFloat("Near Plane", &cam.near_plane, 0.01f, 0.01f, 10.0f);
        changed |= row::DragFloat("Far Plane", &cam.far_plane, 1.0f, 10.0f, 10000.0f);
        changed |= row::Checkbox("Primary", &cam.primary);
        static constexpr std::array<const char*, 3> kProjections{"perspective", "orthographic", "isometric"};
        int projection = cam.projection == "orthographic" ? 1 : cam.projection == "isometric" ? 2 : 0;
        if (row::Combo("Projection", &projection, kProjections.data(), static_cast<int>(kProjections.size()))) {
            cam.projection = kProjections[static_cast<usize>(projection)];
            changed = true;
        }
        if (projection > 0) changed |= row::DragFloat("Ortho Height (m)", &cam.ortho_height_m, 0.1f, 0.1f, 1000.0f);
        if (projection == 2) {
            changed |= row::DragFloat("Iso Yaw (deg)", &cam.iso_yaw_deg, 1.0f, -360.0f, 360.0f);
            changed |= row::DragFloat("Iso Pitch (deg)", &cam.iso_pitch_deg, 0.5f, 5.0f, 89.0f);
            changed |= input_text_string("Iso Target", cam.iso_target);
        }
        if (changed) {
            commit_component_patch(app, eid, "Camera", cam);
        }
    }

    if (e.has<ecs::MeshRenderer>() && ImGui::CollapsingHeader("MeshRenderer")) {
        ecs::MeshRenderer mr = e.get<ecs::MeshRenderer>();
        bool changed = false;
        changed |= input_text_string("Mesh", mr.mesh);
        changed |= input_text_string("Material", mr.material);
        changed |= row::Checkbox("Cast Shadows##mr", &mr.cast_shadows);
        changed |= row::Checkbox("Distance LOD##mr", &mr.lod_enabled);
        changed |= row::Checkbox("Visible", &mr.visible);
        if (changed) {
            commit_component_patch(app, eid, "MeshRenderer", mr);
        }
    }

    if (e.has<ecs::ScriptComponent>() && ImGui::CollapsingHeader("ScriptComponent")) {
        ecs::ScriptComponent sc = e.get<ecs::ScriptComponent>();
        bool changed = false;
        changed |= input_text_string("Module Path", sc.module_path);
        changed |= input_text_string("Props JSON", sc.props_json, 512);
        changed |= row::Checkbox("Enabled##sc", &sc.enabled);
        if (changed) {
            commit_component_patch(app, eid, "ScriptComponent", sc);
        }
    }

    if (e.has<ecs::AudioListener>() && ImGui::CollapsingHeader("AudioListener")) {
        ecs::AudioListener al = e.get<ecs::AudioListener>();
        bool changed = false;
        changed |= row::Checkbox("Active##al", &al.active);
        changed |= row::SliderFloat("Master Volume", &al.master_volume, 0.0f, 2.0f);
        if (changed) {
            commit_component_patch(app, eid, "AudioListener", al);
        }
    }
}

} // namespace

void draw_component_inspector_panel(EditorApp& app) {
    if (!ImGui::Begin("Component Inspector")) {
        ImGui::End();
        return;
    }

    const std::string& eid = app.selected_entity_id();
    if (eid.empty()) {
        ImGui::TextDisabled("No entity selected.");
        ImGui::End();
        return;
    }

    flecs::entity entity = find_entity_by_id(app.runtime().world(), eid);
    if (!entity.is_valid()) {
        ImGui::TextDisabled("Selected entity '%s' is no longer present.", eid.c_str());
        ImGui::End();
        return;
    }

    ImGui::Text("Entity ID: %s", eid.c_str());
    if (entity.has<ecs::Name>()) {
        const auto& n = entity.get<ecs::Name>();
        if (!n.value.empty()) {
            ImGui::Text("Display Name: %s", n.value.c_str());
        }
    }
    if (flecs::entity prefab = entity.target(flecs::IsA); prefab.is_valid()) {
        ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Prefab (IsA): %s",
                           prefab.name().c_str());
    }
    ImGui::Separator();

    // A committed edit (scene.patch) rebuilds the entity, so the handle is stale afterwards:
    // look it up again between sections instead of reading components through a dead handle.
    using Section = void (*)(EditorApp&, std::string_view, flecs::entity);
    const Section sections[] = {draw_transform_section,        draw_lighting_sections,
                                draw_environment_sections,     draw_physics_sections,
                                draw_vfx_audio_anim_sections,  draw_additional_sections};
    for (const Section section : sections) {
        section(app, eid, entity);
        entity = find_entity_by_id(app.runtime().world(), eid);
        if (!entity.is_valid()) {
            break;
        }
    }

    ImGui::End();
}

} // namespace yr::editor
