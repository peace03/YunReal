#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"

namespace yr::asset {

Result<SceneAsset> load_gltf_scene(const std::string& /*path*/) {
    return make_error(ErrorCode::NotImplemented,
                      "fastgltf + meshoptimizer asset loader is scheduled for Phase 1.");
}

} // namespace yr::asset
