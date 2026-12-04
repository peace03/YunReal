#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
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
};

/// Compiles Slang shaders to SPIR-V/DXIL and extracts reflection metadata (Phase 1).
class IShaderCompiler {
public:
    virtual ~IShaderCompiler() = default;

    [[nodiscard]] virtual Result<CompiledShader> compile(const ShaderCompileDesc& desc) = 0;
};

/// Disk cache folder used by create_slang_compiler(): `YR_SHADER_CACHE_DIR` when set ("off" or "0"
/// disables the cache), else `<exe dir>/shader-cache` when that folder exists (shipped by package.ps1),
/// else `%LOCALAPPDATA%/YunReal/shader-cache`. Empty = no cache.
[[nodiscard]] std::filesystem::path default_shader_cache_dir();

/// Creates the default Slang runtime compiler instance with the default_shader_cache_dir() cache.
[[nodiscard]] Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler();

/// Same, with an explicit cache folder (empty = no cache). Entries are keyed by content, not by
/// absolute path: every file the compile read (#include / import, transitively) is re-hashed on each
/// lookup, so an edited shader never reuses stale SPIR-V. The Slang global session is created only on
/// the first cache miss.
[[nodiscard]] Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler(std::filesystem::path cache_dir);

} // namespace yr::asset
