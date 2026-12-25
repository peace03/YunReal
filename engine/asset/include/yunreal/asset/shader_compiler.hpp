#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace yr::asset {

enum class ShaderTarget {
    SpirV = 0,
    Dxil,
};

struct ShaderCompileDesc {
    std::string source_path;
    std::string entry_point = "main";
    ShaderTarget target = ShaderTarget::SpirV;
    std::vector<std::string> include_dirs;
    std::vector<std::string> defines;
    bool debug_info = true;
    bool use_cache = true; ///< false for one-shot sources (e.g. uniquely named temp files)
    bool observe = true;   ///< false: not reported to the compile observer (hot reload rebuilds)
};

struct ShaderBindingReflection {
    std::string name;
    u32 set = 0;
    u32 binding = 0;
    std::string kind;
};

struct CompiledShader {
    std::vector<u8> bytecode;
    std::vector<ShaderBindingReflection> bindings;
    std::string diagnostics;
    bool from_cache = false; ///< true when served from the SPIR-V disk cache (no Slang compile ran).
    /// The source and every file it included or imported (absolute paths).
    std::vector<std::filesystem::path> dependencies;
};

/// Compiles Slang shaders to SPIR-V/DXIL and extracts reflection metadata (Phase 1).
class IShaderCompiler {
public:
    virtual ~IShaderCompiler() = default;

    [[nodiscard]] virtual Result<CompiledShader> compile(const ShaderCompileDesc& desc) = 0;
};

/// Phase G2-b hot reload: called (any thread) after every successful compile of a desc with
/// `observe`. Process-wide; an empty function removes it.
using ShaderCompileObserver = std::function<void(const ShaderCompileDesc&, const CompiledShader&)>;
void set_shader_compile_observer(ShaderCompileObserver observer);

/// Phase G4-c shader permutation cap: a permutation is one (source file, entry point, defines) this
/// process compiled or loaded from the cache. compile() refuses a new one past a cap, so a feature
/// that multiplies defines fails its first test instead of growing load times unnoticed. Quality
/// presets and hardware tiers are runtime constants; they must not add permutations.
/// Descs with use_cache or observe off (one-shot and hot reload sources) are not counted.
struct ShaderPermutationStats {
    u32 total = 0;             ///< distinct permutations of this process
    u32 max_per_entry = 0;     ///< most define sets of one entry point
    std::string max_entry;     ///< "file:entry" of max_per_entry
    u32 total_cap = 0;
    u32 per_entry_cap = 0;
};
inline constexpr u32 kMaxShaderPermutationsPerEntry = 8;
inline constexpr u32 kMaxShaderPermutations = 256;
[[nodiscard]] ShaderPermutationStats shader_permutation_stats();

/// Writable disk cache folder: `YR_SHADER_CACHE_DIR` when set ("off" or "0" disables the cache),
/// else `%LOCALAPPDATA%/YunReal/shader-cache`. Empty = no cache.
[[nodiscard]] std::filesystem::path default_shader_cache_dir();

/// Creates the default Slang runtime compiler. With `YR_SHADER_CACHE_DIR` set, that folder is the
/// only cache. Otherwise new entries go to default_shader_cache_dir() (keyed per source folder, so
/// several engine checkouts do not overwrite each other) and a `<exe dir>/shader-cache` folder
/// shipped by package.ps1 is read but never written.
[[nodiscard]] Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler();

/// Deferred compile of `desc` with one more define, for a variant most sessions never need. The result
/// is empty when neither the source nor its `dependencies` mention the define (nothing is compiled).
/// All of them share one compiler, made on the first call. Not observed, not a counted permutation.
[[nodiscard]] std::function<Result<std::vector<u8>>()> shader_variant(ShaderCompileDesc desc,
                                                                      std::vector<std::filesystem::path> dependencies,
                                                                      std::string define);

/// Same, with one explicit cache folder (empty = no cache), keyed without any absolute path so it
/// can be shipped. An entry stores the hash of every byte Slang read (#include / import,
/// transitively) and every path it probed and did not find; a lookup must see the same bytes and the
/// same absences, so an edited or newly shadowing shader never reuses stale SPIR-V. The Slang
/// global session is created only on the first cache miss.
[[nodiscard]] Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler(std::filesystem::path cache_dir);

namespace detail {
/// Test only: called after a successful compile, before its cache entry is written.
void set_shader_cache_test_hook(std::function<void()> hook);
/// Test only: forgets every counted permutation and replaces the caps (0 = the defaults).
void reset_shader_permutations(u32 total_cap = 0, u32 per_entry_cap = 0);
} // namespace detail

} // namespace yr::asset
