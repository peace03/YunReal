#pragma once

// Applies a look preset to the live scene for the duration of a capture and puts it back.

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/scene/look_preset.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace yr::ai_bridge::look_live {

struct LookRequest {
    std::string preset;
    std::string overrides_json; ///< partial LookDelta object, may be empty
    std::string pack_path;      ///< optional JSON pack of extra presets
};

/// Built-in presets plus the (confined) pack file, if any.
[[nodiscard]] Result<scene::LookPresetRegistry> load_registry(const McpEngineHooks& hooks,
                                                              const std::filesystem::path& scene_dir,
                                                              const std::string& pack_path);

/// Live scene entities as JSON (hook or the world), the unit of look restore comparison.
[[nodiscard]] Result<std::string> live_entities_json(const ecs::World& world, const McpEngineHooks& hooks);

/// The live scene with the look applied. Destroying (or restore()) puts the entities back and
/// verifies that the scene equals the snapshot taken before the look.
class LookSession {
public:
    /// Requires hooks.patch_live_scene.
    [[nodiscard]] static Result<std::unique_ptr<LookSession>> begin(
        ecs::World& world,
        const McpEngineHooks& hooks,
        const std::filesystem::path& scene_dir,
        const LookRequest& request);

    LookSession(const LookSession&) = delete;
    LookSession& operator=(const LookSession&) = delete;
    ~LookSession() { (void)restore(); }

    /// Idempotent. True when the live scene again equals the snapshot.
    bool restore();
    [[nodiscard]] const scene::LookApplyReport& report() const noexcept { return report_; }

private:
    LookSession(ecs::World& w, const McpEngineHooks& h) : world_(w), hooks_(h) {}

    ecs::World& world_;
    const McpEngineHooks& hooks_;
    std::string before_;
    scene::LookApplyReport report_;
    bool armed_ = false;
};

/// Applies the preset permanently (scene.apply_look_preset).
[[nodiscard]] Result<scene::LookApplyReport> apply_permanently(ecs::World& world,
                                                               const McpEngineHooks& hooks,
                                                               const std::filesystem::path& scene_dir,
                                                               const LookRequest& request);

} // namespace yr::ai_bridge::look_live
