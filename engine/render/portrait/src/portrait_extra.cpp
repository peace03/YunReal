// What a virtual person carries besides the Nobody head: the open mouth (per-vertex offsets the deform pass already reads),
// and one extra mesh (teeth, gums, tongue, body, clothes) drawn forward after the eyes.
#include "portrait_renderer_impl.hpp"

namespace yr::render::portrait {

using rhi::Format;

namespace {

constexpr u32 kStride = 13; // position 3, normal 3, material 4, previous position 3

} // namespace

void PortraitRendererImpl::create_extra(const PortraitPackage& package, const PortraitMesh& m) {
    auto& t = gpu_.table;
    if (!m.mouth_shift.empty()) {
        mouth_shift_ = m.mouth_shift;
        std::vector<u32> index(m.skin_vertices);
        for (u32 i = 0; i < m.skin_vertices; ++i) index[i] = i + 1u; // 0 means "no offset"
        t["shift_index"] = gpu_.buffer("mouth_shift_index", index);
        t["shift_vectors"] = shift_vectors_ = gpu_.buffer("mouth_shift_vectors", u64{m.skin_vertices} * 16, BufferUse::Storage);
    }
    if (!package.has("extra_indices")) return;
    const auto position = read_entry(gpu_, package, "extra_positions").as<f32>();
    const auto shift = read_entry(gpu_, package, "extra_shift").as<f32>();
    const auto normal = read_entry(gpu_, package, "extra_normals").as<f32>();
    const auto material = read_entry(gpu_, package, "extra_material").as<f32>();
    const auto indices = read_entry(gpu_, package, "extra_indices").as<u32>();
    const usize n = position.size() / 3;
    if (shift.size() != position.size() || normal.size() != position.size() || material.size() != n * 4) {
        return gpu_.fail({ErrorCode::ParseError, "Portrait package: extra mesh tables differ in length."});
    }
    for (const u32 i : indices) {
        if (i >= n) return gpu_.fail({ErrorCode::ParseError, "Portrait package: extra index out of range."});
    }
    extra_stream_.resize(n * kStride);
    for (usize i = 0; i < n; ++i) {
        f32* v = &extra_stream_[i * kStride];
        for (usize k = 0; k < 3; ++k) {
            v[k] = v[10 + k] = position[i * 3 + k];
            v[3 + k] = normal[i * 3 + k];
        }
        for (usize k = 0; k < 4; ++k) v[6 + k] = material[i * 4 + k];
    }
    extra_shift_ = shift;
    extra_index_count_ = static_cast<u32>(indices.size());
    extra_vertices_ = gpu_.buffer("extra_vertices", extra_stream_, BufferUse::Vertex);
    extra_indices_ = gpu_.buffer("extra_indices", indices, BufferUse::Index);
}

void PortraitRendererImpl::set_mouth(f32 open) {
    const f32 before = mouth_open_;
    mouth_open_ = open;
    if (!mouth_shift_.empty()) {
        std::vector<Vec4> offsets(mouth_shift_.size() / 3);
        for (usize i = 0; i < offsets.size(); ++i) {
            offsets[i] = Vec4(mouth_shift_[i * 3], mouth_shift_[i * 3 + 1], mouth_shift_[i * 3 + 2], 0.0f) * open;
        }
        gpu_.check(gpu_.device().upload_buffer(shift_vectors_, {reinterpret_cast<const u8*>(offsets.data()), offsets.size() * sizeof(Vec4)}, 0));
    }
    if (extra_stream_.empty()) return;
    for (usize i = 0; i < extra_shift_.size() / 3; ++i) {
        f32* v = &extra_stream_[i * kStride];
        for (usize k = 0; k < 3; ++k) {
            v[k] += (open - before) * extra_shift_[i * 3 + k];
            v[10 + k] = v[k]; // a mouth change is a cut, not motion: a stale previous position would smear every later frame
        }
    }
    gpu_.check(gpu_.device().upload_buffer(extra_vertices_, {reinterpret_cast<const u8*>(extra_stream_.data()), extra_stream_.size() * sizeof(f32)}, 0));
}

void PortraitRendererImpl::draw_extra(rhi::IRhiCommandList& cmd) {
    if (extra_index_count_ == 0) return;
    RasterState state{.colours = {Format::RGBA16_FLOAT, Format::RG16_FLOAT}, .depth = Format::D32_FLOAT};
    state.depth_write = true;
    state.vertex_stride = kStride * sizeof(f32);
    state.attributes = {{"POSITION", Format::RGB32_FLOAT, 0}, {"NORMAL", Format::RGB32_FLOAT, 12}, {"PARAMS", Format::RGBA32_FLOAT, 24},
                        {"PREVIOUS", Format::RGB32_FLOAT, 40}};
    if (!gpu_.bind(cmd, {"yr_extra", "extra_vs"}, "extra_fs", state)) return;
    cmd.set_vertex_buffer(0, extra_vertices_);
    cmd.set_index_buffer(extra_indices_);
    cmd.draw_indexed({.index_count = extra_index_count_});
}

} // namespace yr::render::portrait
