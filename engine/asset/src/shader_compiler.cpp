#include "yunreal/asset/shader_compiler.hpp"

#include <cctype>
#include <filesystem>
#include <mutex>
#include <system_error>
#include <unordered_set>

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

class SlangShaderCompiler final : public IShaderCompiler {
public:
    explicit SlangShaderCompiler(Slang::ComPtr<slang::IGlobalSession> global_session)
        : m_global_session(std::move(global_session)) {}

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

        // Configure target
        slang::TargetDesc target_desc{};
        if (desc.target == ShaderTarget::SpirV) {
            target_desc.format = SLANG_SPIRV;
            target_desc.profile = m_global_session->findProfile("spirv_1_6");
            target_desc.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
        } else {
            target_desc.format = SLANG_DXIL;
            target_desc.profile = m_global_session->findProfile("sm_6_6");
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
            for (const char* cap_name : {"spvMeshShadingEXT", "spvRayQueryKHR"}) {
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

private:
    std::mutex m_mutex;
    Slang::ComPtr<slang::IGlobalSession> m_global_session;
};

} // namespace

Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler() {
    Slang::ComPtr<slang::IGlobalSession> global_session;
    const SlangResult res = slang::createGlobalSession(global_session.writeRef());
    if (SLANG_FAILED(res) || !global_session) {
        return make_error(ErrorCode::CompilationError, "Failed to initialize Slang global session");
    }
    return std::make_unique<SlangShaderCompiler>(std::move(global_session));
}

} // namespace yr::asset
