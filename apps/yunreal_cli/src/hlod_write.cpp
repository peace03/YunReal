// ECR-G09 HLOD baker output encoding (see hlod_baker.hpp): atlas tiles (prefiltered through the
// mip chain, resampled in linear space, times the material factor, back to sRGB) and the GLB.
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

/// Bilinear sample of `src` (clamped) at normalized (u, v); returns linear-space rgb + alpha.
[[nodiscard]] std::array<f32, 4> sample(const asset::ImageRgba8& src, f32 u, f32 v) {
    const f32 x = std::clamp(u * static_cast<f32>(src.width) - 0.5f, 0.0f, static_cast<f32>(src.width - 1));
    const f32 y = std::clamp(v * static_cast<f32>(src.height) - 0.5f, 0.0f, static_cast<f32>(src.height - 1));
    const u32 x0 = static_cast<u32>(x), y0 = static_cast<u32>(y);
    const u32 x1 = std::min(x0 + 1, src.width - 1), y1 = std::min(y0 + 1, src.height - 1);
    const f32 fx = x - static_cast<f32>(x0), fy = y - static_cast<f32>(y0);
    std::array<f32, 4> out{};
    for (u32 c = 0; c < 4; ++c) {
        auto at = [&](u32 px, u32 py) {
            const f32 raw = static_cast<f32>(src.pixels[(static_cast<usize>(py) * src.width + px) * 4 + c]) / 255.0f;
            return c < 3 ? to_linear(raw) : raw;
        };
        const f32 top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx;
        const f32 bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
        out[c] = top + (bottom - top) * fy;
    }
    return out;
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

/// Writes one `tile`-sized square at (ox, oy) of `atlas`: the texture (prefiltered through its mip
/// chain) times the material factor, with a `pad`-texel clamped border against bilinear bleeding.
// ponytail: the border only covers the first log2(pad) atlas mips; tiles bleed into each other at
// the smallest mips. Sub-pixel foliage cards showed it (grey grass), so alpha-tested textures get
// their own image (hlod_baker.cpp pages); opaque tiles still share one atlas.
void write_tile(asset::ImageRgba8& atlas, u32 ox, u32 oy, u32 tile, u32 pad, const asset::ImageRgba8& src,
                std::array<f32, 4> factor, f32 cutoff) {
    const u32 inner = tile - 2 * pad;
    const auto chain = asset::generate_mip_chain(src, true);
    usize level = 0;
    while (level + 1 < chain.size() && chain[level + 1].width >= inner && chain[level + 1].height >= inner) ++level;
    const asset::ImageRgba8& img = chain[level];
    for (u32 ty = 0; ty < tile; ++ty) {
        for (u32 tx = 0; tx < tile; ++tx) {
            const f32 u = (static_cast<f32>(tx) - static_cast<f32>(pad) + 0.5f) / static_cast<f32>(inner);
            const f32 v = (static_cast<f32>(ty) - static_cast<f32>(pad) + 0.5f) / static_cast<f32>(inner);
            const auto s = sample(img, u, v);
            u8* dst = &atlas.pixels[(static_cast<usize>(oy + ty) * atlas.width + ox + tx) * 4];
            for (u32 c = 0; c < 3; ++c) dst[c] = to_u8(to_srgb(s[c] * factor[c]));
            dst[3] = cutoff <= 0.0f || s[3] * factor[3] >= cutoff ? u8{255} : u8{0};
        }
    }
}

/// GLB with POSITION/NORMAL/TEXCOORD_0 + u32 indices; one primitive, material and image per `prims`.
Result<std::vector<u8>> encode_glb(std::span<const BakeVertex> verts, std::span<const u32> indices,
                                   std::span<const GlbPrimitive> prims) {
    // Upper bound of the JSON (numbers are short): checked before any allocation.
    u64 json_bound = 4096;
    for (const auto& p : prims) json_bound += 512 + p.image_uri.size();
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
    for (usize i = 0; i < prims.size(); ++i) {
        const GlbPrimitive& p = prims[i];
        const std::string k = std::to_string(i);
        const std::string sep = i == 0 ? "" : ",";
        primitives += sep + R"({"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":)" +
                      std::to_string(3 + i) + R"(,"material":)" + k + "}";
        const auto& f = p.base_color_factor;
        materials += sep + R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":)" + k +
                     R"(},"baseColorFactor":[)" + num(f[0]) + "," + num(f[1]) + "," + num(f[2]) + "," + num(f[3]) +
                     R"(],"metallicFactor":)" + num(p.metallic) + R"(,"roughnessFactor":)" + num(p.roughness) + "}" +
                     (p.alpha_cutoff > 0.0f ? R"(,"alphaMode":"MASK","alphaCutoff":)" + num(p.alpha_cutoff) : "") +
                     R"(,"doubleSided":)" + (p.double_sided ? "true" : "false") + "}";
        textures += sep + R"({"source":)" + k + R"(,"sampler":)" + (p.repeat ? "1" : "0") + "}";
        images += sep + R"({"uri":")" + p.image_uri + R"("})";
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
