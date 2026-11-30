#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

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
};

/// Compiles Slang shaders to SPIR-V/DXIL and extracts reflection metadata (Phase 1).
class IShaderCompiler {
public:
    virtual ~IShaderCompiler() = default;

    [[nodiscard]] virtual Result<CompiledShader> compile(const ShaderCompileDesc& desc) = 0;
};

/// Creates the default Slang runtime compiler instance.
[[nodiscard]] Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler();

} // namespace yr::asset
