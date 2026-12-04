#include "yunreal/asset/shader_compiler.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <system_error>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdlib.h>
#endif

#include <slang-com-ptr.h>
#include <slang.h>

namespace yr::asset {

namespace {

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string get_diagnostics(const Slang::ComPtr<slang::IBlob>& blob) {
    if (!blob || blob->getBufferSize() == 0) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(blob->getBufferPointer()),
                       blob->getBufferSize());
}

// Fallback stage inference for entry points lacking a [shader("...")] attribute.
// Task/Mesh map to rhi::ShaderStage::Task/Mesh (SLANG_STAGE_AMPLIFICATION / SLANG_STAGE_MESH).
SlangStage infer_stage_from_name(std::string_view entry) {
    std::string lower(entry);
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (lower.find("task") != std::string::npos || lower.find("amplification") != std::string::npos) {
        return SLANG_STAGE_AMPLIFICATION;
    }
    if (lower.find("mesh") != std::string::npos) {
        return SLANG_STAGE_MESH;
    }
    return SLANG_STAGE_NONE;
}

// Everything below that feeds the Slang session must also feed cache_key() (same constants).
constexpr const char* kSpirvProfile = "spirv_1_6";
constexpr const char* kDxilProfile = "sm_6_6";
constexpr const char* kSpirvCaps[] = {"spvMeshShadingEXT", "spvRayQueryKHR"};

// ---- SPIR-V disk cache -------------------------------------------------------------------------
// One file per (key) under the cache folder. The key holds no absolute path, so a cache filled on
// one machine / folder serves another with the same shader tree (package.ps1 ships one). Validity is
// re-proven on every lookup by hashing the content of every file the compile read; anything that
// cannot be proven (unknown Slang version, unreadable file, file touched during the compile, path
// outside the source folder's drive) skips the cache and compiles.
constexpr u32 kCacheMagic = 0x43535259u; // "YRSC"
constexpr u32 kCacheFormat = 1u;

struct Hash128 {
    u64 a = 0;
    u64 b = 0;
    bool operator==(const Hash128&) const = default;
};

Hash128 hash_bytes(std::string_view bytes) noexcept {
    Hash128 h{1469598103934665603ull, 0x9E3779B97F4A7C15ull ^ bytes.size()};
    for (const char ch : bytes) {
        const u64 c = static_cast<unsigned char>(ch);
        h.a = (h.a ^ c) * 1099511628211ull;      // FNV-1a
        h.b = (h.b + c + 1ull) * 0xBF58476D1CE4E5B9ull; // independent multiplicative mix
        h.b ^= h.b >> 31;
    }
    return h;
}

std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) return std::nullopt;
    return data;
}

/// Sorted file names of one folder (non-recursive): a new file that could shadow an include changes it.
std::optional<Hash128> listing_hash(const std::filesystem::path& dir) {
    std::error_code ec;
    std::vector<std::string> names;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        names.push_back(path_to_utf8(it->path().filename()));
    }
    if (ec) return std::nullopt;
    std::sort(names.begin(), names.end());
    std::string joined;
    for (const auto& n : names) {
        joined += n;
        joined += '\n';
    }
    return hash_bytes(joined);
}

/// `path` relative to `base` ('/'-separated), or nullopt when it has no relative form.
std::optional<std::string> relative_to(const std::filesystem::path& path, const std::filesystem::path& base) {
    std::error_code ec;
    const auto abs = std::filesystem::absolute(path, ec).lexically_normal();
    if (ec) return std::nullopt;
    const auto rel = abs.lexically_relative(base);
    if (rel.empty()) return std::nullopt;
    return path_to_utf8(rel.generic_u8string());
}

struct CacheFileRef {
    std::string rel; // relative to the source file's folder
    Hash128 hash;    // content (files) or listing (folders)
};

struct CacheEntry {
    std::string key;
    std::vector<CacheFileRef> files;
    std::vector<CacheFileRef> dirs;
    CompiledShader shader;
};

void put_u32(std::string& out, u32 v) { out.append(reinterpret_cast<const char*>(&v), sizeof(v)); }
void put_u64(std::string& out, u64 v) { out.append(reinterpret_cast<const char*>(&v), sizeof(v)); }
void put_str(std::string& out, std::string_view v) {
    put_u64(out, v.size());
    out.append(v);
}
void put_refs(std::string& out, const std::vector<CacheFileRef>& refs) {
    put_u32(out, static_cast<u32>(refs.size()));
    for (const auto& r : refs) {
        put_str(out, r.rel);
        put_u64(out, r.hash.a);
        put_u64(out, r.hash.b);
    }
}

std::string serialize(const CacheEntry& e) {
    std::string out;
    put_u32(out, kCacheMagic);
    put_u32(out, kCacheFormat);
    put_str(out, e.key);
    put_refs(out, e.files);
    put_refs(out, e.dirs);
    put_str(out, std::string_view(reinterpret_cast<const char*>(e.shader.bytecode.data()), e.shader.bytecode.size()));
    put_u32(out, static_cast<u32>(e.shader.bindings.size()));
    for (const auto& b : e.shader.bindings) {
        put_str(out, b.name);
        put_u32(out, b.set);
        put_u32(out, b.binding);
        put_str(out, b.kind);
    }
    put_str(out, e.shader.diagnostics);
    const Hash128 sum = hash_bytes(out);
    put_u64(out, sum.a);
    put_u64(out, sum.b);
    return out;
}

/// Bounds-checked reader: any short read flips `ok` and every later read returns zero / empty.
struct Reader {
    std::string_view data;
    bool ok = true;

    bool take(void* dst, usize n) {
        if (!ok || data.size() < n) return ok = false;
        std::memcpy(dst, data.data(), n);
        data.remove_prefix(n);
        return true;
    }
    u32 u32v() {
        u32 v = 0;
        take(&v, sizeof(v));
        return v;
    }
    u64 u64v() {
        u64 v = 0;
        take(&v, sizeof(v));
        return v;
    }
    std::string str() {
        const u64 n = u64v();
        if (!ok || data.size() < n) {
            ok = false;
            return {};
        }
        std::string v(data.substr(0, static_cast<usize>(n)));
        data.remove_prefix(static_cast<usize>(n));
        return v;
    }
    std::vector<CacheFileRef> refs() {
        std::vector<CacheFileRef> v;
        const u32 n = u32v();
        for (u32 i = 0; ok && i < n; ++i) {
            CacheFileRef r;
            r.rel = str();
            r.hash.a = u64v();
            r.hash.b = u64v();
            v.push_back(std::move(r));
        }
        return v;
    }
};

/// nullopt for a truncated, corrupt or foreign file (the caller then recompiles and overwrites it).
std::optional<CacheEntry> deserialize(std::string_view bytes) {
    if (bytes.size() < 16) return std::nullopt;
    const std::string_view body = bytes.substr(0, bytes.size() - 16);
    Hash128 stored{};
    std::memcpy(&stored.a, bytes.data() + body.size(), 8);
    std::memcpy(&stored.b, bytes.data() + body.size() + 8, 8);
    if (!(hash_bytes(body) == stored)) return std::nullopt;

    Reader r{body};
    if (r.u32v() != kCacheMagic || r.u32v() != kCacheFormat) return std::nullopt;
    CacheEntry e;
    e.key = r.str();
    e.files = r.refs();
    e.dirs = r.refs();
    const std::string code = r.str();
    e.shader.bytecode.assign(code.begin(), code.end());
    const u32 nb = r.u32v();
    for (u32 i = 0; r.ok && i < nb; ++i) {
        ShaderBindingReflection b;
        b.name = r.str();
        b.set = r.u32v();
        b.binding = r.u32v();
        b.kind = r.str();
        e.shader.bindings.push_back(std::move(b));
    }
    e.shader.diagnostics = r.str();
    if (!r.ok || !r.data.empty() || e.shader.bytecode.empty()) return std::nullopt;
    return e;
}

/// Writes via a unique temp file + rename so readers never see a partial entry. Failures are ignored
/// (read-only folder, another process holding the file): the cache is only an accelerator.
void write_atomically(const std::filesystem::path& dst, const std::string& bytes) {
    static std::atomic<u32> counter{0};
    std::error_code ec;
    std::filesystem::create_directories(dst.parent_path(), ec);
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = 0;
#endif
    auto tmp = dst;
    tmp += ".tmp" + std::to_string(pid) + "_" + std::to_string(counter.fetch_add(1));
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out.flush()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return;
        }
    }
    std::filesystem::rename(tmp, dst, ec);
    if (ec) std::filesystem::remove(tmp, ec);
}

class SlangShaderCompiler final : public IShaderCompiler {
public:
    explicit SlangShaderCompiler(std::filesystem::path cache_dir) : m_cache_dir(std::move(cache_dir)) {
        // An unversioned Slang build cannot prove which compiler produced a cached entry.
        const char* tag = spGetBuildTagString();
        m_slang_tag = tag ? tag : "";
        if (m_slang_tag.empty() || m_slang_tag.find("unknown") != std::string::npos) {
            m_cache_dir.clear();
        }
    }

    Result<CompiledShader> compile(const ShaderCompileDesc& desc) override {
        if (desc.source_path.empty() || desc.entry_point.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "Shader source_path and entry_point cannot be empty.");
        }

        const std::filesystem::path src_path = path_from_utf8(desc.source_path);
        std::error_code fs_ec;
        if (!std::filesystem::is_regular_file(src_path, fs_ec) || fs_ec) {
            return make_error(ErrorCode::NotFound, "Shader source file not found: " + desc.source_path);
        }

        std::scoped_lock lock(m_mutex);

        std::error_code abs_ec;
        const auto src_dir = std::filesystem::absolute(src_path, abs_ec).lexically_normal().parent_path();
        std::optional<std::string> key;
        std::vector<CacheFileRef> search_dirs; // listed before the compile (see store())
        if (!m_cache_dir.empty() && desc.use_cache && !abs_ec) key = cache_key(desc, src_path, src_dir, search_dirs);
        std::filesystem::path entry_path;
        if (key) {
            const Hash128 kh = hash_bytes(*key);
            char name[40];
            std::snprintf(name, sizeof(name), "%016llx%016llx.spv", static_cast<unsigned long long>(kh.a),
                          static_cast<unsigned long long>(kh.b));
            entry_path = m_cache_dir / name;
            if (auto hit = lookup(entry_path, *key, src_dir)) return std::move(*hit);
        }

        if (!m_global_session) {
            const SlangResult res = slang::createGlobalSession(m_global_session.writeRef());
            if (SLANG_FAILED(res) || !m_global_session) {
                m_global_session = nullptr;
                return make_error(ErrorCode::CompilationError, "Failed to initialize Slang global session");
            }
        }
        const auto started = std::filesystem::file_time_type::clock::now();
        std::vector<std::filesystem::path> deps;
        auto compiled = compile_slang(desc, src_path, deps);
        if (compiled && key) store(entry_path, *key, src_path, src_dir, deps, std::move(search_dirs), started, *compiled);
        return compiled;
    }

private:
    /// Every compile input except file contents and folder listings (those are validated per entry, so
    /// an edit overwrites the same entry instead of adding one). Include folders enter as paths relative
    /// to the source folder; nullopt (no caching) when one has no relative form or cannot be listed.
    std::optional<std::string> cache_key(const ShaderCompileDesc& desc, const std::filesystem::path& src_path,
                                         const std::filesystem::path& src_dir,
                                         std::vector<CacheFileRef>& search_dirs) const {
        std::string k = "slang=" + m_slang_tag + "\n";
        if (desc.target == ShaderTarget::SpirV) {
            k += std::string("target=spirv profile=") + kSpirvProfile + " flags=direct caps=";
            for (const char* c : kSpirvCaps) k += std::string(c) + ",";
        } else {
            k += std::string("target=dxil profile=") + kDxilProfile;
        }
        k += "\nmatrix=column debug=" + std::to_string(desc.debug_info ? 1 : 0);
        k += "\nentry=" + desc.entry_point;
        k += "\nsource=" + path_to_utf8(src_path.filename());
        for (const auto& d : desc.defines) k += "\ndefine=" + d;
        std::vector<std::filesystem::path> dirs;
        for (const auto& d : desc.include_dirs) dirs.push_back(path_from_utf8(d));
        dirs.push_back(src_dir);
        for (const auto& d : dirs) {
            const auto rel = relative_to(d, src_dir);
            const auto listing = listing_hash(d);
            if (!rel || !listing) return std::nullopt;
            k += "\ninclude=" + *rel;
            search_dirs.push_back({*rel, *listing});
        }
        return k;
    }

    std::optional<CompiledShader> lookup(const std::filesystem::path& entry_path, const std::string& key,
                                         const std::filesystem::path& src_dir) const {
        const auto bytes = read_file(entry_path);
        if (!bytes) return std::nullopt;
        auto entry = deserialize(*bytes);
        if (!entry || entry->key != key || entry->files.empty()) return std::nullopt;
        for (const auto& f : entry->files) {
            const auto content = read_file(src_dir / path_from_utf8(f.rel));
            if (!content || !(hash_bytes(*content) == f.hash)) return std::nullopt;
        }
        for (const auto& d : entry->dirs) {
            const auto listing = listing_hash(src_dir / path_from_utf8(d.rel));
            if (!listing || !(*listing == d.hash)) return std::nullopt;
        }
        entry->shader.from_cache = true;
        return std::move(entry->shader);
    }

    void store(const std::filesystem::path& entry_path, const std::string& key, const std::filesystem::path& src_path,
               const std::filesystem::path& src_dir, std::vector<std::filesystem::path> deps,
               std::vector<CacheFileRef> search_dirs, std::filesystem::file_time_type started,
               const CompiledShader& compiled) const {
        deps.push_back(src_path);
        CacheEntry e{.key = key, .dirs = std::move(search_dirs), .shader = compiled};
        std::unordered_set<std::string> seen_files;
        std::unordered_set<std::string> seen_dirs;
        for (const auto& d : e.dirs) seen_dirs.insert(d.rel);
        for (const auto& dep : deps) {
            std::error_code ec;
            // Edited after the compile started: the hash below may not match what Slang read.
            const auto written = std::filesystem::last_write_time(dep, ec);
            if (ec || written >= started) return;
            const auto rel = relative_to(dep, src_dir);
            const auto content = read_file(dep);
            if (!rel || !content) return;
            if (seen_files.insert(*rel).second) e.files.push_back({*rel, hash_bytes(*content)});
            const auto dir_rel = relative_to(std::filesystem::absolute(dep, ec).lexically_normal().parent_path(), src_dir);
            if (!dir_rel) return;
            if (seen_dirs.insert(*dir_rel).second) {
                // Listed after the compile: a file added meanwhile changes the folder's write time.
                const auto dir = src_dir / path_from_utf8(*dir_rel);
                const auto dir_written = std::filesystem::last_write_time(dir, ec);
                const auto listing = listing_hash(dir);
                if (ec || dir_written >= started || !listing) return;
                e.dirs.push_back({*dir_rel, *listing});
            }
        }
        e.shader.from_cache = false;
        write_atomically(entry_path, serialize(e));
    }

    Result<CompiledShader> compile_slang(const ShaderCompileDesc& desc, const std::filesystem::path& src_path,
                                         std::vector<std::filesystem::path>& deps) {
        // Configure target
        slang::TargetDesc target_desc{};
        if (desc.target == ShaderTarget::SpirV) {
            target_desc.format = SLANG_SPIRV;
            target_desc.profile = m_global_session->findProfile(kSpirvProfile);
            target_desc.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
        } else {
            target_desc.format = SLANG_DXIL;
            target_desc.profile = m_global_session->findProfile(kDxilProfile);
            target_desc.flags = 0;
        }

        // Configure search paths
        std::vector<std::string> search_dirs = desc.include_dirs;
        if (src_path.has_parent_path()) {
            search_dirs.push_back(path_to_utf8(src_path.parent_path()));
        }
        std::vector<const char*> search_ptrs;
        search_ptrs.reserve(search_dirs.size());
        for (const auto& dir : search_dirs) {
            search_ptrs.push_back(dir.c_str());
        }

        // Configure defines safely without invalidating small-string/vector buffer pointers
        std::vector<std::string> macro_names;
        std::vector<std::string> macro_values;
        macro_names.reserve(desc.defines.size());
        macro_values.reserve(desc.defines.size());
        for (const auto& def : desc.defines) {
            const auto eq = def.find('=');
            if (eq != std::string::npos) {
                if (eq == 0) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "Invalid empty macro name in define: " + def);
                }
                macro_names.push_back(def.substr(0, eq));
                macro_values.push_back(def.substr(eq + 1));
            } else if (!def.empty()) {
                macro_names.push_back(def);
                macro_values.push_back("1");
            }
        }
        std::vector<slang::PreprocessorMacroDesc> macro_descs;
        macro_descs.reserve(macro_names.size());
        for (size_t i = 0; i < macro_names.size(); ++i) {
            macro_descs.push_back(slang::PreprocessorMacroDesc{
                .name = macro_names[i].c_str(),
                .value = macro_values[i].c_str(),
            });
        }

        // Debug info option
        std::vector<slang::CompilerOptionEntry> compiler_options;
        compiler_options.push_back(slang::CompilerOptionEntry{
            .name = slang::CompilerOptionName::DebugInformation,
            .value = {
                .kind = slang::CompilerOptionValueKind::Int,
                .intValue0 = static_cast<int32_t>(desc.debug_info ? SLANG_DEBUG_INFO_LEVEL_STANDARD : SLANG_DEBUG_INFO_LEVEL_NONE),
            },
        });

        if (desc.target == ShaderTarget::SpirV) {
            // mesh_shader / ray_query need explicit SPIR-V extension capabilities.
            for (const char* cap_name : kSpirvCaps) {
                const SlangCapabilityID cap = m_global_session->findCapability(cap_name);
                if (cap != SLANG_CAPABILITY_UNKNOWN) {
                    compiler_options.push_back(slang::CompilerOptionEntry{
                        .name = slang::CompilerOptionName::Capability,
                        .value = {
                            .kind = slang::CompilerOptionValueKind::Int,
                            .intValue0 = static_cast<int32_t>(cap),
                        },
                    });
                }
            }
        }

        slang::SessionDesc session_desc{};
        session_desc.targets = &target_desc;
        session_desc.targetCount = 1;
        session_desc.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;
        session_desc.searchPaths = search_ptrs.data();
        session_desc.searchPathCount = static_cast<SlangInt>(search_ptrs.size());
        session_desc.preprocessorMacros = macro_descs.data();
        session_desc.preprocessorMacroCount = static_cast<SlangInt>(macro_descs.size());
        session_desc.compilerOptionEntries = compiler_options.data();
        session_desc.compilerOptionEntryCount = static_cast<uint32_t>(compiler_options.size());

        Slang::ComPtr<slang::ISession> session;
        SlangResult session_res = m_global_session->createSession(session_desc, session.writeRef());
        if (SLANG_FAILED(session_res) || !session) {
            return make_error(ErrorCode::CompilationError, "Failed to create Slang session");
        }

        Slang::ComPtr<slang::IBlob> diag_blob;
        const std::string module_name = src_path.stem().string();

        slang::IModule* module = session->loadModuleFromSource(
            module_name.c_str(),
            desc.source_path.c_str(),
            nullptr,
            diag_blob.writeRef());
        if (!module) {
            const std::string diag = get_diagnostics(diag_blob);
            return make_error(ErrorCode::CompilationError,
                              "Failed to compile Slang module: " + desc.source_path,
                              diag);
        }
        for (SlangInt32 i = 0; i < module->getDependencyFileCount(); ++i) {
            if (const char* dep = module->getDependencyFilePath(i)) deps.push_back(path_from_utf8(dep));
        }

        Slang::ComPtr<slang::IEntryPoint> entry_point;
        SlangResult entry_res = module->findEntryPointByName(desc.entry_point.c_str(), entry_point.writeRef());
        if (SLANG_FAILED(entry_res) || !entry_point) {
            entry_res = module->findAndCheckEntryPoint(desc.entry_point.c_str(),
                                                       infer_stage_from_name(desc.entry_point),
                                                       entry_point.writeRef(),
                                                       diag_blob.writeRef());
        }
        if (SLANG_FAILED(entry_res) || !entry_point) {
            const std::string diag = get_diagnostics(diag_blob);
            return make_error(ErrorCode::CompilationError,
                              "Failed to find entry point '" + desc.entry_point + "' in shader: " + desc.source_path,
                              diag);
        }

        slang::IComponentType* components[] = { module, entry_point.get() };
        Slang::ComPtr<slang::IComponentType> composite;
        SlangResult comp_res = session->createCompositeComponentType(
            components, 2, composite.writeRef(), diag_blob.writeRef());
        if (SLANG_FAILED(comp_res) || !composite) {
            const std::string diag = get_diagnostics(diag_blob);
            return make_error(ErrorCode::CompilationError,
                              "Failed to create composite component type for: " + desc.source_path,
                              diag);
        }

        Slang::ComPtr<slang::IComponentType> linked;
        SlangResult link_res = composite->link(linked.writeRef(), diag_blob.writeRef());
        if (SLANG_FAILED(link_res) || !linked) {
            const std::string diag = get_diagnostics(diag_blob);
            return make_error(ErrorCode::CompilationError,
                              "Failed to link shader: " + desc.source_path,
                              diag);
        }

        Slang::ComPtr<slang::IBlob> code_blob;
        SlangResult code_res = linked->getEntryPointCode(0, 0, code_blob.writeRef(), diag_blob.writeRef());
        if (SLANG_FAILED(code_res) || !code_blob) {
            const std::string diag = get_diagnostics(diag_blob);
            return make_error(ErrorCode::CompilationError,
                              "Failed to get bytecode for entry point '" + desc.entry_point + "' in: " + desc.source_path,
                              diag);
        }

        CompiledShader compiled;
        const auto* code_ptr = reinterpret_cast<const u8*>(code_blob->getBufferPointer());
        compiled.bytecode.assign(code_ptr, code_ptr + code_blob->getBufferSize());
        compiled.diagnostics = get_diagnostics(diag_blob);

        // Reflection
        slang::ProgramLayout* layout = linked->getLayout(0, diag_blob.writeRef());
        if (!layout) {
            const std::string diag = get_diagnostics(diag_blob);
            return make_error(ErrorCode::CompilationError,
                              "Failed to extract Slang reflection layout for: " + desc.source_path,
                              diag);
        }
        {
            auto process_var = [&](slang::VariableLayoutReflection* var) {
                if (!var) return;
                const auto cat = var->getCategory();
                if (cat == slang::ParameterCategory::VaryingInput ||
                    cat == slang::ParameterCategory::VaryingOutput) {
                    return;
                }

                const char* raw_name = var->getName();
                std::string name = raw_name ? raw_name : "";

                u32 set = var->getBindingSpace();
                u32 binding = var->getBindingIndex();
                if (set == static_cast<u32>(SLANG_UNKNOWN_SIZE) || set == 0xFFFFFFFF) set = 0;
                if (binding == static_cast<u32>(SLANG_UNKNOWN_SIZE) || binding == 0xFFFFFFFF) binding = 0;

                std::string kind = "Uniform";
                if (cat == slang::ParameterCategory::PushConstantBuffer) {
                    kind = "PushConstant";
                } else if (cat == slang::ParameterCategory::ConstantBuffer) {
                    kind = "ConstantBuffer";
                } else if (cat == slang::ParameterCategory::SamplerState) {
                    kind = "Sampler";
                } else if (cat == slang::ParameterCategory::ShaderResource) {
                    kind = "Texture";
                } else if (cat == slang::ParameterCategory::UnorderedAccess) {
                    kind = "Storage";
                } else if (auto* type = var->getType()) {
                    const auto type_kind = type->getKind();
                    if (type_kind == slang::TypeReflection::Kind::ConstantBuffer) {
                        kind = "ConstantBuffer";
                    } else if (type_kind == slang::TypeReflection::Kind::SamplerState) {
                        kind = "Sampler";
                    } else if (type_kind == slang::TypeReflection::Kind::Resource) {
                        kind = "Texture";
                    } else if (type_kind == slang::TypeReflection::Kind::ShaderStorageBuffer) {
                        kind = "Storage";
                    }
                }

                compiled.bindings.push_back(ShaderBindingReflection{
                    .name = std::move(name),
                    .set = set,
                    .binding = binding,
                    .kind = std::move(kind),
                });
            };

            const unsigned global_count = layout->getParameterCount();
            for (unsigned i = 0; i < global_count; ++i) {
                process_var(layout->getParameterByIndex(i));
            }

            for (SlangUInt ep_idx = 0; ep_idx < layout->getEntryPointCount(); ++ep_idx) {
                auto* ep = layout->getEntryPointByIndex(ep_idx);
                if (!ep) continue;
                const unsigned ep_param_count = ep->getParameterCount();
                for (unsigned i = 0; i < ep_param_count; ++i) {
                    process_var(ep->getParameterByIndex(i));
                }
            }
        }

        return compiled;
    }

    std::mutex m_mutex;
    std::filesystem::path m_cache_dir;
    std::string m_slang_tag;
    Slang::ComPtr<slang::IGlobalSession> m_global_session; // created on the first cache miss
};

} // namespace

std::filesystem::path default_shader_cache_dir() {
#ifdef _WIN32
    auto env = [](const wchar_t* name) {
        wchar_t* value = nullptr;
        size_t len = 0;
        std::wstring out;
        if (_wdupenv_s(&value, &len, name) == 0 && value) out = value;
        free(value);
        return out;
    };
    if (const std::wstring v = env(L"YR_SHADER_CACHE_DIR"); !v.empty()) {
        if (v == L"off" || v == L"0") return {};
        return std::filesystem::path(v);
    }
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    std::error_code ec;
    if (!exe.empty()) {
        const auto shipped = std::filesystem::path(exe).parent_path() / "shader-cache";
        if (std::filesystem::is_directory(shipped, ec)) return shipped;
    }
    if (const std::wstring local = env(L"LOCALAPPDATA"); !local.empty()) {
        return std::filesystem::path(local) / "YunReal" / "shader-cache";
    }
#endif
    return {};
}

Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler() {
    return create_slang_compiler(default_shader_cache_dir());
}

Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler(std::filesystem::path cache_dir) {
    return std::make_unique<SlangShaderCompiler>(std::move(cache_dir));
}

} // namespace yr::asset
