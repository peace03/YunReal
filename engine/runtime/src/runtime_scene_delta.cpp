// Item 195 (Phase C2): MCP scene.save_delta / scene.load_delta. The baseline is the active scene
// file loaded into a scratch World and re-serialised (canonical form), so a delta stores only what
// play / tools changed. Nothing runs unless a tool asks for it.

#include "runtime_internal.hpp"

#include "yunreal/ecs/scene_delta.hpp"

#include <chrono>
#include <fstream>
#include <glaze/glaze.hpp>
#include <sstream>

namespace yr::runtime {

namespace scene_delta_detail { // glaze reflection needs external linkage

struct DeltaParams {
    std::string path;
};

struct DeltaResponse {
    bool ok = true;
    std::string path;
    u32 changed = 0;
    u32 added = 0;
    u32 removed = 0;
    bool settings_changed = false;
    u64 delta_bytes = 0;
    u64 full_bytes = 0;     ///< canonical full save of the live world
    u64 baseline_bytes = 0;
    f64 ms = 0.0;
};

} // namespace scene_delta_detail

namespace {

using scene_delta_detail::DeltaParams;
using scene_delta_detail::DeltaResponse;

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

[[nodiscard]] Result<std::string> read_text(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot read " + p.string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

Result<std::string> EngineRuntime::Impl::scene_delta_json(std::string_view params, bool save) {
    const auto t0 = std::chrono::steady_clock::now();
    if (!initialized) return make_error(ErrorCode::InvalidArgument, "EngineRuntime is not initialized.");
    DeltaParams p;
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(p, params); ec || p.path.empty()) {
        return make_error(ErrorCode::ParseError, "scene delta tools need {\"path\": \"...\"}");
    }
    if (active_scene_path.empty()) return make_error(ErrorCode::InvalidArgument, "No active scene file (baseline).");
    std::filesystem::path path = detail::path_from_utf8(p.path);
    if (path.is_relative()) path = active_scene_dir / path;

    // Canonical baseline: the scene file as the codec would save it right after loading.
    ecs::World scratch;
    auto base_doc = ecs::load_scene_file(scratch, active_scene_path);
    if (!base_doc) return std::unexpected(base_doc.error());
    auto baseline = ecs::save_scene_json(scratch, base_doc->settings.value_or(ecs::SceneSettings{}));
    if (!baseline) return std::unexpected(baseline.error());

    const SequencerSuspend suspend(*this); // item 239
    DeltaResponse resp{.path = p.path};
    ecs::SceneDeltaStats st{};
    if (save) {
        auto current = ecs::save_scene_json(world, active_settings);
        if (!current) return std::unexpected(current.error());
        auto delta = ecs::make_scene_delta(*baseline, *current, active_scene_path.filename().string(), &st);
        if (!delta) return std::unexpected(delta.error());
        std::error_code ec;
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) return make_error(ErrorCode::IoError, "Cannot write " + path.string());
        f.write(delta->data(), static_cast<std::streamsize>(delta->size()));
        resp.full_bytes = current->size();
    } else {
        auto delta = read_text(path);
        if (!delta) return std::unexpected(delta.error());
        auto merged = ecs::apply_scene_delta(*baseline, *delta, &st);
        if (!merged) return std::unexpected(merged.error());
        auto prev = ecs::save_scene_json(world, active_settings);
        if (!prev) return std::unexpected(prev.error());
        release_narrative(); // else the same graph key would keep the live progress over the saved one
        auto res = activate_scene(active_scene_path, [&](ecs::World& w) { return ecs::load_scene_json(w, *merged); });
        if (!res) {
            (void)activate_scene(active_scene_path, [&](ecs::World& w) { return ecs::load_scene_json(w, *prev); });
            return std::unexpected(res.error());
        }
        resp.full_bytes = merged->size();
    }
    resp.changed = st.changed;
    resp.added = st.added;
    resp.removed = st.removed;
    resp.settings_changed = st.settings_changed;
    resp.delta_bytes = st.delta_bytes;
    resp.baseline_bytes = baseline->size();
    resp.ms = ms_since(t0);
    std::string out;
    if (glz::write_json(resp, out)) return make_error(ErrorCode::ParseError, "Failed to serialize scene delta response.");
    return out;
}

} // namespace yr::runtime
