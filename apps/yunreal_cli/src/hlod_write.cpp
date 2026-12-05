// ECR-G09 HLOD baker output encoding (see hlod_baker.hpp): atlas tiles at every mip level (the
// source's own mips times the material factor in linear space) and the GLB.
#include "hlod_baker.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace yr::cli::hlod_detail {

namespace {

[[nodiscard]] f32 to_linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
[[nodiscard]] f32 to_srgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}
[[nodiscard]] u8 to_u8(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

/// Appends `json` and `bin` as a GLB 2.0 container.
[[nodiscard]] std::vector<u8> make_glb(std::string json, std::vector<u8> bin) {
    while (json.size() % 4) json.push_back(' ');
    while (bin.size() % 4) bin.push_back(0);
    std::vector<u8> out;
    auto put = [&](u32 v) { for (u32 i = 0; i < 4; ++i) out.push_back(static_cast<u8>(v >> (8 * i))); };
    put(0x46546C67u);
    put(2);
    put(static_cast<u32>(12 + 8 + json.size() + 8 + bin.size()));
    put(static_cast<u32>(json.size()));
    put(0x4E4F534Au);
    out.insert(out.end(), json.begin(), json.end());
    put(static_cast<u32>(bin.size()));
    put(0x004E4942u);
    out.insert(out.end(), bin.begin(), bin.end());
    return out;
}

template <typename T>
void append(std::vector<u8>& bin, const T& value) {
    const auto* p = reinterpret_cast<const u8*>(&value);
    bin.insert(bin.end(), p, p + sizeof(T));
}

[[nodiscard]] std::string num(f32 v) {
    char buf[32];
    const auto r = std::to_chars(buf, buf + sizeof(buf), v);
    return {buf, r.ptr};
}

} // namespace

void write_tile(std::span<asset::ImageRgba8> levels, u32 cx, u32 tile, const asset::ImageRgba8& src,
                std::array<f32, 4> factor, f32 cutoff, f32 atlas_cutoff) {
    const auto chain = asset::generate_mip_chain(src, true); // the chain the runtime builds for `src`
    const f32 c = std::min(cutoff, 0.999f), t = std::clamp(atlas_cutoff, 0.001f, 0.999f);
    for (usize l = 0; l < levels.size(); ++l) {
        const u32 s = std::max(1u, tile >> l);
        // Same screen size: the source level whose texels per tile match this level's.
        usize j = 0;
        while (j + 1 < chain.size() && chain[j + 1].width >= s && chain[j + 1].height >= s) ++j;
        const asset::ImageRgba8 img = asset::resize_rgba8(chain[j], s, s);
        asset::ImageRgba8& dst = levels[l];
        const u32 ox = cx * kCellTiles * s;
        for (u32 y = 0; y < s; ++y) {
            for (u32 x = 0; x < kCellTiles * s; ++x) {
                const u8* p = &img.pixels[(static_cast<usize>(y) * s + x % s) * 4];
                u8* d = &dst.pixels[(static_cast<usize>(y) * dst.width + ox + x) * 4];
                for (u32 k = 0; k < 3; ++k) {
                    d[k] = factor[k] == 1.0f ? p[k] : to_u8(to_srgb(to_linear(p[k] / 255.0f) * factor[k]));
                }
                const f32 a = p[3] / 255.0f * factor[3];
                // Unchanged when the tile's cutoff is the atlas's; else c -> t, piecewise linear.
                d[3] = cutoff <= 0.0f   ? u8{255}
                       : c == t         ? to_u8(a)
                       : a < c          ? to_u8(t * a / c)
                                        : to_u8(t + (1.0f - t) * (a - c) / (1.0f - c));
            }
        }
    }
}

/// GLB with POSITION/NORMAL/TEXCOORD_0 + u32 indices; one primitive, material and image per `prims`.
Result<std::vector<u8>> encode_glb(std::span<const BakeVertex> verts, std::span<const u32> indices,
                                   std::span<const GlbPrimitive> prims) {
    // Upper bound of the JSON (numbers are short): checked before any allocation.
    u64 json_bound = 4096;
    for (const auto& p : prims) json_bound += 768 + p.image_uri.size() + p.mr_uri.size();
    if (!fits_glb(verts.size(), indices.size(), json_bound)) {
        return make_error(ErrorCode::InvalidArgument,
                          "merged mesh too large for GLB (" + std::to_string(verts.size()) + " vertices, " +
                              std::to_string(indices.size()) + " indices)");
    }
    std::array<f32, 3> lo{}, hi{};
    lo.fill(std::numeric_limits<f32>::max());
    hi.fill(std::numeric_limits<f32>::lowest());
    std::vector<u8> bin;
    for (const auto& v : verts) {
        for (u32 a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], v.p[a]);
            hi[a] = std::max(hi[a], v.p[a]);
        }
        append(bin, v.p);
    }
    for (const auto& v : verts) append(bin, v.n);
    for (const auto& v : verts) append(bin, v.uv);
    for (const u32 i : indices) append(bin, i);
    const usize vc = verts.size();
    std::string primitives, materials, textures, images, index_accessors;
    usize tex_count = 0;
    auto add_texture = [&](const std::string& uri, bool repeat) {
        const std::string t = std::to_string(tex_count);
        textures += (tex_count == 0 ? "" : ",") + std::string(R"({"source":)") + t + R"(,"sampler":)" +
                    (repeat ? "1" : "0") + "}";
        images += (tex_count++ == 0 ? "" : ",") + std::string(R"({"uri":")") + uri + R"("})";
        return t;
    };
    for (usize i = 0; i < prims.size(); ++i) {
        const GlbPrimitive& p = prims[i];
        const std::string k = std::to_string(i);
        const std::string sep = i == 0 ? "" : ",";
        primitives += sep + R"({"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":)" +
                      std::to_string(3 + i) + R"(,"material":)" + k + "}";
        const auto& f = p.base_color_factor;
        const std::string base_tex = add_texture(p.image_uri, p.repeat);
        const std::string mr_tex = p.mr_uri.empty() ? std::string() : add_texture(p.mr_uri, p.repeat);
        materials += sep + R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":)" + base_tex +
                     (mr_tex.empty() ? "" : R"(},"metallicRoughnessTexture":{"index":)" + mr_tex) +
                     R"(},"baseColorFactor":[)" + num(f[0]) + "," + num(f[1]) + "," + num(f[2]) + "," + num(f[3]) +
                     R"(],"metallicFactor":)" + num(p.metallic) + R"(,"roughnessFactor":)" + num(p.roughness) + "}" +
                     (p.alpha_cutoff > 0.0f ? R"(,"alphaMode":"MASK","alphaCutoff":)" + num(p.alpha_cutoff) : "") +
                     R"(,"doubleSided":)" + (p.double_sided ? "true" : "false") + "}";
        index_accessors += R"(,{"bufferView":3,"byteOffset":)" + std::to_string(static_cast<u64>(p.first) * 4) +
                           R"(,"componentType":5125,"count":)" + std::to_string(p.count) + R"(,"type":"SCALAR"})";
    }
    const std::string json =
        R"({"asset":{"version":"2.0","generator":"yunreal_cli hlod bake"},"scene":0,"scenes":[{"nodes":[0]}],)"
        R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[)" + primitives + R"(]}],"materials":[)" + materials +
        R"(],"textures":[)" + textures +
        R"(],"samplers":[{"wrapS":33071,"wrapT":33071},{"wrapS":10497,"wrapT":10497}],"images":[)" + images +
        R"(],"buffers":[{"byteLength":)" + std::to_string(bin.size()) + R"(}],"bufferViews":[)"
        R"({"buffer":0,"byteOffset":0,"byteLength":)" + std::to_string(vc * 12) + R"(,"target":34962},)"
        R"({"buffer":0,"byteOffset":)" + std::to_string(vc * 12) + R"(,"byteLength":)" + std::to_string(vc * 12) +
        R"(,"target":34962},{"buffer":0,"byteOffset":)" + std::to_string(vc * 24) + R"(,"byteLength":)" +
        std::to_string(vc * 8) + R"(,"target":34962},{"buffer":0,"byteOffset":)" + std::to_string(vc * 32) +
        R"(,"byteLength":)" + std::to_string(indices.size() * 4) + R"(,"target":34963}],"accessors":[)"
        R"({"bufferView":0,"componentType":5126,"count":)" + std::to_string(vc) + R"(,"type":"VEC3","min":[)" +
        num(lo[0]) + "," + num(lo[1]) + "," + num(lo[2]) + "],\"max\":[" + num(hi[0]) + "," + num(hi[1]) + "," +
        num(hi[2]) + R"(]},{"bufferView":1,"componentType":5126,"count":)" + std::to_string(vc) +
        R"(,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":)" + std::to_string(vc) +
        R"(,"type":"VEC2"})" + index_accessors + "]}";
    return make_glb(json, std::move(bin));
}

} // namespace yr::cli::hlod_detail
