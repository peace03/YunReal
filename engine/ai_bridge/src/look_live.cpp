#include "look_live.hpp"

#include "mcp_asset_internal.hpp"

#include "yunreal/ecs/scene_codec.hpp"

namespace yr::ai_bridge::look_live {

namespace {

[[nodiscard]] Result<ecs::SceneDocument> live_document(const ecs::World& world) {
    auto json = ecs::save_scene_json(world);
    if (!json) {
        return std::unexpected(json.error());
    }
    return ecs::parse_scene_document(*json);
}

[[nodiscard]] Result<void> replace_entities(const McpEngineHooks& hooks, const std::string& entities_json) {
    auto patched = hooks.patch_live_scene(R"([{"op":"replace","path":"/entities","value":)" +
                                          entities_json + "}]");
    if (!patched) {
        return std::unexpected(patched.error());
    }
    return {};
}

} // namespace

Result<scene::LookPresetRegistry> load_registry(const McpEngineHooks& hooks,
                                                const std::filesystem::path& scene_dir,
                                                const std::string& pack_path) {
    auto registry = scene::LookPresetRegistry::with_builtins();
    if (pack_path.empty()) {
        return registry;
    }
    auto path = asset_tools_detail::checked_path(hooks, scene_dir, pack_path, {".json"}, "look_pack_path");
    if (!path) {
        return std::unexpected(path.error());
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(*path, ec);
    if (ec || size > scene::kMaxLookPackBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "look_pack_path is missing or larger than 256 KiB.");
    }
    auto text = asset_tools_detail::read_file(*path);
    if (!text) {
        return std::unexpected(text.error());
    }
    if (auto added = registry.load_pack_json(*text); !added) {
        return std::unexpected(added.error());
    }
    return registry;
}

Result<std::string> live_entities_json(const ecs::World& world, const McpEngineHooks& hooks) {
    if (hooks.snapshot_entities) {
        return hooks.snapshot_entities();
    }
    auto doc = live_document(world);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    std::string out;
    if (glz::write_json(doc->entities, out)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize the live scene entities.");
    }
    return out;
}

Result<std::unique_ptr<LookSession>> LookSession::begin(ecs::World& world,
                                                        const McpEngineHooks& hooks,
                                                        const std::filesystem::path& scene_dir,
                                                        const LookRequest& request) {
    if (!hooks.patch_live_scene) {
        return make_error(ErrorCode::NotImplemented, "look_preset requires the live scene patch hook.");
    }
    auto registry = load_registry(hooks, scene_dir, request.pack_path);
    if (!registry) {
        return std::unexpected(registry.error());
    }
    auto delta = scene::resolve_look(*registry, request.preset, request.overrides_json);
    if (!delta) {
        return std::unexpected(delta.error());
    }
    auto before = live_entities_json(world, hooks);
    auto doc = live_document(world);
    if (!before || !doc) {
        return std::unexpected(!before ? before.error() : doc.error());
    }
    auto report = scene::apply_look(*doc, *delta);
    if (!report) {
        return std::unexpected(report.error());
    }
    std::string after;
    if (glz::write_json(doc->entities, after)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize the look-applied entities.");
    }
    std::unique_ptr<LookSession> session(new LookSession(world, hooks));
    session->before_ = std::move(*before);
    session->report_ = std::move(*report);
    session->armed_ = true; // from here on a failed patch is also rolled back
    if (auto r = replace_entities(hooks, after); !r) {
        return std::unexpected(r.error());
    }
    return session;
}

bool LookSession::restore() {
    if (!armed_) {
        return false;
    }
    armed_ = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        (void)replace_entities(hooks_, before_);
        const auto now = live_entities_json(world_, hooks_);
        if (now && *now == before_) {
            return true;
        }
    }
    return false;
}

Result<scene::LookApplyReport> apply_permanently(ecs::World& world,
                                                 const McpEngineHooks& hooks,
                                                 const std::filesystem::path& scene_dir,
                                                 const LookRequest& request) {
    if (!hooks.patch_live_scene) {
        return make_error(ErrorCode::NotImplemented, "scene.apply_look_preset requires the live scene patch hook.");
    }
    auto registry = load_registry(hooks, scene_dir, request.pack_path);
    if (!registry) {
        return std::unexpected(registry.error());
    }
    auto delta = scene::resolve_look(*registry, request.preset, request.overrides_json);
    auto doc = live_document(world);
    if (!delta || !doc) {
        return std::unexpected(!delta ? delta.error() : doc.error());
    }
    auto report = scene::apply_look(*doc, *delta);
    if (!report) {
        return std::unexpected(report.error());
    }
    std::string entities;
    if (glz::write_json(doc->entities, entities)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize the look-applied entities.");
    }
    if (auto r = replace_entities(hooks, entities); !r) {
        return std::unexpected(r.error());
    }
    return report;
}

} // namespace yr::ai_bridge::look_live
