#include "portrait_bake.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <optional>

namespace yr::render::portrait {
namespace {

using rhi::BlendEquation;
using rhi::Format;

constexpr f32 kTexelMm = 0.1953125f; // 400 mm / 2048

/// Uniform `u` of map_generator.slang.
struct MapConstants {
    u32 size = kSkinMapSize;
    f32 cell_mm = kTexelMm;
    u32 seed = 0;
    u32 tiles = 64;
    std::array<f32, 8> shape{};
    std::array<f32, 4> window{}; ///< crease quarter: origin (mm), mm per texel; moment pass: layer rectangle
    std::array<f32, 8> strength{};
    std::array<f32, 4> person{}; ///< depth of the fold over the jaw
};
static_assert(sizeof(MapConstants) == 112);

struct Target {
    rhi::TextureHandle texture;
    Format format = Format::Unknown;
    u32 mip = 0;
    u32 layer = 0;
};
struct MapPass {
    ShaderPath vertex{"map_generator", "bake_fullscreen_vs"};
    std::string_view fragment;
    Target target;
    bool clear = false;
    std::optional<BlendEquation> blend{};
    u8 write_mask = rhi::kColorWriteAll;
    ResourceTable resources{};
    u32 vertices = 3;
    u32 instances = 1;
    std::array<u32, 4> rect{};
};

class SkinBaker {
public:
    SkinBaker(PortraitGpu& gpu, const PortraitPackage& package, const SkinCells& cells)
        : gpu_(gpu), package_(package), cells_(cells), scratch_(gpu) {}

    SkinMaps bake() {
        if (auto p = read_person_settings(package_)) person_ = *p;
        else gpu_.fail(p.error());
        create();
        creases();
        moment();
        relief();
        ears();
        eyelids_and_pores();
        colours();
        gpu_.table.clear();
        return maps_;
    }

private:
    void table_buffer(std::string_view shader_name, std::string_view entry) {
        gpu_.table[std::string(shader_name)] = scratch_.keep(gpu_.buffer(entry, read_entry(gpu_, package_, entry).bytes));
    }
    void table_texture(std::string_view shader_name, std::string_view entry) {
        gpu_.table[std::string(shader_name)] = scratch_.keep(entry_texture(gpu_, package_, entry, Format::RGBA16_FLOAT));
    }
    Target scratch_target(Format format) {
        return {scratch_.keep(gpu_.texture({.width = kSkinMapSize, .height = kSkinMapSize, .format = format, .render_target = true,
                                            .debug_name = "portrait_bake"})), format};
    }
    rhi::BufferHandle map_constants(const std::array<f32, 4>& window = {}) {
        const MapConstants c{.seed = person_.seed, .shape = person_.shape, .window = window, .strength = person_.strength,
                             .person = {person_.jaw_fold, 0.0f, 0.0f, 0.0f}};
        return scratch_.keep(gpu_.uniform("bake_constants", c));
    }
    Target height(u32 layer, u32 mip = 0) const { return {maps_.height, Format::R16_FLOAT, mip, layer}; }
    Target colour(u32 layer, u32 mip = 0) const { return {maps_.colour, Format::RGBA8_UNORM, mip, layer}; }

    void draw(rhi::IRhiCommandList& cmd, const MapPass& p) {
        const u32 size = std::max(1u, kSkinMapSize >> p.target.mip);
        cmd.begin_render_pass({.color_targets = {p.target.texture}, .clear_colors = {{.rgba = {0, 0, 0, 0}, .should_clear = p.clear}},
                               .clear_depth = false, .width = size, .height = size, .debug_name = std::string(p.fragment),
                               .color_mip_level = p.target.mip, .color_array_slice = p.target.layer});
        if (gpu_.bind(cmd, p.vertex, p.fragment,
                      {.colours = {p.target.format}, .blend = p.blend.has_value(), .equation = p.blend.value_or(BlendEquation::Alpha),
                       .write_masks = {p.write_mask}},
                      p.resources)) {
            if (p.rect[2] != 0) cmd.set_viewport_rect(p.rect[0], p.rect[1], p.rect[2], p.rect[3]);
            cmd.draw({.vertex_count = p.vertices, .instance_count = p.instances});
        }
        cmd.end_render_pass();
    }
    void mips(rhi::IRhiCommandList& cmd, Target t) {
        const std::string_view entry = t.format == Format::R16_FLOAT ? "mip_fs_r16" : "mip_fs_rgba8";
        for (u32 m = 1; m < kSkinMapMips; ++m) {
            draw(cmd, {.fragment = entry, .target = {t.texture, t.format, m, t.layer}, .clear = true,
                       .resources = {{"K", {t.texture, m - 1, t.layer}}}});
        }
    }
    MapPass quads(std::string_view vertex, std::string_view fragment, Target target, std::string_view instances_name, bool clear,
                  BlendEquation blend) {
        const auto it = gpu_.table.find(instances_name);
        const u32 count = it == gpu_.table.end() ? 0u : instance_counts_[std::string(instances_name)];
        return {.vertex = {"map_generator", vertex}, .fragment = fragment, .target = target, .clear = clear, .blend = blend, .vertices = 6,
                .instances = count};
    }
    void instance_table(std::string_view shader_name, std::string_view entry) {
        table_buffer(shader_name, entry);
        const PackageEntry* e = package_.find(entry);
        instance_counts_[std::string(shader_name)] = e == nullptr ? 0u : e->shape[0];
    }

    void create() {
        maps_.height = gpu_.texture({.width = kSkinMapSize, .height = kSkinMapSize, .mip_levels = kSkinMapMips, .format = Format::R16_FLOAT,
                                     .render_target = true, .debug_name = "portrait_skin_height", .array_size = 8});
        maps_.colour = gpu_.texture({.width = kSkinMapSize, .height = kSkinMapSize, .mip_levels = kSkinMapMips, .format = Format::RGBA8_UNORM,
                                     .render_target = true, .debug_name = "portrait_skin_colour", .array_size = 3});
        table_texture("P", "skin_fields");
        table_texture("B", "skin_colour_fields");
        table_texture("learned_grid", "learned_grids");
        table_buffer("crease_grid", "crease_grid");
        table_buffer("crease_list", "crease_list");
        table_buffer("crease_parts", "crease_parts");
        table_buffer("spot_grid", "spot_grid");
        table_buffer("spot_list", "spot_list");
        table_buffer("spot_strokes", "spot_strokes");
        table_buffer("ear_map_data", "ear_map");
        const auto linear = gpu_.sampler({.max_anisotropy = 8.0f, .debug_name = "portrait_bake"});
        for (const auto& [name, r] : std::initializer_list<std::pair<const char*, Resource>>{
                 {"linear_sampler", linear}, {"node_table", cells_.nodes}, {"cell_records", cells_.records}, {"follicle_grid", cells_.pore_list},
                 {"height_layers", maps_.height}, {"height_layer4", {maps_.height, 0, 4}}, {"u", map_constants()}}) {
            gpu_.table[name] = r;
        }
    }

    /// Wrinkle network, four overlapping quarters at half the texel size.
    void creases() {
        for (u32 layer = 0; layer < 4; ++layer) {
            const f32 margin = -3.125f;
            const auto u = map_constants({margin + (layer % 2 ? 200.0f : 0.0f), margin + (layer / 2 ? 200.0f : 0.0f), 206.25f / 2048.0f, 0.0f});
            for (u32 q = 0; q < 4; ++q) { // separate submissions: the pass is long
                gpu_.run([&](rhi::IRhiCommandList& cmd) {
                    draw(cmd, {.fragment = "crease_fs", .target = height(layer), .clear = q == 0, .resources = {{"u", u}},
                               .rect = {(q % 2) * 1024, (q / 2) * 1024, 1024, 1024}});
                });
            }
            gpu_.run([&](rhi::IRhiCommandList& cmd) { mips(cmd, height(layer)); });
        }
    }

    /// Slope variance of the wrinkles, for pixels too coarse to see them.
    void moment() {
        const PackageArray p = read_entry(gpu_, package_, "param_layers");
        const usize bytes = p.bytes.size() / 2;
        for (u32 l = 0; l < 2; ++l) gpu_.upload(maps_.colour, std::span(p.bytes).subspan(l * bytes, bytes), l + 1);
        const auto u = map_constants({0.0f, 0.0f, 0.0f, 1024.0f});
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, {.fragment = "crease_moment_fs", .target = colour(1), .resources = {{"u", u}}, .rect = {1024, 1024, 1024, 1024}});
            mips(cmd, colour(1));
            mips(cmd, colour(2));
        });
    }

    void relief() {
        instance_table("strokes", "dictionary_strokes");
        const Target dictionary = scratch_target(Format::R16_FLOAT);
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, {.fragment = "relief_fs", .target = height(4), .clear = true});
            draw(cmd, quads("stroke_quad_vs", "dictionary_fs", dictionary, "strokes", true, BlendEquation::Min));
            draw(cmd, {.fragment = "add_dictionary_fs", .target = height(4), .blend = BlendEquation::Add, .resources = {{"K", dictionary.texture}}});
        });
        instance_table("strokes", "groove_strokes");
        instance_table("atoms", "relief_atoms");
        const Target groove = scratch_target(Format::RGBA16_FLOAT);
        const Target atoms = scratch_target(Format::R16_FLOAT);
        gpu_.table["groove_mask"] = groove.texture;
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, quads("stroke_quad_vs", "groove_mask_fs", groove, "strokes", true, BlendEquation::Max));
            draw(cmd, quads("atom_quad_vs", "atom_height_fs", atoms, "atoms", true, BlendEquation::Add));
            draw(cmd, {.fragment = "learned_height_fs", .target = height(4), .blend = BlendEquation::AlphaFade, .resources = {{"K", atoms.texture}}});
        });
    }

    void ears() {
        instance_table("atoms", "ear_relief_atoms");
        const Target flat = scratch_target(Format::R16_FLOAT);
        const Target tile = scratch_target(Format::R16_FLOAT);
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, quads("atom_quad_vs", "atom_height_fs", flat, "atoms", true, BlendEquation::Add));
            draw(cmd, {.fragment = "ear_height_fs", .target = height(4), .blend = BlendEquation::AlphaFade, .resources = {{"K", flat.texture}}});
            draw(cmd, quads("ear_atom_quad_vs", "atom_height_fs", tile, "atoms", true, BlendEquation::Add));
            draw(cmd, {.fragment = "ear_tile_fs", .target = height(6), .clear = true, .resources = {{"K", tile.texture}}});
            mips(cmd, height(6));
        });
    }

    void eyelids_and_pores() {
        const ResourceTable parameters{{"K", {maps_.colour, 0, 1}}};
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, {.fragment = "eyelid_height_fs", .target = height(7), .clear = true});
            mips(cmd, height(7));
            mips(cmd, height(4));
            draw(cmd, {.vertex = {"map_generator", "pore_quad_vs"}, .fragment = "pore_fs", .target = height(5), .clear = true,
                       .blend = BlendEquation::Add, .resources = parameters, .vertices = 6, .instances = cells_.pores});
        });
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, {.fragment = "microline_fs", .target = height(5), .blend = BlendEquation::Add, .resources = parameters});
            mips(cmd, height(5));
        });
    }

    void colours() {
        const Target atoms = scratch_target(Format::RG16_FLOAT);
        const Target ear_atoms = scratch_target(Format::RG16_FLOAT);
        instance_table("atoms", "colour_atoms");
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, {.fragment = "base_colour_fs", .target = colour(0), .clear = true});
            draw(cmd, quads("atom_quad_vs", "atom_colour_fs", atoms, "atoms", true, BlendEquation::Add));
            draw(cmd, {.fragment = "learned_colour_fs", .target = colour(0), .blend = BlendEquation::AlphaFade,
                       .write_mask = rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteA, .resources = {{"K", atoms.texture}}});
            draw(cmd, {.fragment = "learned_sheen_fs", .target = colour(0), .blend = BlendEquation::Add, .write_mask = rhi::kColorWriteA});
        });
        instance_table("atoms", "ear_colour_atoms");
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            draw(cmd, quads("atom_quad_vs", "atom_colour_fs", ear_atoms, "atoms", true, BlendEquation::Add));
            draw(cmd, {.fragment = "ear_colour_fs", .target = colour(0), .blend = BlendEquation::Modulate2x, .resources = {{"K", ear_atoms.texture}}});
            mips(cmd, colour(0));
        });
    }

    PortraitGpu& gpu_;
    const PortraitPackage& package_;
    const SkinCells& cells_;
    BakeScratch scratch_;
    SkinMaps maps_;
    PersonSettings person_;
    std::map<std::string, u32> instance_counts_;
};

} // namespace

Result<SkinMaps> bake_skin_maps(PortraitGpu& gpu, const PortraitPackage& package, const SkinCells& cells) {
    const SkinMaps maps = SkinBaker(gpu, package, cells).bake();
    if (auto r = gpu.status(); !r) return std::unexpected(r.error());
    return maps;
}

} // namespace yr::render::portrait
