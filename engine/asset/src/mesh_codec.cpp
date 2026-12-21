// Item 211 (Phase E1): .yrmesh / .yrscene through the meshoptimizer vertex and index codecs.
#include "yunreal/asset/mesh_codec.hpp"

#include "yunreal/core/vfs.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <glaze/glaze.hpp>
#include <meshoptimizer.h>

namespace yr::asset {

namespace {

constexpr std::array<u8, 4> kMeshMagic{'Y', 'R', 'M', '1'};
constexpr std::array<u8, 4> kSceneMagic{'Y', 'R', 'S', '1'};
constexpr u32 kQuantized = 1u;

struct Writer {
    std::vector<u8> out;
    void raw(const void* p, usize n) {
        const auto* b = static_cast<const u8*>(p);
        out.insert(out.end(), b, b + n);
    }
    template <typename T> void put(const T& v) { raw(&v, sizeof(T)); }
    void blob(std::span<const u8> b) {
        put<u64>(b.size());
        raw(b.data(), b.size());
    }
};

struct Reader {
    std::span<const u8> in;
    usize at = 0;
    bool ok = true;
    void raw(void* p, usize n) {
        if (!ok || n > in.size() - at) {
            ok = false;
            return;
        }
        std::memcpy(p, in.data() + at, n);
        at += n;
    }
    template <typename T> T get() {
        T v{};
        raw(&v, sizeof(T));
        return v;
    }
    std::span<const u8> blob() {
        const u64 n = get<u64>();
        if (!ok || n > in.size() - at) {
            ok = false;
            return {};
        }
        const auto s = in.subspan(at, static_cast<usize>(n));
        at += static_cast<usize>(n);
        return s;
    }
};

std::vector<u8> encode_stream(const void* data, usize count, usize stride, i32 level) {
    std::vector<u8> buf(meshopt_encodeVertexBufferBound(count, stride));
    buf.resize(meshopt_encodeVertexBufferLevel(buf.data(), buf.size(), data, count, stride, level, 1));
    return buf;
}

bool decode_stream(void* dst, usize count, usize stride, std::span<const u8> src) {
    return meshopt_decodeVertexBuffer(dst, count, stride, src.data(), src.size()) == 0;
}



} // namespace

/// Glaze-reflected (so not in the anonymous namespace): the JSON part of a .yrscene.
namespace codec_detail {
struct SceneMeta {
    std::string source_path;
    std::vector<MaterialAsset> materials;
    std::vector<MeshInstance> instances;
    std::vector<std::string> image_names;
    u32 uv_tangent_primitives = 0;
    u32 texture_transform_primitives = 0;
    std::vector<std::string> warnings;
};
} // namespace codec_detail
using codec_detail::SceneMeta;

Result<std::vector<u8>> encode_mesh(const MeshAsset& m, const MeshCodecOptions& o, MeshCodecStats* stats) {
    const usize nv = m.vertices.size(), ni = m.indices.size();
    if (ni % 3 != 0 || std::ranges::any_of(m.indices, [&](u32 i) { return i >= nv; })) {
        return make_error(ErrorCode::InvalidArgument, "encode_mesh needs a valid triangle list.");
    }
    if (!m.colors.empty() && m.colors.size() != nv) {
        return make_error(ErrorCode::InvalidArgument, "encode_mesh: colors must parallel vertices.");
    }
    const i32 level = std::clamp(o.level, 0, 3);
    Writer w;
    w.raw(kMeshMagic.data(), 4);
    w.put<u32>(o.quantize ? kQuantized : 0u);
    for (const usize n : {nv, ni, m.colors.size(), m.submeshes.size(), m.meshlets.size(), m.name.size()}) w.put<u32>(static_cast<u32>(n));
    w.raw(m.name.data(), m.name.size());
    for (const SubMesh& s : m.submeshes) {
        w.put(s.first_index);
        w.put(s.index_count);
        w.put(s.material_index);
        w.put<u8>(s.normals_match_winding ? 1 : 0);
    }
    f32 max_err = 0.0f;
    if (!o.quantize) {
        w.blob(encode_stream(m.vertices.data(), nv, sizeof(Vertex), level));
    } else {
        std::array<f32, 3> lo{0, 0, 0}, ext{0, 0, 0};
        std::array<f32, 2> uv_lo{0, 0}, uv_ext{0, 0};
        if (nv) {
            std::array<f32, 3> hi{-1e30f, -1e30f, -1e30f};
            std::array<f32, 2> uv_hi{-1e30f, -1e30f};
            lo = {1e30f, 1e30f, 1e30f};
            uv_lo = {1e30f, 1e30f};
            for (const Vertex& v : m.vertices) {
                for (int k = 0; k < 3; ++k) lo[k] = (std::min)(lo[k], v.position[k]), hi[k] = (std::max)(hi[k], v.position[k]);
                for (int k = 0; k < 2; ++k) uv_lo[k] = (std::min)(uv_lo[k], v.uv0[k]), uv_hi[k] = (std::max)(uv_hi[k], v.uv0[k]);
            }
            for (int k = 0; k < 3; ++k) ext[k] = hi[k] - lo[k];
            for (int k = 0; k < 2; ++k) uv_ext[k] = uv_hi[k] - uv_lo[k];
        }
        for (const f32 f : lo) w.put(f);
        for (const f32 f : ext) w.put(f);
        for (const f32 f : uv_lo) w.put(f);
        for (const f32 f : uv_ext) w.put(f);
        std::vector<std::array<u16, 4>> pos(nv);
        std::vector<std::array<u16, 2>> uv(nv);
        std::vector<f32> n4(nv * 4), t4(nv * 4);
        std::vector<std::array<i16, 4>> nrm(nv), tan(nv);
        const auto q = [](f32 v, f32 l, f32 e) { return static_cast<u16>(meshopt_quantizeUnorm(e > 0.0f ? (v - l) / e : 0.0f, 16)); };
        for (usize i = 0; i < nv; ++i) {
            const Vertex& v = m.vertices[i];
            for (int k = 0; k < 3; ++k) {
                pos[i][k] = q(v.position[k], lo[k], ext[k]);
                const f32 back = lo[k] + static_cast<f32>(pos[i][k]) / 65535.0f * ext[k];
                max_err = (std::max)(max_err, std::abs(back - v.position[k]));
            }
            for (int k = 0; k < 2; ++k) uv[i][k] = q(v.uv0[k], uv_lo[k], uv_ext[k]);
            for (int k = 0; k < 3; ++k) n4[i * 4 + k] = v.normal[k], t4[i * 4 + k] = v.tangent[k];
            n4[i * 4 + 3] = 0.0f;
            t4[i * 4 + 3] = v.tangent[3] < 0.0f ? -1.0f : 1.0f;
        }
        if (nv) {
            meshopt_encodeFilterOct(nrm.data(), nv, 8, 16, n4.data());
            meshopt_encodeFilterOct(tan.data(), nv, 8, 16, t4.data());
        }
        w.blob(encode_stream(pos.data(), nv, 8, level));
        w.blob(encode_stream(nrm.data(), nv, 8, level));
        w.blob(encode_stream(tan.data(), nv, 8, level));
        w.blob(encode_stream(uv.data(), nv, 4, level));
    }
    if (!m.colors.empty()) w.blob(encode_stream(m.colors.data(), nv, 4, level));
    if (!m.meshlets.empty()) w.blob(encode_stream(m.meshlets.data(), m.meshlets.size(), sizeof(MeshletDesc), level));
    // The triangle codec may rotate a triangle's corners; lossless mode keeps the exact sequence.
    std::vector<u8> ib;
    if (o.quantize) {
        ib.resize(meshopt_encodeIndexBufferBound(ni, nv));
        ib.resize(meshopt_encodeIndexBuffer(ib.data(), ib.size(), m.indices.data(), ni));
    } else {
        ib.resize(meshopt_encodeIndexSequenceBound(ni, nv));
        ib.resize(meshopt_encodeIndexSequence(ib.data(), ib.size(), m.indices.data(), ni));
    }
    w.blob(ib);
    if (stats) {
        stats->raw_bytes = nv * sizeof(Vertex) + m.colors.size() * 4 + ni * 4;
        stats->encoded_bytes = w.out.size();
        stats->ratio = stats->raw_bytes ? static_cast<f32>(static_cast<f64>(w.out.size()) / static_cast<f64>(stats->raw_bytes)) : 0.0f;
        stats->max_position_error = max_err;
    }
    return std::move(w.out);
}

Result<MeshAsset> decode_mesh(std::span<const u8> bytes) {
    Reader r{bytes};
    std::array<u8, 4> magic{};
    r.raw(magic.data(), 4);
    if (!r.ok || magic != kMeshMagic) return make_error(ErrorCode::InvalidArgument, "Not a .yrmesh blob.");
    const u32 flags = r.get<u32>();
    std::array<u32, 6> n{};
    for (u32& x : n) x = r.get<u32>();
    const auto [nv, ni, nc, ns, nm, name_len] = n;
    if (!r.ok || name_len > bytes.size() || ns > bytes.size() || (nc != 0 && nc != nv)) {
        return make_error(ErrorCode::InvalidArgument, "Corrupt .yrmesh header.");
    }
    MeshAsset m;
    m.name.resize(name_len);
    r.raw(m.name.data(), name_len);
    m.submeshes.resize(ns);
    for (SubMesh& s : m.submeshes) {
        s.first_index = r.get<u32>();
        s.index_count = r.get<u32>();
        s.material_index = r.get<i32>();
        s.normals_match_winding = r.get<u8>() != 0;
    }
    if (!r.ok) return make_error(ErrorCode::InvalidArgument, "Corrupt .yrmesh submeshes.");
    m.vertices.resize(nv);
    bool ok = true;
    if (!(flags & kQuantized)) {
        ok = decode_stream(m.vertices.data(), nv, sizeof(Vertex), r.blob());
    } else {
        std::array<f32, 10> b{};
        for (f32& f : b) f = r.get<f32>();
        std::vector<std::array<u16, 4>> pos(nv);
        std::vector<std::array<i16, 4>> nrm(nv), tan(nv);
        std::vector<std::array<u16, 2>> uv(nv);
        ok = decode_stream(pos.data(), nv, 8, r.blob()) && decode_stream(nrm.data(), nv, 8, r.blob()) &&
             decode_stream(tan.data(), nv, 8, r.blob()) && decode_stream(uv.data(), nv, 4, r.blob());
        if (ok && nv) {
            meshopt_decodeFilterOct(nrm.data(), nv, 8);
            meshopt_decodeFilterOct(tan.data(), nv, 8);
        }
        // meshopt_decodeFilterOct already renormalizes to 32767 (error ~1/32767), so no sqrt per vertex.
        constexpr f32 kSnorm = 1.0f / 32767.0f;
        const std::array<f32, 3> ps{b[3] / 65535.0f, b[4] / 65535.0f, b[5] / 65535.0f};
        const std::array<f32, 2> us{b[8] / 65535.0f, b[9] / 65535.0f};
        for (usize i = 0; ok && i < nv; ++i) {
            Vertex& v = m.vertices[i];
            for (int k = 0; k < 3; ++k) v.position[k] = b[k] + static_cast<f32>(pos[i][k]) * ps[k];
            for (int k = 0; k < 2; ++k) v.uv0[k] = b[6 + k] + static_cast<f32>(uv[i][k]) * us[k];
            for (int k = 0; k < 3; ++k) v.normal[k] = static_cast<f32>(nrm[i][k]) * kSnorm;
            v.tangent = {static_cast<f32>(tan[i][0]) * kSnorm, static_cast<f32>(tan[i][1]) * kSnorm,
                         static_cast<f32>(tan[i][2]) * kSnorm, tan[i][3] < 0 ? -1.0f : 1.0f};
        }
    }
    if (ok && nc) {
        m.colors.resize(nc);
        ok = decode_stream(m.colors.data(), nc, 4, r.blob());
    }
    if (ok && nm) {
        m.meshlets.resize(nm);
        ok = decode_stream(m.meshlets.data(), nm, sizeof(MeshletDesc), r.blob());
    }
    if (ok) {
        m.indices.resize(ni);
        const auto ib = r.blob();
        ok = r.ok && ((flags & kQuantized) ? meshopt_decodeIndexBuffer(m.indices.data(), ni, 4, ib.data(), ib.size())
                                           : meshopt_decodeIndexSequence(m.indices.data(), ni, 4, ib.data(), ib.size())) == 0;
    }
    if (!ok || !r.ok) return make_error(ErrorCode::InvalidArgument, "Corrupt .yrmesh stream.");
    return m;
}

Result<std::vector<u8>> encode_scene(const SceneAsset& s, const MeshCodecOptions& o) {
    SceneMeta meta{.source_path = s.source_path, .materials = s.materials, .instances = s.instances,
                   .uv_tangent_primitives = s.uv_tangent_primitives,
                   .texture_transform_primitives = s.texture_transform_primitives, .warnings = s.warnings};
    for (const EmbeddedImage& img : s.embedded_images) meta.image_names.push_back(img.name);
    std::string json;
    if (glz::write_json(meta, json)) return make_error(ErrorCode::InvalidArgument, "encode_scene: metadata JSON failed.");
    Writer w;
    w.raw(kSceneMagic.data(), 4);
    w.blob({reinterpret_cast<const u8*>(json.data()), json.size()});
    w.put<u32>(static_cast<u32>(s.meshes.size()));
    for (const MeshAsset& m : s.meshes) {
        auto blob = encode_mesh(m, o);
        if (!blob) return std::unexpected(blob.error());
        w.blob(*blob);
    }
    w.put<u32>(static_cast<u32>(s.embedded_images.size()));
    for (const EmbeddedImage& img : s.embedded_images) w.blob(img.bytes);
    return std::move(w.out);
}

Result<SceneAsset> decode_scene(std::span<const u8> bytes) {
    Reader r{bytes};
    std::array<u8, 4> magic{};
    r.raw(magic.data(), 4);
    if (!r.ok || magic != kSceneMagic) return make_error(ErrorCode::InvalidArgument, "Not a .yrscene blob.");
    const auto js = r.blob();
    SceneMeta meta;
    if (!r.ok || glz::read_json(meta, std::string_view(reinterpret_cast<const char*>(js.data()), js.size()))) {
        return make_error(ErrorCode::InvalidArgument, "Corrupt .yrscene metadata.");
    }
    SceneAsset s{.source_path = std::move(meta.source_path), .materials = std::move(meta.materials),
                 .instances = std::move(meta.instances), .uv_tangent_primitives = meta.uv_tangent_primitives,
                 .texture_transform_primitives = meta.texture_transform_primitives, .warnings = std::move(meta.warnings)};
    const u32 meshes = r.get<u32>();
    for (u32 i = 0; r.ok && i < meshes; ++i) {
        auto m = decode_mesh(r.blob());
        if (!m) return std::unexpected(m.error());
        s.meshes.push_back(std::move(*m));
    }
    const u32 images = r.get<u32>();
    if (!r.ok || images != meta.image_names.size()) return make_error(ErrorCode::InvalidArgument, "Corrupt .yrscene images.");
    for (u32 i = 0; i < images; ++i) {
        const auto b = r.blob();
        s.embedded_images.push_back({.name = meta.image_names[i], .bytes = {b.begin(), b.end()}});
    }
    if (!r.ok) return make_error(ErrorCode::InvalidArgument, "Truncated .yrscene.");
    return s;
}

Result<void> write_scene_cache(const std::string& path, const SceneAsset& scene, const MeshCodecOptions& o) {
    auto bytes = encode_scene(scene, o);
    if (!bytes) return std::unexpected(bytes.error());
    const std::filesystem::path p(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::error_code ec;
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    return write_file_atomic(p, [&](std::ostream& out) {
        out.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    });
}

Result<SceneAsset> read_scene_cache(const std::string& path) {
    const std::filesystem::path p(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::ifstream in(p, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Scene cache not found.", path);
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return decode_scene(bytes);
}

} // namespace yr::asset
