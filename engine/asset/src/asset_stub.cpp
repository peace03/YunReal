#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"

namespace yr::asset {

Result<std::unique_ptr<IShaderCompiler>> create_slang_compiler() {
    return make_error(ErrorCode::NotImplemented,
                      "Slang runtime shader compiler is scheduled for Phase 1.");
}

Result<SceneAsset> load_gltf_scene(const std::string& /*path*/) {
    return make_error(ErrorCode::NotImplemented,
                      "fastgltf + meshoptimizer asset loader is scheduled for Phase 1.");
}

MeshAsset create_procedural_cube(f32 /*size*/) {
    return MeshAsset{.name = "procedural_cube_stub"};
}

MeshAsset create_procedural_uv_sphere(f32 /*radius*/, u32 /*rings*/, u32 /*sectors*/) {
    return MeshAsset{.name = "procedural_uv_sphere_stub"};
}

Result<void> optimize_and_build_meshlets(MeshAsset& /*mesh*/) {
    return make_error(ErrorCode::NotImplemented,
                      "meshoptimizer meshlet builder is scheduled for Phase 1.");
}

Result<ImageRgba8> load_image_rgba8(const std::string& /*path*/) {
    return make_error(ErrorCode::NotImplemented, "stb_image loader is scheduled for Phase 1.");
}

Result<void> write_png_rgba8(const std::string& /*path*/, const ImageRgba8& /*image*/) {
    return make_error(ErrorCode::NotImplemented, "stb_image_write PNG is scheduled for Phase 1.");
}

Result<void> write_hdr_rgba32f(const std::string& /*path*/,
                               u32 /*width*/,
                               u32 /*height*/,
                               const std::vector<f32>& /*rgba_floats*/) {
    return make_error(ErrorCode::NotImplemented, "stb_image_write HDR is scheduled for Phase 1.");
}

} // namespace yr::asset
