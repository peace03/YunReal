// ECR-G09 World Partition main-thread half (see runtime_streaming.hpp): cell selection around the
// primary camera, budgeted commits, ref-counted model eviction with delayed GPU destruction, and
// HLOD proxy switching.
#include "runtime_streaming.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"

#include <glaze/glaze.hpp>
#include <taskflow/taskflow.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>

namespace yr::runtime {

namespace streaming {

/// `hlod.manifest.json` (named namespace: Glaze cannot reflect internal-linkage types).
struct ManifestEntry {
    std::array<i32, 2> cell{0, 0};
    std::string hlod_mesh;
};
struct Manifest {
    std::vector<ManifestEntry> cells;
};

} // namespace streaming

namespace {

using streaming::Cell;
using streaming::CellCoord;
using streaming::CellState;
using streaming::StreamingState;

[[nodiscard]] f64 now_ms(const RuntimeConfig& config) {
    if (config.streaming_clock) {
        return config.streaming_clock();
    }
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// XZ distance from (px, pz) to the cell's square (0 inside).
[[nodiscard]] f32 cell_distance(const StreamingState& s, CellCoord c, f32 px, f32 pz) {
    const f32 size = s.cfg.cell_size_m;
    const f32 x0 = s.origin[0] + static_cast<f32>(c.first) * size;
    const f32 z0 = s.origin[2] + static_cast<f32>(c.second) * size;
    const f32 dx = (std::max)({x0 - px, 0.0f, px - (x0 + size)});
    const f32 dz = (std::max)({z0 - pz, 0.0f, pz - (z0 + size)});
    return std::sqrt(dx * dx + dz * dz);
}

constexpr f32 kMaxRadiusCells = 64.0f;
constexpr u32 kMaxDestroyDelayFrames = 3600;
constexpr f64 kMaxCoordM = 1.0e9; ///< beyond this the camera is treated as invalid (no cell math)
/// More step-only updates than a player frame has substeps (8): the host is not rendering.
constexpr u32 kMaxStepsPerRenderedFrame = 8;

/// floor(v / size) clamped to a safe i32 range (extreme / non-finite input cannot overflow the cast).
[[nodiscard]] i32 cell_index(f64 v, f64 size) {
    const f64 q = std::floor(v / size);
    if (!std::isfinite(q)) return 0;
    return static_cast<i32>(std::clamp(q, -1.0e9, 1.0e9));
}

[[nodiscard]] bool same_partition(const ecs::WorldPartition& a, const ecs::WorldPartition& b) {
    return a.cells_dir == b.cells_dir && a.cell_size_m == b.cell_size_m && a.load_radius_m == b.load_radius_m &&
           a.unload_radius_m == b.unload_radius_m && a.hlod_radius_m == b.hlod_radius_m &&
           a.commit_budget_ms == b.commit_budget_ms && a.destroy_delay_frames == b.destroy_delay_frames;
}

void warn_once(StreamingState& s, const std::string& message) {
    if (s.warned.insert(message).second) {
        log_warn("World Partition: " + message);
    }
}

} // namespace

void EngineRuntime::Impl::update_streaming(bool render) {
    if (!streaming) {
        streaming = std::make_shared<StreamingState>();
    }
    StreamingState& s = *streaming;
    ++s.update_index;
    s.stats.commit_units_last_update = 0;
    s.stats.commit_ms_last_update = 0.0;

    // Evicted GPU data whose delay passed and whose last submission completed.
    const u64 completed = device ? device->completed_submission_count() : ~0ull;
    std::erase_if(s.pending, [&](const streaming::PendingDestroy& p) {
        if (device && (s.update_index < p.frame || completed < p.submission)) {
            return false;
        }
        for (const auto b : p.buffers) device->destroy_buffer(b);
        for (const auto t : p.textures) device->destroy_texture(t);
        return true;
    });

    // 1. The partition (first non-streamed WorldPartition entity) and its configuration.
    flecs::entity part{};
    ecs::WorldPartition cfg{};
    std::array<f32, 3> origin{};
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::WorldPartition& wp) {
        if (!part.is_valid() && !e.has<ecs::StreamedCell>()) {
            part = e;
            cfg = wp;
            origin = tr.position;
        }
    });
    if (!part.is_valid()) {
        if (s.configured) reset_streaming();
        return;
    }
    if (!(cfg.cell_size_m > 0.0f) || !std::isfinite(cfg.cell_size_m)) {
        warn_once(s, "cell_size_m must be positive and finite; streaming disabled.");
        return;
    }
    // Invalid radii / budget / delay fall back to safe values (one warning each); radii are capped so a
    // huge value cannot enumerate millions of cells.
    const f32 max_radius = kMaxRadiusCells * cfg.cell_size_m;
    if (!std::isfinite(cfg.load_radius_m) || cfg.load_radius_m <= 0.0f) {
        warn_once(s, "load_radius_m must be positive and finite; using 2 cells.");
        cfg.load_radius_m = 2.0f * cfg.cell_size_m;
    }
    cfg.load_radius_m = (std::min)(cfg.load_radius_m, max_radius);
    if (!std::isfinite(cfg.unload_radius_m)) {
        warn_once(s, "unload_radius_m must be finite; using load_radius_m * 1.25.");
        cfg.unload_radius_m = cfg.load_radius_m * 1.25f;
    } else if (cfg.unload_radius_m < cfg.load_radius_m) {
        warn_once(s, "unload_radius_m < load_radius_m; raised to load_radius_m.");
        cfg.unload_radius_m = cfg.load_radius_m;
    }
    cfg.unload_radius_m = (std::min)(cfg.unload_radius_m, (std::max)(max_radius, cfg.load_radius_m));
    if (!std::isfinite(cfg.hlod_radius_m) || cfg.hlod_radius_m < 0.0f) {
        warn_once(s, "hlod_radius_m must be finite and >= 0; HLOD proxies disabled.");
        cfg.hlod_radius_m = 0.0f;
    }
    if (!std::isfinite(cfg.commit_budget_ms) || cfg.commit_budget_ms < 0.0f) {
        warn_once(s, "commit_budget_ms must be finite and >= 0; using 1.5.");
        cfg.commit_budget_ms = 1.5f;
    }
    if (cfg.destroy_delay_frames > kMaxDestroyDelayFrames) {
        warn_once(s, "destroy_delay_frames too large; clamped.");
        cfg.destroy_delay_frames = kMaxDestroyDelayFrames;
    }
    if (s.configured && (s.partition != part.id() || !same_partition(cfg, s.cfg) || origin != s.origin ||
                         s.scene_dir != active_scene_dir)) {
        reset_streaming();
    }
    if (!s.configured) {
        s.configured = true;
        s.partition = part.id();
        s.cfg = cfg;
        s.origin = origin;
        s.scene_dir = active_scene_dir;
        const auto rel = detail::path_from_utf8(cfg.cells_dir);
        s.cells_dir = rel.is_absolute() ? rel : active_scene_dir / rel;
        s.manifest_bounds = false;
        if (std::ifstream ifs(s.cells_dir / "hlod.manifest.json", std::ios::binary); ifs) {
            const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            streaming::Manifest manifest;
            if (glz::read<glz::opts{.error_on_unknown_keys = false}>(manifest, text)) {
                warn_once(s, "corrupt hlod.manifest.json in " + detail::path_to_utf8(s.cells_dir));
            } else {
                s.manifest_bounds = !manifest.cells.empty();
                for (const streaming::ManifestEntry& m : manifest.cells) {
                    const CellCoord c{m.cell[0], m.cell[1]};
                    s.cells.try_emplace(c);
                    if (m.hlod_mesh.empty()) continue;
                    auto proxy = world.raw().entity(("hlod__" + streaming::cell_prefix(c)).c_str());
                    proxy.set(ecs::Transform{.position = origin});
                    proxy.set(ecs::MeshRenderer{.mesh = m.hlod_mesh, .visible = false});
                    proxy.add<ecs::StreamedCell>();
                    s.hlod[c] = {.mesh = m.hlod_mesh, .entity = proxy.id()};
                }
            }
        }
        // HLOD meshes stay resident while the partition lives: prepared like cell models.
        for (auto& [coord, h] : s.hlod) {
            if (!device || mesh_cache.contains(h.mesh)) continue;
            if (config.synchronous_streaming) {
                h.prepared = prepare_model(active_scene_dir, h.mesh, {});
            } else {
                if (!s.jobs) s.jobs = std::make_unique<JobSystem>(2);
                s.jobs->executor().silent_async([done = s.done, dir = active_scene_dir, key = h.mesh] {
                    auto m = prepare_model(dir, key, {});
                    std::scoped_lock lock(done->mutex);
                    done->hlod_models.push_back(std::move(m));
                });
            }
        }
    }

    // 2. Worker results.
    auto accept = [&](std::shared_ptr<streaming::CellPayload> p) {
        const auto it = s.cells.find(p->coord);
        if (p->generation != s.generation || it == s.cells.end() || it->second.state != CellState::Loading) {
            return; // the cell was unloaded (or the partition reset) while it loaded
        }
        Cell& c = it->second;
        if (!p->ok) {
            release_model_refs(c.model_refs); // the launch pins
            c.state = CellState::Unloaded;
            c.failed = true;
            ++s.stats.load_failures;
            warn_once(s, p->error);
            return;
        }
        if (!p->stripped.empty()) {
            std::string list;
            for (const auto& item : p->stripped) list += (list.empty() ? "" : ", ") + item;
            warn_once(s, "cell " + streaming::cell_prefix(p->coord) + " skipped components a streamed cell may not "
                                                                       "carry: " + list);
        }
        c.payload = std::move(p);
        c.state = CellState::Ready;
    };
    {
        std::vector<std::shared_ptr<streaming::CellPayload>> cells;
        std::vector<std::shared_ptr<PreparedModel>> hlods;
        {
            std::scoped_lock lock(s.done->mutex);
            cells.swap(s.done->cells);
            hlods.swap(s.done->hlod_models);
        }
        for (auto& p : cells) accept(std::move(p));
        for (auto& m : hlods) {
            for (auto& [coord, h] : s.hlod) {
                if (h.mesh == prepared_model_key(*m) && !mesh_cache.contains(h.mesh)) h.prepared = m;
            }
        }
    }

    // 3. Load what came within load_radius_m, unload what left unload_radius_m (hysteresis).
    bool have_camera = false;
    Vec3 cam{};
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::Camera& cam_cfg) {
        const bool sane = std::isfinite(tr.position[0]) && std::isfinite(tr.position[2]) &&
                          std::abs(static_cast<f64>(tr.position[0]) - origin[0]) < kMaxCoordM &&
                          std::abs(static_cast<f64>(tr.position[2]) - origin[2]) < kMaxCoordM;
        if (sane && (!have_camera || cam_cfg.primary)) {
            cam = Vec3(tr.position[0], tr.position[1], tr.position[2]);
            have_camera = true;
        }
    });
    if (have_camera) {
        for (auto& [coord, c] : s.cells) {
            if (c.state != CellState::Unloaded && cell_distance(s, coord, cam.x, cam.z) > s.cfg.unload_radius_m) {
                unload_streamed_cell(c);
            }
        }
        const f64 size = s.cfg.cell_size_m;
        const f64 r = s.cfg.load_radius_m;
        const i32 lo_x = cell_index(static_cast<f64>(cam.x) - origin[0] - r, size);
        const i32 hi_x = cell_index(static_cast<f64>(cam.x) - origin[0] + r, size);
        const i32 lo_z = cell_index(static_cast<f64>(cam.z) - origin[2] - r, size);
        const i32 hi_z = cell_index(static_cast<f64>(cam.z) - origin[2] + r, size);
        for (i32 z = lo_z; z <= hi_z; ++z) {
            for (i32 x = lo_x; x <= hi_x; ++x) {
                const CellCoord coord{x, z};
                if (cell_distance(s, coord, cam.x, cam.z) > s.cfg.load_radius_m) continue;
                Cell* c = nullptr;
                if (s.manifest_bounds) {
                    const auto it = s.cells.find(coord);
                    c = it != s.cells.end() ? &it->second : nullptr;
                } else {
                    c = &s.cells[coord];
                }
                if (c == nullptr || c->state != CellState::Unloaded || c->failed) continue;
                streaming::CellLoadRequest req{
                    .coord = coord,
                    .generation = s.generation,
                    .file = s.cells_dir / ("cell_" + std::to_string(x) + "_" + std::to_string(z) + ".yun.cell.json"),
                    .scene_dir = active_scene_dir,
                    .prepare_gpu = device != nullptr && pbr_initialized,
                };
                // Pin only models a committing / active cell references itself. Re-pinning one kept
                // alive only by another loading cell's pin would chain while launches overlap and
                // never evict it; the worker prepares those instead.
                std::unordered_set<std::string> pins;
                for (const auto& [other_coord, other] : s.cells) {
                    if (other.state == CellState::Committing || other.state == CellState::Active) {
                        pins.insert(other.model_refs.begin(), other.model_refs.end());
                    }
                }
                for (const auto& [key, model] : mesh_cache) {
                    if (!s.model_refs.contains(key) || pins.contains(key)) req.resident_models.insert(key);
                }
                for (const auto& [key, tex] : texture_cache) {
                    // A texture staged for a model still committing may yet be released: decode it.
                    if (!texture_staged(key)) req.resident_textures.insert(key);
                }
#ifdef YR_RUNTIME_HAS_PHASE3
                req.physics = physics_initialized ? &physics_world : nullptr;
#endif
                // The worker skips models resident now: pin the evictable ones until this cell
                // takes its own references, or a cell unloading meanwhile would evict them and the
                // commit would reload them on the main thread (glTF read + texture decode).
                c->model_refs.assign(pins.begin(), pins.end());
                for (const auto& key : c->model_refs) ++s.model_refs[key];
                c->state = CellState::Loading;
                if (config.synchronous_streaming) {
                    accept(streaming::load_cell(req));
                } else {
                    if (!s.jobs) s.jobs = std::make_unique<JobSystem>(2);
                    s.jobs->executor().silent_async([done = s.done, req = std::move(req)] {
                        auto p = streaming::load_cell(req);
                        std::scoped_lock lock(done->mutex);
                        done->cells.push_back(std::move(p));
                    });
                }
            }
        }
    }

    // 4. Commit under the frame budget: per cell its models then entity batches, then HLOD uploads.
    if (!render && s.steps_since_render <= kMaxStepsPerRenderedFrame) ++s.steps_since_render; // saturates
    if (!s.frame_open || s.steps_since_render > kMaxStepsPerRenderedFrame) {
        s.frame_commit_ms = 0.0;
        s.frame_commit_units = 0;
        s.frame_open = true;
    }
    commit_streamed_cells();
    if (render) {
        s.frame_open = false;
        s.steps_since_render = 0;
    }

    // 5. HLOD proxies: visible within hlod_radius_m while their cell is not Active.
    s.stats.hlod_visible = 0;
    for (auto& [coord, h] : s.hlod) {
        flecs::entity e(world.raw(), h.entity);
        if (!e.is_alive() || !e.has<ecs::MeshRenderer>()) continue;
        const auto it = s.cells.find(coord);
        const bool active = it != s.cells.end() && it->second.state == CellState::Active;
        const bool resident = !device || mesh_cache.contains(h.mesh);
        const bool want = resident && !active && have_camera &&
                          cell_distance(s, coord, cam.x, cam.z) <= s.cfg.hlod_radius_m;
        if (want != h.visible) {
            e.get_mut<ecs::MeshRenderer>().visible = want;
            h.visible = want;
            if (!want) forget_motion(e);
        }
        s.stats.hlod_visible += want ? 1u : 0u;
    }
}

void EngineRuntime::Impl::commit_streamed_cells() {
    StreamingState& s = *streaming;
    const bool sync = config.synchronous_streaming;
    const f64 budget = (std::max)(static_cast<f64>(s.cfg.commit_budget_ms), 0.0);
    const f64 start = now_ms(config);
    u32 units = 0;
    // At least one unit per frame; then stop once the frame's budget is spent (overshoot <= one unit).
    auto may_run = [&] {
        return sync || s.frame_commit_units + units == 0 || s.frame_commit_ms + (now_ms(config) - start) < budget;
    };
    // One unit: one texture of the model or, once all are uploaded, its buffers (a textured model
    // in one unit overshot the budget by 1-4 ms per HLOD). Returns true once the model is done.
    // ponytail: a single large texture (2K: ~22 MB of mips) is still one unit; split per mip if
    // streamed cells carry such textures.
    auto upload = [&](std::shared_ptr<PreparedModel>& m, std::vector<std::string>& staged) {
        ++units;
        if (m && device && !mesh_cache.contains(prepared_model_key(*m))) {
            if (auto key = upload_next_texture(*m)) {
                staged.push_back(std::move(*key));
                return false;
            }
            if (auto r = upload_prepared_model(*m); r) {
                s.owned_models.insert(prepared_model_key(*m));
            } else {
                warn_once(s, "upload failed for '" + prepared_model_key(*m) + "': " + r.error().message);
            }
        }
        release_staged_textures(staged); // only the ones no model ended up using
        m.reset();
        return true;
    };
    // Cells near the camera first (their colliders matter); HLOD proxies take what is left.
    bool stopped = false;
    for (auto it = s.cells.begin(); it != s.cells.end() && !stopped; ++it) {
        Cell& c = it->second;
        if (c.state != CellState::Ready && c.state != CellState::Committing) continue;
        streaming::CellPayload& p = *c.payload;
        if (c.state == CellState::Ready) {
            c.state = CellState::Committing;
            std::vector<std::string> pins = std::exchange(c.model_refs, p.model_keys);
            for (const auto& key : c.model_refs) ++s.model_refs[key];
            release_model_refs(pins); // after taking the cell's own: a shared model never hits zero
        }
        while (c.next_model < p.models.size()) {
            if (!may_run()) { stopped = true; break; }
            if (upload(p.models[c.next_model], c.staged)) ++c.next_model;
        }
        if (stopped) break;
        if (c.next_model == p.models.size() && device && pbr_initialized) {
            ++c.next_model; // once: models resident at launch but evicted since load synchronously
            for (const auto& key : p.model_keys) {
                if (!mesh_cache.contains(key) && get_or_upload_model(key)) s.owned_models.insert(key);
            }
        }
        while (c.next_batch < p.batches.size()) {
            if (!may_run()) { stopped = true; break; }
            ecs::SceneDocument batch{.version = p.doc.version};
            for (const usize i : p.batches[c.next_batch]) batch.entities.push_back(p.doc.entities[i]);
            ++c.next_batch;
            ++units;
            auto created = ecs::instantiate_scene_document(world, batch);
            if (!created) {
                warn_once(s, "cell " + streaming::cell_prefix(it->first) + ": " + created.error().message);
                continue;
            }
            for (flecs::entity e : *created) {
                e.add<ecs::StreamedCell>();
                c.entities.push_back(e.id());
            }
        }
        if (stopped) break;
        c.state = CellState::Active;
        c.payload.reset();
        ++s.stats.cell_loads;
    }
    for (auto& [coord, h] : s.hlod) {
        if (stopped) break;
        while (h.prepared) {
            if (!may_run()) { stopped = true; break; }
            (void)upload(h.prepared, h.staged);
        }
    }
    s.stats.commit_units_last_update = units;
    s.stats.commit_ms_last_update = now_ms(config) - start;
    s.frame_commit_units += units;
    s.frame_commit_ms += s.stats.commit_ms_last_update;
}

} // namespace yr::runtime
