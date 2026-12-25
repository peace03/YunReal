#include "yunreal/asset/shader_compiler.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <system_error>
#include <functional>
#include <unordered_map>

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

struct PermutationRegistry {
    std::mutex mutex;
    std::map<std::string, std::set<std::string>> entries; ///< "file:entry" -> sorted define sets
    u32 total = 0;
    u32 total_cap = kMaxShaderPermutations;
    u32 per_entry_cap = kMaxShaderPermutationsPerEntry;
};

PermutationRegistry& permutations() {
    static PermutationRegistry registry;
    return registry;
}

Result<void> count_permutation(const ShaderCompileDesc& desc, const std::filesystem::path& src_path) {
    std::error_code ec;
    const std::string entry = path_to_utf8(std::filesystem::weakly_canonical(src_path, ec)) + ":" + desc.entry_point;
    std::vector<std::string> defines = desc.defines;
    std::ranges::sort(defines);
    std::string key = desc.target == ShaderTarget::SpirV ? "spirv" : "dxil";
    for (const auto& d : defines) key += ";" + d;
    auto& reg = permutations();
    const std::scoped_lock lock(reg.mutex);
    const auto it = reg.entries.find(entry);
    if (it != reg.entries.end() && it->second.contains(key)) return {};
    if (reg.total >= reg.total_cap || (it != reg.entries.end() && it->second.size() >= reg.per_entry_cap)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Shader permutation cap reached (" + std::to_string(reg.per_entry_cap) + " per entry point, " +
                              std::to_string(reg.total_cap) + " in total): " + entry + " [" + key +
                              "]. Use a runtime constant instead of a define.");
    }
    reg.entries[entry].insert(std::move(key));
    ++reg.total;
    return {};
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
// One file per key under the cache folder. Validity is re-proven on every lookup: Slang reads every
// file through RecordingFileSystem, so an entry stores the hash of the exact bytes the compile saw
// plus every probed path that did not exist; a lookup re-reads those paths and must find the same
// bytes and the same absences (an include that would now resolve elsewhere, even in a sub-folder,
// misses). Anything that cannot be proven (unknown Slang version, a path with no form relative to
// the source folder, one file read twice with different bytes) skips the cache and compiles.
constexpr u32 kCacheMagic = 0x43535259u; // "YRSC"
constexpr u32 kCacheFormat = 2u;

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

/// What a read of one path found. `Absent` is only a confirmed non-file (nothing there, or a
/// folder); a denied, locked or failing read is `Error`, which the cache must not treat as absence.
struct Probe {
    enum class Kind { Read, Absent, Error } kind = Kind::Error;
    std::string data; // Kind::Read only
};

Probe probe_file(const std::filesystem::path& path) {
    std::error_code ec;
    const auto st = std::filesystem::status(path, ec);
    if (st.type() == std::filesystem::file_type::not_found || st.type() == std::filesystem::file_type::directory) {
        return {Probe::Kind::Absent, {}};
    }
    if (ec || st.type() != std::filesystem::file_type::regular) return {};
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) return {};
    return {Probe::Kind::Read, std::move(data)};
}

std::optional<std::string> read_file(const std::filesystem::path& path) {
    auto p = probe_file(path);
    if (p.kind != Probe::Kind::Read) return std::nullopt;
    return std::move(p.data);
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

std::function<void()> test_hook_after_compile; // detail::set_shader_cache_test_hook

std::mutex observer_mutex;
ShaderCompileObserver compile_observer;

void add_dependency(CompiledShader& shader, const std::filesystem::path& path) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(path, ec).lexically_normal();
    if (!ec && std::ranges::find(shader.dependencies, abs) == shader.dependencies.end()) {
        shader.dependencies.push_back(std::move(abs));
    }
}

void notify_observer(const ShaderCompileDesc& desc, const CompiledShader& shader) {
    if (!desc.observe) return;
    ShaderCompileObserver observer;
    {
        std::scoped_lock lock(observer_mutex);
        observer = compile_observer;
    }
    if (observer) observer(desc, shader);
}

/// Session file system: plain OS reads, recording what every loadFile() returned.
class RecordingFileSystem final : public ISlangFileSystem {
public:
    struct Read {
        std::filesystem::path path;
        std::optional<Hash128> hash; // nullopt = confirmed absent (an include candidate that missed)
    };
    std::vector<Read> reads;
    /// A read failed for a reason other than absence (access denied, sharing violation, I/O error):
    /// what Slang resolved may depend on that transient failure, so the result is not cached.
    bool uncertain = false;

    SLANG_NO_THROW SlangResult SLANG_MCALL queryInterface(SlangUUID const& uuid, void** out) override {
        if (uuid == ISlangUnknown::getTypeGuid() || uuid == ISlangCastable::getTypeGuid() ||
            uuid == ISlangFileSystem::getTypeGuid()) {
            *out = static_cast<ISlangFileSystem*>(this);
            return SLANG_OK;
        }
        *out = nullptr;
        return SLANG_E_NO_INTERFACE;
    }
    // Owned by compile(), which outlives every Slang object that could hold a reference.
    SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return 1; }
    SLANG_NO_THROW uint32_t SLANG_MCALL release() override { return 1; }
    SLANG_NO_THROW void* SLANG_MCALL castAs(const SlangUUID& guid) override {
        void* out = nullptr;
        return SLANG_SUCCEEDED(queryInterface(guid, &out)) ? out : nullptr;
    }
    SLANG_NO_THROW SlangResult SLANG_MCALL loadFile(char const* path, ISlangBlob** out_blob) override {
        *out_blob = nullptr;
        const auto p = path_from_utf8(path ? path : "");
        const Probe probe = probe_file(p);
        switch (probe.kind) {
        case Probe::Kind::Absent:
            reads.push_back({p, std::nullopt});
            return SLANG_E_NOT_FOUND;
        case Probe::Kind::Error:
            uncertain = true;
            return SLANG_E_NOT_FOUND; // same include resolution as before; only caching changes
        case Probe::Kind::Read:
            break;
        }
        reads.push_back({p, hash_bytes(probe.data)});
        *out_blob = slang_createBlob(probe.data.data(), probe.data.size());
        if (!*out_blob) uncertain = true;
        return *out_blob ? SLANG_OK : SLANG_FAIL;
    }
};

struct CacheFileRef {
    std::string rel; // relative to the source file's folder
    Hash128 hash;    // content hash (unused for `missing`)
};

struct CacheEntry {
    std::string key;
    std::vector<CacheFileRef> files;   // read by the compile: must still have these bytes
    std::vector<CacheFileRef> missing; // probed by the compile and absent: must still be unreadable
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
    put_refs(out, e.missing);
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
    e.missing = r.refs();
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

/// Writes via a unique temp file + MoveFileEx(REPLACE_EXISTING) so readers never see a partial entry
/// and an existing entry is overwritten. Failures are ignored (read-only folder, another process
/// holding the file): the caller already has the compiled result; the cache is only an accelerator.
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
#ifdef _WIN32
    const bool moved = MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::filesystem::rename(tmp, dst, ec);
    const bool moved = !ec;
#endif
    if (!moved) std::filesystem::remove(tmp, ec);
}

/// One cache folder. `portable` entries are keyed without any absolute path (a packaged cache must
/// match on another PC); the per-user folder salts the key with the source folder so several
/// checkouts of the engine (worktrees) keep separate entries instead of overwriting each other.
struct CacheDir {
    std::filesystem::path dir;
    bool portable = true;
};

class SlangShaderCompiler final : public IShaderCompiler {
public:
    /// `writable` gets new entries; `read_only` (a packaged cache next to the exe) is only consulted.
    SlangShaderCompiler(CacheDir writable, CacheDir read_only)
        : m_writable(std::move(writable)), m_read_only(std::move(read_only)) {
        // An unversioned Slang build cannot prove which compiler produced a cached entry.
        const char* tag = spGetBuildTagString();
        m_slang_tag = tag ? tag : "";
        if (m_slang_tag.empty() || m_slang_tag.find("unknown") != std::string::npos) {
            m_writable.dir.clear();
            m_read_only.dir.clear();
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

        if (desc.use_cache && desc.observe) {
            if (auto r = count_permutation(desc, src_path); !r) return std::unexpected(r.error());
        }

        std::scoped_lock lock(m_mutex);

        std::error_code abs_ec;
        const auto src_dir = std::filesystem::absolute(src_path, abs_ec).lexically_normal().parent_path();
        std::optional<std::string> key;
        if (desc.use_cache && !abs_ec && (!m_writable.dir.empty() || !m_read_only.dir.empty())) {
            key = cache_key(desc, src_path, src_dir);
        }
        if (key) {
            // A hit is valid for the bytes on disk at this moment; an edit landing after this check
            // is equivalent to an edit landing just after a fresh compile read the file.
            for (const CacheDir* c : {&m_writable, &m_read_only}) {
                if (c->dir.empty()) continue;
                const std::string k = entry_key(*c, *key, src_dir);
                if (auto hit = lookup(entry_path(*c, k), k, src_dir)) {
                    add_dependency(*hit, src_path);
                    notify_observer(desc, *hit);
                    return std::move(*hit);
                }
            }
        }

        if (!m_global_session) {
            const SlangResult res = slang::createGlobalSession(m_global_session.writeRef());
            if (SLANG_FAILED(res) || !m_global_session) {
                m_global_session = nullptr;
                return make_error(ErrorCode::CompilationError, "Failed to initialize Slang global session");
            }
        }
        RecordingFileSystem file_system;
        auto compiled = compile_slang(desc, src_path, file_system);
        if (compiled && key && !m_writable.dir.empty() && !file_system.uncertain) {
            if (test_hook_after_compile) test_hook_after_compile();
            const std::string k = entry_key(m_writable, *key, src_dir);
            store(entry_path(m_writable, k), k, src_dir, file_system.reads, *compiled);
        }
        if (compiled) {
            add_dependency(*compiled, src_path);
            for (const auto& r : file_system.reads) {
                if (r.hash) add_dependency(*compiled, r.path);
            }
            notify_observer(desc, *compiled);
        }
        return compiled;
    }

private:
    /// Every compile input except file contents (validated per entry, so an edit overwrites the
    /// same entry instead of adding one). Include folders enter as paths relative to the source
    /// folder; nullopt (no caching) when one has no relative form.
    std::optional<std::string> cache_key(const ShaderCompileDesc& desc, const std::filesystem::path& src_path,
                                         const std::filesystem::path& src_dir) const {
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
        for (const auto& d : desc.include_dirs) {
            const auto rel = relative_to(path_from_utf8(d), src_dir);
            if (!rel) return std::nullopt;
            k += "\ninclude=" + *rel;
        }
        return k;
    }

    static std::string entry_key(const CacheDir& c, const std::string& key, const std::filesystem::path& src_dir) {
        return c.portable ? key : key + "\nroot=" + path_to_utf8(src_dir);
    }

    static std::filesystem::path entry_path(const CacheDir& c, const std::string& key) {
        const Hash128 kh = hash_bytes(key);
        char name[40];
        std::snprintf(name, sizeof(name), "%016llx%016llx.spv", static_cast<unsigned long long>(kh.a),
                      static_cast<unsigned long long>(kh.b));
        return c.dir / name;
    }

    static std::optional<CompiledShader> lookup(const std::filesystem::path& path, const std::string& key,
                                                const std::filesystem::path& src_dir) {
        const auto bytes = read_file(path);
        if (!bytes) return std::nullopt;
        auto entry = deserialize(*bytes);
        if (!entry || entry->key != key || entry->files.empty()) return std::nullopt;
        for (const auto& f : entry->files) {
            const auto content = read_file(src_dir / path_from_utf8(f.rel));
            if (!content || !(hash_bytes(*content) == f.hash)) return std::nullopt;
        }
        for (const auto& m : entry->missing) {
            // Only a confirmed absence counts: a path that now exists, or cannot be checked, misses.
            if (probe_file(src_dir / path_from_utf8(m.rel)).kind != Probe::Kind::Absent) return std::nullopt;
        }
        entry->shader.from_cache = true;
        for (const auto& f : entry->files) add_dependency(entry->shader, src_dir / path_from_utf8(f.rel));
        return std::move(entry->shader);
    }

    /// Records exactly what Slang read (no re-reading after the compile, so a file replaced meanwhile,
    /// even with its old timestamp kept, cannot pair new bytes with old SPIR-V).
    static void store(const std::filesystem::path& path, const std::string& key, const std::filesystem::path& src_dir,
                      const std::vector<RecordingFileSystem::Read>& reads, const CompiledShader& compiled) {
        CacheEntry e{.key = key, .shader = compiled};
        std::unordered_map<std::string, std::optional<Hash128>> seen;
        for (const auto& r : reads) {
            const auto rel = relative_to(r.path, src_dir);
            if (!rel) return;
            const auto [it, inserted] = seen.emplace(*rel, r.hash);
            if (!inserted) {
                if (!(it->second == r.hash)) return; // changed between two reads of one compile
                continue;
            }
            if (r.hash) {
                e.files.push_back({*rel, *r.hash});
            } else {
                e.missing.push_back({*rel, {}});
            }
        }
        if (e.files.empty()) return;
        e.shader.from_cache = false;
        write_atomically(path, serialize(e));
    }

    Result<CompiledShader> compile_slang(const ShaderCompileDesc& desc, const std::filesystem::path& src_path,
                                         RecordingFileSystem& file_system) {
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
        session_desc.fileSystem = &file_system;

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
    CacheDir m_writable;
    CacheDir m_read_only;
    std::string m_slang_tag;
    Slang::ComPtr<slang::IGlobalSession> m_global_session; // created on the first cache miss
};

#ifdef _WIN32
std::wstring env_var(const wchar_t* name) {
    wchar_t* value = nullptr;
    size_t len = 0;
    std::wstring out;
    if (_wdupenv_s(&value, &len, name) == 0 && value) out = value;
    free(value);
    return out;
}
#endif

} // namespace

namespace detail {
void reset_shader_permutations(u32 total_cap, u32 per_entry_cap) {
    auto& reg = permutations();
    const std::scoped_lock lock(reg.mutex);
    reg.entries.clear();
    reg.total = 0;
    reg.total_cap = total_cap != 0 ? total_cap : kMaxShaderPermutations;
    reg.per_entry_cap = per_entry_cap != 0 ? per_entry_cap : kMaxShaderPermutationsPerEntry;
}

void set_shader_cache_test_hook(std::function<void()> hook) {
    test_hook_after_compile = std::move(hook);
}
} // namespace detail

ShaderPermutationStats shader_permutation_stats() {
    auto& reg = permutations();
    const std::scoped_lock lock(reg.mutex);
    ShaderPermutationStats s{.total = reg.total, .total_cap = reg.total_cap, .per_entry_cap = reg.per_entry_cap};
    for (const auto& [entry, sets] : reg.entries) {
        if (sets.size() > s.max_per_entry) {
            s.max_per_entry = static_cast<u32>(sets.size());
            s.max_entry = entry;
        }
    }
    return s;
}

void set_shader_compile_observer(ShaderCompileObserver observer) {
    std::scoped_lock lock(observer_mutex);
    compile_observer = std::move(observer);
}

std::filesystem::path default_shader_cache_dir() {
#ifdef _WIN32
    if (const std::wstring v = env_var(L"YR_SHADER_CACHE_DIR"); !v.empty()) {
        if (v == L"off" || v == L"0") return {};
        return std::filesystem::path(v);
    }
    if (const std::wstring local = env_var(L"LOCALAPPDATA"); !local.empty()) {
        return std::filesystem::path(local) / "YunReal" / "shader-cache";
    }
#endif
    return {};
}

Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler() {
    CacheDir shipped;
#ifdef _WIN32
    // An explicit YR_SHADER_CACHE_DIR (package.ps1 filling the shipped cache, tests) is the only
    // cache; otherwise a cache shipped next to the exe is read and never written (the install folder
    // may be read-only), and new entries go to the per-user folder.
    if (env_var(L"YR_SHADER_CACHE_DIR").empty()) {
        std::wstring exe(32768, L'\0');
        exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
        std::error_code ec;
        const auto dir = std::filesystem::path(exe).parent_path() / "shader-cache";
        if (!exe.empty() && std::filesystem::is_directory(dir, ec)) shipped.dir = dir;
        return std::make_unique<SlangShaderCompiler>(CacheDir{default_shader_cache_dir(), false}, std::move(shipped));
    }
#endif
    return create_slang_compiler(default_shader_cache_dir());
}

std::function<Result<std::vector<u8>>()> shader_variant(ShaderCompileDesc desc, std::vector<std::filesystem::path> dependencies,
                                                        std::string define) {
    struct Shared {
        std::mutex mutex;
        std::unique_ptr<IShaderCompiler> compiler;
    };
    // Lives as long as any deferred variant does.
    static std::mutex shared_mutex;
    static std::weak_ptr<Shared> shared_weak;
    std::shared_ptr<Shared> shared;
    {
        const std::scoped_lock lock(shared_mutex);
        shared = shared_weak.lock();
        if (!shared) shared_weak = shared = std::make_shared<Shared>();
    }
    dependencies.push_back(path_from_utf8(desc.source_path));
    desc.defines.push_back(define);
    desc.observe = false;
    return [shared = std::move(shared), desc = std::move(desc), files = std::move(dependencies),
            define = std::move(define)]() -> Result<std::vector<u8>> {
        const bool mentioned = std::ranges::any_of(files, [&](const std::filesystem::path& file) {
            std::ifstream in(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {}).find(define) != std::string::npos;
        });
        if (!mentioned) return std::vector<u8>{};
        const std::scoped_lock lock(shared->mutex);
        if (!shared->compiler) {
            auto made = create_slang_compiler();
            if (!made) return std::unexpected(made.error());
            shared->compiler = std::move(*made);
        }
        auto compiled = shared->compiler->compile(desc);
        if (!compiled) return std::unexpected(compiled.error());
        return std::move(compiled->bytecode);
    };
}

Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler(std::filesystem::path cache_dir) {
    return std::make_unique<SlangShaderCompiler>(CacheDir{std::move(cache_dir), true}, CacheDir{});
}

} // namespace yr::asset
