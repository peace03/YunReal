#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace yr::render {

/// Camera, exposure and head placement of one portrait frame. Metres; +z points out of the face.
struct PortraitView {
    Vec3 eye{-0.004f, -0.018f, 1.53f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    f32 tan_half_fov = 0.128333f; ///< vertical
    f32 focus_distance = 1.445f;
    f32 aperture = 0.0085f; ///< lens radius
    f32 exposure = 1.85f;
    f32 backdrop = 1.0f; ///< studio backdrop level after exposure
    Mat4 head_pose{1.0f};
    f32 key_yaw = -44.0f; ///< direction of the key soft box from the head, degrees (0 = from the camera)
    f32 key_pitch = 43.0f;
    f32 key_level = 1.0f; ///< multipliers of the three soft boxes
    f32 fill_level = 1.0f;
    f32 rim_level = 1.0f;
    f32 fill_yaw = 87.0f; ///< direction of the fill box, as for the key
    f32 fill_pitch = 15.0f;
    Vec3 key_tint{1.0f}; ///< multiplies the colour of the key soft box
    f32 mouth_open = 0.0f; ///< 0 = closed, 1 = the packaged open mouth (persons with "mouth_open_shift")
    bool matte = false;    ///< also write the coverage of the person, for composite() over another picture
};

/// Puts the key soft box where a directional light of a scene is, fixed in the world whatever the camera does, and drops
/// the studio rim. `to_light` points from the head to the light, `colour` is linear, `lux` its illuminance: 95 000 lux
/// (a clear sun) gives the studio key level. The fill stands in for the light of the sky and the surroundings.
void set_main_light(PortraitView& view, const Vec3& to_light, const Vec3& colour, f32 lux);

struct PortraitPoolDesc {
    std::filesystem::path package;    ///< assets/third_party/nobody/human_pool.yhpool
    std::filesystem::path shader_dir; ///< shaders/third_party/nobody
    u32 width = 1920;
    u32 height = 1080;
};

/// Bytes of GPU memory under one name.
struct PortraitMemory {
    std::string name;
    u64 bytes = 0;
};

/// What all portrait persons share: programs, base topology, spectral and light tables, 3D skin cells, the picture's targets
/// and work buffers. Persons keep it alive. Work buffers grow to the largest person.
class PortraitPool {
public:
    /// Loads the pool file and grows the shared skin cells on the GPU (blocks).
    [[nodiscard]] static Result<std::shared_ptr<PortraitPool>> create(rhi::IRhiDevice& device, const PortraitPoolDesc& desc);
    virtual ~PortraitPool() = default;

    /// Tone-mapped RGBA8 picture of the last record() of any person.
    [[nodiscard]] virtual rhi::TextureHandle output() const noexcept = 0;
    [[nodiscard]] virtual u64 memory_bytes() const noexcept = 0;
    /// Largest first.
    [[nodiscard]] virtual std::vector<PortraitMemory> memory() const = 0;
};

enum class PortraitMaps : u8 {
    AsPackaged,
    Compact, ///< block-compressed skin and eye maps, skin cells of the pool
    Exact,   ///< full maps; the person's own cells when the file has them
};

struct PortraitRendererDesc {
    std::filesystem::path person; ///< a .yhuman file of the pool's topology
    /// Hair, beard, brows, lashes and face fuzz, drawn by compute shaders without triangles. Off = the bald head of E1,
    /// with no extra memory or passes.
    bool hair = false;
    PortraitMaps maps = PortraitMaps::AsPackaged;
};

/// Experimental (off by default): close-up portrait renderer ported from "Nobody" (EddizEge/nobody, MIT).
/// Nothing in the engine creates it; a caller does, and only then are its files, shaders and GPU memory loaded.
/// One object is one person: spectral two-layer skin colour, 0.5-4 mm scattering and light through the ears, 3D skin
/// cells, refracted eyes, three LTC soft boxes with a shadow atlas and one skin-to-skin bounce.
class PortraitRenderer {
public:
    /// Loads the person and generates the skin maps on the GPU (several submissions, blocks).
    [[nodiscard]] static Result<std::unique_ptr<PortraitRenderer>> create(std::shared_ptr<PortraitPool> pool, const PortraitRendererDesc& desc);
    virtual ~PortraitRenderer() = default;

    /// Records one frame into an open command list (outside any render pass). History builds up over frames; when another
    /// person of the pool recorded the last frame, this one starts with a camera cut (its light maps keep their history).
    [[nodiscard]] virtual Result<void> record(rhi::IRhiCommandList& cmd, const PortraitView& view) = 0;
    /// Draws the person of the last record() over `target`, a render target of another renderer's picture seen with the
    /// same camera. The record() must have had `matte` set and `backdrop` 0. Pixels where `scene_depth` (reverse Z) is
    /// nearer than `depth_limit` keep what they show.
    [[nodiscard]] virtual Result<void> composite(rhi::IRhiCommandList& cmd, rhi::TextureHandle target, rhi::Format target_format,
                                                 rhi::TextureHandle scene_depth, f32 depth_limit) = 0;
    /// Height (m, package frame) of the lowest point of the person: the soles of a person with a body, 0 without one.
    [[nodiscard]] virtual f32 foot_height() const noexcept = 0;
    /// Drops all temporal history (camera cut).
    virtual void reset_history() = 0;
    /// Head pose the person was measured in.
    [[nodiscard]] virtual Mat4 rest_pose() const = 0;
    /// The pool's picture.
    [[nodiscard]] virtual rhi::TextureHandle output() const noexcept = 0;
    /// GPU memory of this person alone.
    [[nodiscard]] virtual u64 memory_bytes() const noexcept = 0;
    /// Largest first.
    [[nodiscard]] virtual std::vector<PortraitMemory> memory() const = 0;
};

} // namespace yr::render
