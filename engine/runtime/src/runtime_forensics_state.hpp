// Item 205 (Phase D1-c): forensics runtime state shared by runtime_forensics*.cpp (PHASE3 only).
#pragma once

#include "runtime_internal.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/forensics/forensic_renderer.hpp"
#include "yunreal/forensics/fracture.hpp"
#include "yunreal/forensics/pose_cache.hpp"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::runtime {

namespace forensics_detail {

/// Track id of a debris shard (entity id and shard index never collide with entity ids: high bit).
[[nodiscard]] inline u64 shard_track_id(u64 entity, u32 shard) noexcept {
    return 0x8000000000000000ull | (entity << 12u) | shard;
}

} // namespace forensics_detail

struct EngineRuntime::Impl::ForensicsRuntime {
    rhi::IRhiDevice* device = nullptr;
    /// Owned through a pointer: a level swap hands the compiled pipelines to the next level.
    std::unique_ptr<forensics::ForensicRenderer> renderer = std::make_unique<forensics::ForensicRenderer>();
    bool renderer_failed = false;
    std::string error;
    forensics::ForensicPassStats pass_stats;
    asset::MsdfAtlas atlas;
    f64 atlas_ms = 0.0;
    f64 init_ms = 0.0;
    f32 last_adapt_time = -1.0f; ///< scan wave clock (adapt_time_seconds at the previous frame)

    // Timeline (keyframe pose cache).
    forensics::PoseCache cache;
    bool has_timeline = false;
    f32 cfg_hz = -1.0f;
    f32 cfg_duration = -1.0f;
    bool key_open = false;     ///< this render frame records a keyframe
    bool scrubbing = false;
    f32 sample_time = 0.0f;    ///< absolute (sim time) of the scrubbed pose
    f64 scrub_us = 0.0;        ///< CPU: sampling every track this frame (rigid + characters + shards)
    f64 scrub_us_max = 0.0;
    f64 record_us = 0.0;       ///< CPU: recording this frame's keyframe
    u64 scrub_frames = 0;
    struct Override {
        u64 entity = 0;
        ecs::Transform live{};
    };
    std::vector<Override> overrides;

    // Destruction.
    struct Shard {
        physics::BodyHandle body{};
        std::array<f32, 16> prev{};
        bool has_prev = false;
    };
    struct Destruct {
        std::string signature;     ///< inputs of the fracture (rebuilt when they change)
        std::optional<forensics::FractureResult> fracture;
        rhi::BufferHandle vb, ib;
        std::string shape_prefix;  ///< physics convex shape keys "<prefix><i>"
        bool shapes_ready = false;
        bool broken = false;
        bool hid_mesh = false;
        std::vector<Shard> shards;
        render::PbrMaterialData material{};
        f64 fracture_ms = 0.0;     ///< last fracture (load time for prefracture, break frame for runtime)
        f64 break_ms = 0.0;        ///< CPU of the break frame (runtime fracture + uploads + bodies)
        f32 break_time = 0.0f;
        u64 seen = 0;
    };
    std::unordered_map<u64, Destruct> destructs;
    f64 debris_ms = 0.0;           ///< CPU this frame: shard poses + draws (+ recording)
    f64 debris_ms_max = 0.0;
    u32 shards_drawn = 0;
    u64 frame = 0;
    std::vector<Mat4> palette_scratch;

    void retire(Destruct& d) {
        for (auto* b : {&d.vb, &d.ib}) {
            if (b->is_valid()) device->destroy_buffer(*b);
            *b = {};
        }
    }
    ~ForensicsRuntime() {
        if (!device) return;
        device->wait_idle();
        for (auto& [id, d] : destructs) retire(d);
        if (renderer) renderer->destroy(*device);
    }
};

} // namespace yr::runtime

#endif
