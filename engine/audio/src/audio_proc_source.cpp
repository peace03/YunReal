// Item 175: ma_data_source over a ProceduralGraph ("proc:" clips). Endless (no length): looping
// is implicit, stop() ends it. The channel count is picked at the output stage only.
#include "audio_internal.hpp"

namespace yr::audio {

namespace {

ma_result proc_read(ma_data_source* ds, void* out, ma_uint64 frames, ma_uint64* read) {
    auto* s = reinterpret_cast<ProcSource*>(ds);
    s->graph->render(static_cast<f32*>(out), static_cast<u32>(frames), s->channels);
    if (read != nullptr) *read = frames;
    return MA_SUCCESS;
}

ma_result proc_seek(ma_data_source*, ma_uint64) {
    return MA_SUCCESS; // stateless position: a seek just continues the stream
}

ma_result proc_format(ma_data_source* ds, ma_format* format, ma_uint32* channels, ma_uint32* rate,
                      ma_channel* map, size_t map_cap) {
    auto* s = reinterpret_cast<ProcSource*>(ds);
    if (format != nullptr) *format = ma_format_f32;
    if (channels != nullptr) *channels = s->channels;
    if (rate != nullptr) *rate = s->rate;
    if (map != nullptr) ma_channel_map_init_standard(ma_standard_channel_map_default, map, map_cap, s->channels);
    return MA_SUCCESS;
}

ma_result proc_cursor(ma_data_source*, ma_uint64* cursor) {
    if (cursor != nullptr) *cursor = 0;
    return MA_SUCCESS;
}

ma_result proc_length(ma_data_source*, ma_uint64* length) {
    if (length != nullptr) *length = 0;
    return MA_NOT_IMPLEMENTED; // endless
}

ma_data_source_vtable g_proc_vtable = {proc_read, proc_seek, proc_format, proc_cursor, proc_length, nullptr, 0};

} // namespace

Result<std::unique_ptr<ProcSource>> make_proc_source(std::string_view clip, u32 rate, u32 channels) {
    auto spec = parse_procedural_clip(clip);
    if (!spec) return std::unexpected(spec.error());
    auto graph = ProceduralGraph::create(*spec, rate, channels);
    if (!graph) return std::unexpected(graph.error());
    auto src = std::make_unique<ProcSource>();
    src->graph = std::move(*graph);
    src->channels = channels;
    src->rate = rate;
    ma_data_source_config cfg = ma_data_source_config_init();
    cfg.vtable = &g_proc_vtable;
    if (ma_data_source_init(&cfg, &src->base) != MA_SUCCESS) {
        return make_error(ErrorCode::Unknown, "ma_data_source_init failed for a procedural clip.");
    }
    return src;
}

void destroy_proc_source(ProcSource* src) {
    if (src == nullptr) return;
    ma_data_source_uninit(&src->base);
    delete src;
}

} // namespace yr::audio
