// Item 175: ma_data_source over a ProceduralGraph ("proc:" clips). Endless (no length): looping
// is implicit, stop() ends it. The channel count is picked at the output stage only.
// Item 194: one-shot clips ("len" / ProceduralPresetInfo::one_shot_seconds) are triggered once and
// report MA_AT_END after their length, so the engine reclaims the voice.
#include "audio_internal.hpp"

#include <algorithm>

namespace yr::audio {

namespace {

ma_result proc_read(ma_data_source* ds, void* out, ma_uint64 frames, ma_uint64* read) {
    auto* s = reinterpret_cast<ProcSource*>(ds);
    if (s->total_frames > 0) {
        const ma_uint64 left = s->total_frames > s->cursor ? s->total_frames - s->cursor : 0;
        const ma_uint64 n = (std::min)(frames, left);
        if (n > 0) s->graph->render(static_cast<f32*>(out), static_cast<u32>(n), s->channels);
        s->cursor += n;
        if (read != nullptr) *read = n;
        return n < frames ? MA_AT_END : MA_SUCCESS;
    }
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

ma_result proc_cursor(ma_data_source* ds, ma_uint64* cursor) {
    if (cursor != nullptr) *cursor = reinterpret_cast<ProcSource*>(ds)->cursor;
    return MA_SUCCESS;
}

ma_result proc_length(ma_data_source* ds, ma_uint64* length) {
    const auto* s = reinterpret_cast<ProcSource*>(ds);
    if (length != nullptr) *length = s->total_frames;
    return s->total_frames > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED; // endless without a length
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
    if (spec->length_s > 0.0f) {
        src->total_frames = (std::max)(u64{1}, static_cast<u64>(spec->length_s * static_cast<f32>(rate)));
        src->graph->trigger(); // one-shot: fire at the first block
    }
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
