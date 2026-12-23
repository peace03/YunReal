// Phase G2-b asset hot reload (RuntimeConfig::asset_hot_reload_debounce_ms): the GPU glue of
// yr::hot_reload. Shaders, material textures, material JSON, SoundCues and narrative graphs; scripts and UI
// string tables are registered by the host that owns them (EngineRuntime::hot_reloader()).
#include "runtime_internal.hpp"
#include "runtime_narrative_state.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/mixer.hpp"
#endif
#include "yunreal/hot_reload/hot_reloader.hpp"
#include "yunreal/narrative/narrative_graph.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <mutex>
#include <set>

namespace yr::runtime {

namespace {

struct ShaderUnit {
    asset::ShaderCompileDesc desc;
    std::vector<u8> bytecode; ///< what the device runs
    std::vector<asset::ShaderBindingReflection> bindings;
    std::vector<std::filesystem::path> dependencies;
};

/// Records of every shader the process compiled; filled by the compile observer (any thread).
struct ShaderRegistry {
    std::mutex mutex;
    std::map<std::string, ShaderUnit> units;
    std::set<std::string> fresh; ///< keys whose node must be (re)registered
};

std::string unit_key(const asset::ShaderCompileDesc& d) {
    std::string key = "shader:" + d.source_path + '#' + d.entry_point;
    for (const auto& def : d.defines) key += '+' + def;
    return key;
}

/// The new code may only use bindings the running pipelines already declare.
const asset::ShaderBindingReflection* unknown_binding(const ShaderUnit& unit,
                                                      const std::vector<asset::ShaderBindingReflection>& now) {
    for (const auto& b : now) {
        if (std::ranges::none_of(unit.bindings, [&](const auto& o) {
                return o.set == b.set && o.binding == b.binding && o.kind == b.kind;
            })) {
            return &b;
        }
    }
    return nullptr;
}

std::vector<hot_reload::Dependency> file_dependencies(const std::vector<std::filesystem::path>& files) {
    std::vector<hot_reload::Dependency> out;
    out.reserve(files.size());
    for (const auto& f : files) out.push_back({.file = f, .node = {}});
    return out;
}

} // namespace

struct AssetHotReload {
    std::shared_ptr<ShaderRegistry> shaders = std::make_shared<ShaderRegistry>();
    std::unique_ptr<asset::IShaderCompiler> compiler; ///< the worker's own
    std::set<std::string> watched;                    ///< texture / material keys already registered
    usize texture_count = 0;
    std::string narrative_key;
    u32 frame = 0;
    std::unique_ptr<hot_reload::HotReloader> reloader; ///< last: its worker uses the members above

    ~AssetHotReload() {
        asset::set_shader_compile_observer({});
        reloader.reset();
    }
};

void AssetHotReloadDeleter::operator()(AssetHotReload* p) const noexcept { delete p; }

hot_reload::HotReloader* EngineRuntime::hot_reloader() noexcept {
    return impl_ && impl_->asset_reload ? impl_->asset_reload->reloader.get() : nullptr;
}

void EngineRuntime::Impl::start_asset_hot_reload() {
    asset_reload.reset(new AssetHotReload());
    AssetHotReload& hr = *asset_reload;
    hr.reloader = std::make_unique<hot_reload::HotReloader>(
        hot_reload::Options{.debounce_ms = config.asset_hot_reload_debounce_ms});
    asset::set_shader_compile_observer(
        [registry = hr.shaders](const asset::ShaderCompileDesc& desc, const asset::CompiledShader& compiled) {
            const std::string key = unit_key(desc);
            std::scoped_lock lock(registry->mutex);
            registry->units[key] = {desc, compiled.bytecode, compiled.bindings, compiled.dependencies};
            registry->fresh.insert(key);
        });

    hr.reloader->set_group("shaders", [this, &hr](std::span<const std::string> ids) -> Result<hot_reload::Commit> {
        if (!hr.compiler) {
            auto created = asset::create_slang_compiler();
            if (!created) return std::unexpected(created.error());
            hr.compiler = std::move(*created);
        }
        struct Built {
            std::string key;
            ShaderUnit unit;
        };
        auto built = std::make_shared<std::vector<Built>>();
        auto replacements = std::make_shared<std::vector<rhi::ShaderReplacement>>();
        for (const std::string& id : ids) {
            ShaderUnit unit;
            {
                std::scoped_lock lock(hr.shaders->mutex);
                const auto it = hr.shaders->units.find(id);
                if (it == hr.shaders->units.end()) continue;
                unit = it->second;
            }
            asset::ShaderCompileDesc desc = unit.desc;
            desc.observe = false;
            auto compiled = hr.compiler->compile(desc);
            if (!compiled) return std::unexpected(compiled.error());
            if (const auto* b = unknown_binding(unit, compiled->bindings)) {
                return make_error(ErrorCode::CompilationError,
                                  std::format("{} {}: new binding '{}' (set {}, binding {}) needs a restart",
                                              desc.source_path, desc.entry_point, b->name, b->set, b->binding));
            }
            if (compiled->bytecode != unit.bytecode) {
                replacements->push_back({unit.bytecode, compiled->bytecode});
            }
            unit.bytecode = std::move(compiled->bytecode);
            unit.dependencies = std::move(compiled->dependencies); // includes may have changed
            built->push_back({id, std::move(unit)});
        }
        // The driver compiles the new pipelines here, on the worker; the commit only swaps them in.
        std::shared_ptr<rhi::IShaderSwap> swap;
        if (!replacements->empty()) {
            auto prepared = device->prepare_shader_swap(*replacements);
            if (!prepared) return std::unexpected(prepared.error());
            swap = std::move(*prepared);
        }
        return hot_reload::Commit([&hr, built, replacements, swap]() -> Result<void> {
            if (swap) {
                auto pipelines = swap->commit();
                if (!pipelines) return std::unexpected(pipelines.error());
                log_info(std::format("Hot reload: {} shader module(s), {} pipeline(s) rebuilt",
                                     replacements->size(), *pipelines));
            }
            for (const Built& b : *built) {
                {
                    std::scoped_lock lock(hr.shaders->mutex);
                    hr.shaders->units[b.key] = b.unit;
                }
                hr.reloader->set_node(b.key, "shaders", file_dependencies(b.unit.dependencies));
            }
            return {};
        });
    });
}

namespace {

#ifdef YR_RUNTIME_HAS_PHASE3
/// Scene-relative files of a cue become absolute, so the worker never reads the runtime's scene folder.
void resolve_cue_files(audio::CueNodeDesc& node, const std::filesystem::path& scene_dir, std::vector<std::filesystem::path>& files) {
    const usize colon = node.clip.find(':');
    if (!node.clip.empty() && (colon == std::string::npos || colon == 1)) {
        files.push_back(detail::resolve_scene_asset_path(scene_dir, node.clip));
        node.clip = detail::path_to_utf8(std::filesystem::absolute(files.back()));
    }
    for (audio::CueNodeDesc& child : node.children) resolve_cue_files(child, scene_dir, files);
}

/// One node per SoundCue file: decoded and compiled on the worker, published between frames. Sounds
/// that are playing keep the recipe they started with.
void watch_cue(AssetHotReload& hr, audio::AudioEngine& engine, const std::string& name,
               const std::filesystem::path& path, const std::filesystem::path& scene_dir) {
    const std::string id = "cue:" + name;
    hr.reloader->set_group(id, [&hr, &engine, mixer = engine.mixer(), id, name, path, scene_dir](
                                   std::span<const std::string>) -> Result<hot_reload::Commit> {
        auto desc = audio::load_cue_file(path);
        if (!desc) return std::unexpected(desc.error());
        desc->name = name;
        std::vector<std::filesystem::path> files{path};
        resolve_cue_files(desc->root, scene_dir, files);
        auto cue = mixer->compile_cue(*desc);
        if (!cue) return std::unexpected(cue.error());
        return hot_reload::Commit([&hr, &engine, mixer, id, files, cue = std::move(*cue)]() -> Result<void> {
            if (engine.mixer() != mixer) return {}; // the engine restarted: it loads the file again
            hr.reloader->set_node(id, id, file_dependencies(files));
            return mixer->publish_cue(cue);
        });
    });
    std::vector<std::filesystem::path> files{path};
    if (auto desc = audio::load_cue_file(path)) resolve_cue_files(desc->root, scene_dir, files);
    hr.reloader->set_node(id, id, file_dependencies(files));
}
#endif

/// texture_cache key "<path>|<mode>" -> one reload node (and group, so a bad file blocks only itself).
void watch_texture(AssetHotReload& hr, rhi::IRhiDevice& device,
                   std::unordered_map<std::string, rhi::TextureHandle>& cache, const std::string& key) {
    const auto bar = key.rfind('|');
    if (bar == std::string::npos) return;
    const std::filesystem::path path = detail::path_from_utf8(key.substr(0, bar));
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return; // embedded / generated
    const std::string mode = key.substr(bar + 1);
    const bool srgb = mode != "linear";
    const bool cutout = mode == "srgb-cutout";
    const std::string id = "texture:" + key;
    hr.reloader->set_group(id, [&device, &cache, key, path, srgb, cutout](
                                   std::span<const std::string>) -> Result<hot_reload::Commit> {
        auto data = std::make_shared<TextureData>(decode_material_texture(path, srgb, cutout));
        if (data->empty()) {
            return make_error(ErrorCode::ParseError, "cannot decode " + detail::path_to_utf8(path));
        }
        return hot_reload::Commit([&device, &cache, key, path, data]() -> Result<void> {
            const auto it = cache.find(key);
            if (it == cache.end()) return {}; // released with its level
            device.wait_idle();
            auto created = device.create_texture({.width = data->width,
                                                  .height = data->height,
                                                  .mip_levels = static_cast<u32>(data->mips.size()),
                                                  .format = data->format,
                                                  .debug_name = detail::path_to_utf8(path.filename())});
            if (!created) return std::unexpected(created.error());
            // Same shape: upload into the existing handle, so every holder of it sees the new image.
            const bool same = it->second.is_valid() &&
                              device.texture_extent(it->second) == device.texture_extent(*created) &&
                              device.texture_format(it->second) == data->format &&
                              device.texture_memory_bytes(it->second) == device.texture_memory_bytes(*created);
            const rhi::TextureHandle target = same ? it->second : *created;
            for (u32 level = 0; level < data->mips.size(); ++level) {
                if (auto r = device.upload_texture(target, data->mips[level], level); !r) {
                    device.destroy_texture(*created);
                    return std::unexpected(r.error());
                }
            }
            if (same) {
                device.destroy_texture(*created);
            } else {
                // shortcut: the old texture stays alive until shutdown because foliage / terrain may
                // still hold its handle; free it once every holder re-resolves handles per frame.
                it->second = target;
            }
            return {};
        });
    });
    hr.reloader->set_node(id, id, {{.file = path, .node = {}}});
}

} // namespace

void EngineRuntime::Impl::pump_asset_hot_reload() {
    AssetHotReload& hr = *asset_reload;
    // Shaders compiled since the last frame.
    std::vector<std::pair<std::string, std::vector<std::filesystem::path>>> fresh;
    {
        std::scoped_lock lock(hr.shaders->mutex);
        for (const auto& key : hr.shaders->fresh) fresh.emplace_back(key, hr.shaders->units[key].dependencies);
        hr.shaders->fresh.clear();
    }
    for (const auto& [key, files] : fresh) hr.reloader->set_node(key, "shaders", file_dependencies(files));

    // Textures and materials appear as they are first drawn: pick them up twice a second.
    if (texture_cache.size() != hr.texture_count || hr.frame++ % 30u == 0u) {
        hr.texture_count = texture_cache.size();
        for (const auto& [key, handle] : texture_cache) {
            if (hr.watched.insert(key).second) watch_texture(hr, *device, texture_cache, key);
        }
        for (const auto& file : detail::material_files()) {
            const std::string name = detail::path_to_utf8(file);
            if (!hr.watched.insert(name).second) continue;
            const std::string id = "material:" + name;
            // The material cache re-reads the file itself (keeping the last good version); this node
            // only reports a broken one.
            hr.reloader->set_group(id, [file](std::span<const std::string>) -> Result<hot_reload::Commit> {
                if (auto error = detail::check_material_file(file); !error.empty()) {
                    return make_error(ErrorCode::ParseError, detail::path_to_utf8(file.filename()) + ": " + error);
                }
                return hot_reload::Commit{};
            });
            hr.reloader->set_node(id, id, {{.file = file, .node = {}}});
        }
    }

#ifdef YR_RUNTIME_HAS_PHASE3
    for (const auto& [name, path] : audio_engine.loaded_cue_files()) {
        if (hr.watched.insert("cue:" + name).second) watch_cue(hr, audio_engine, name, path, active_scene_dir);
    }
#endif

    // The dialogue / clue graph of the active NarrativeDirector.
    if (narrative && !narrative->graph_key.empty() && narrative->graph_key != hr.narrative_key) {
        hr.narrative_key = narrative->graph_key;
        const std::filesystem::path path = detail::path_from_utf8(hr.narrative_key);
        hr.reloader->set_group("narrative", [this, path](std::span<const std::string>) -> Result<hot_reload::Commit> {
            auto graph = narrative::load_graph_file(path);
            if (!graph) return std::unexpected(graph.error());
            return hot_reload::Commit([this]() -> Result<void> {
                if (narrative) narrative->graph_key.clear(); // reloaded (fired clues replayed) next update
                asset_reload->narrative_key.clear();
                return {};
            });
        });
        hr.reloader->set_node("narrative:graph", "narrative", {{.file = path, .node = {}}});
    }

    hr.reloader->pump();
}

} // namespace yr::runtime
