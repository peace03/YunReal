// Item 215 (Phase E5): Kokoro-82M ONNX inference (inputs input_ids int64 [1, n + 2] with pad 0 at
// both ends, style float [1, 256] = voice pack row n, speed float [1]; output 24 kHz waveform).

#include "ort_internal.hpp"

#include "yunreal/audio_gen/model_cache.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <unordered_map>

namespace yr::audio_gen {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace kokoro_detail {

// Glaze reflection needs a named namespace (no internal linkage).
struct KokoroConfig {
    std::map<std::string, i64> vocab;
};

} // namespace kokoro_detail

namespace {

constexpr usize kMaxTokens = 510;
constexpr usize kStyleDim = 256;

[[nodiscard]] std::vector<std::string> utf8_chars(std::string_view s) {
    std::vector<std::string> out;
    for (usize i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const usize n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        out.emplace_back(s.substr(i, n));
        i += n;
    }
    return out;
}

} // namespace

struct KokoroTts::Impl {
#ifdef YR_AUDIO_GEN_HAS_ORT
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* mem = nullptr;
    std::string output_name = "waveform";
#endif
    std::unordered_map<std::string, i64> vocab;
    std::unique_ptr<EnglishG2p> g2p;
    std::unordered_map<std::string, std::vector<f32>> voices;
    fs::path dir;
    f64 load_ms = 0.0;
    u32 threads = 0;
    std::mutex mutex;

    ~Impl() {
#ifdef YR_AUDIO_GEN_HAS_ORT
        if (api) {
            if (mem) api->ReleaseMemoryInfo(mem);
            if (session) api->ReleaseSession(session);
            if (env) api->ReleaseEnv(env);
        }
#endif
    }

    [[nodiscard]] Result<const std::vector<f32>*> voice(const std::string& name) {
        if (auto it = voices.find(name); it != voices.end()) return &it->second;
        const fs::path p = dir / "voices" / (name + ".bin");
        std::ifstream f(p, std::ios::binary);
        if (!f) return make_error(ErrorCode::NotFound, "Kokoro voice pack is not in the model cache.", p.string());
        std::vector<f32> v(kMaxTokens * kStyleDim);
        f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(f32)));
        if (f.gcount() != static_cast<std::streamsize>(v.size() * sizeof(f32))) {
            return make_error(ErrorCode::ParseError, "Kokoro voice pack has an unexpected size.", p.string());
        }
        return &voices.emplace(name, std::move(v)).first->second;
    }

#ifdef YR_AUDIO_GEN_HAS_ORT
    [[nodiscard]] Result<void> check(OrtStatus* st) const {
        if (st == nullptr) return {};
        std::string msg = api->GetErrorMessage(st);
        api->ReleaseStatus(st);
        return make_error(ErrorCode::Unknown, "ONNX Runtime error.", msg);
    }

    [[nodiscard]] Result<std::vector<f32>> run(const std::vector<i64>& ids, const f32* style, f32 speed) {
        std::vector<i64> in(ids.size() + 2, 0);
        std::copy(ids.begin(), ids.end(), in.begin() + 1);
        const i64 ids_shape[2] = {1, static_cast<i64>(in.size())};
        const i64 style_shape[2] = {1, static_cast<i64>(kStyleDim)};
        const i64 speed_shape[1] = {1};
        OrtValue* v[3] = {nullptr, nullptr, nullptr};
        OrtValue* out = nullptr;
        const auto release = [&] {
            for (OrtValue* x : v) if (x) api->ReleaseValue(x);
            if (out) api->ReleaseValue(out);
        };
        Result<void> r = check(api->CreateTensorWithDataAsOrtValue(mem, in.data(), in.size() * sizeof(i64), ids_shape, 2,
                                                                   ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &v[0]));
        if (r) r = check(api->CreateTensorWithDataAsOrtValue(mem, const_cast<f32*>(style), kStyleDim * sizeof(f32), style_shape, 2,
                                                             ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v[1]));
        if (r) r = check(api->CreateTensorWithDataAsOrtValue(mem, &speed, sizeof(f32), speed_shape, 1,
                                                             ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v[2]));
        const char* in_names[3] = {"input_ids", "style", "speed"};
        const char* out_names[1] = {output_name.c_str()};
        if (r) r = check(api->Run(session, nullptr, in_names, v, 3, out_names, 1, &out));
        std::vector<f32> audio;
        if (r) {
            OrtTensorTypeAndShapeInfo* info = nullptr;
            size_t count = 0;
            r = check(api->GetTensorTypeAndShape(out, &info));
            if (r) r = check(api->GetTensorShapeElementCount(info, &count));
            if (info) api->ReleaseTensorTypeAndShapeInfo(info);
            f32* data = nullptr;
            if (r) r = check(api->GetTensorMutableData(out, reinterpret_cast<void**>(&data)));
            if (r) audio.assign(data, data + count);
        }
        release();
        if (!r) return std::unexpected(r.error());
        return audio;
    }
#endif
};

KokoroTts::KokoroTts() : impl_(std::make_unique<Impl>()) {}
KokoroTts::~KokoroTts() = default;
f64 KokoroTts::load_ms() const noexcept { return impl_->load_ms; }
u32 KokoroTts::threads() const noexcept { return impl_->threads; }

Result<std::unique_ptr<KokoroTts>> KokoroTts::create(const TtsOptions& options) {
#ifdef YR_AUDIO_GEN_HAS_ORT
    const auto t0 = Clock::now();
    const OrtRuntimeInfo rt = ensure_onnxruntime();
    if (!rt.loaded) return make_error(ErrorCode::UnsupportedFeature, "ONNX Runtime is not available.", rt.error);
    std::unique_ptr<KokoroTts> tts(new KokoroTts());
    Impl& m = *tts->impl_;
    m.api = ort_api();
    m.dir = options.model_dir;
    m.threads = options.threads;
    {
        std::ifstream f(m.dir / "config.json", std::ios::binary);
        if (!f) return make_error(ErrorCode::NotFound, "Kokoro config.json is not in the model cache.", (m.dir / "config.json").string());
        const std::string json((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        kokoro_detail::KokoroConfig cfg;
        if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(cfg, json); ec) {
            return make_error(ErrorCode::ParseError, "Cannot parse Kokoro config.json.", glz::format_error(ec, json));
        }
        m.vocab.insert(cfg.vocab.begin(), cfg.vocab.end());
    }
    auto g2p = EnglishG2p::load(m.dir / "misaki");
    if (!g2p) return std::unexpected(g2p.error());
    m.g2p = std::move(*g2p);
    if (auto r = m.check(m.api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "yunreal_audio_gen", &m.env)); !r) return std::unexpected(r.error());
    OrtSessionOptions* so = nullptr;
    if (auto r = m.check(m.api->CreateSessionOptions(&so)); !r) return std::unexpected(r.error());
    if (options.threads > 0) (void)m.check(m.api->SetIntraOpNumThreads(so, static_cast<int>(options.threads)));
    (void)m.check(m.api->SetInterOpNumThreads(so, 1));
    (void)m.check(m.api->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL));
    const fs::path model = m.dir / fs::path(options.model_file);
    auto r = m.check(m.api->CreateSession(m.env, model.wstring().c_str(), so, &m.session));
    m.api->ReleaseSessionOptions(so);
    if (!r) return std::unexpected(r.error());
    if (auto rm = m.check(m.api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &m.mem)); !rm) return std::unexpected(rm.error());
    OrtAllocator* alloc = nullptr;
    char* name = nullptr;
    if (m.check(m.api->GetAllocatorWithDefaultOptions(&alloc)) && m.check(m.api->SessionGetOutputName(m.session, 0, alloc, &name)) && name) {
        m.output_name = name;
        (void)m.check(m.api->AllocatorFree(alloc, name));
    }
    m.load_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    return tts;
#else
    (void)options;
    return make_error(ErrorCode::UnsupportedFeature, "yr_audio_gen was built without ONNX Runtime.");
#endif
}

Result<SpeechText> KokoroTts::phonemize(const TtsRequest& req) {
    std::scoped_lock lock(impl_->mutex);
    auto g = impl_->g2p->convert(req.text, req.g2p);
    if (!g) return std::unexpected(g.error());
    SpeechText t{.phonemes = g->phonemes, .unknown_words = g->unknown};
    for (const std::string& ch : utf8_chars(g->phonemes)) ++(impl_->vocab.contains(ch) ? t.tokens : t.dropped_symbols);
    return t;
}

Result<TtsResult> KokoroTts::synthesize(const TtsRequest& req) {
    std::scoped_lock lock(impl_->mutex);
    Impl& m = *impl_;
    if (!(req.speed >= 0.5f && req.speed <= 2.0f)) return make_error(ErrorCode::InvalidArgument, "speed must be in [0.5, 2].");
    const auto t0 = Clock::now();
    auto g = m.g2p->convert(req.text, req.g2p);
    if (!g) return std::unexpected(g.error());
    TtsResult res{.phonemes = g->phonemes, .unknown_words = g->unknown};
    std::vector<i64> ids;
    std::vector<bool> breakable;
    for (const std::string& ch : utf8_chars(g->phonemes)) {
        auto it = m.vocab.find(ch);
        if (it == m.vocab.end()) { ++res.dropped_symbols; continue; }
        ids.push_back(it->second);
        breakable.push_back(ch == "." || ch == "!" || ch == "?" || ch == "," || ch == ";" || ch == ":" || ch == "\xE2\x80\x94" || ch == " ");
    }
    if (ids.empty()) return make_error(ErrorCode::InvalidArgument, "Text produced no Kokoro tokens.");
    res.g2p_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    auto voice = m.voice(req.voice);
    if (!voice) return std::unexpected(voice.error());
    res.pcm = {.sample_rate = 24000, .channels = 1};
    res.tokens = static_cast<u32>(ids.size());
    const auto t1 = Clock::now();
    for (usize start = 0; start < ids.size();) {
        usize end = (std::min)(ids.size(), start + kMaxTokens);
        if (end < ids.size()) { // break after the last punctuation (else space) inside the window
            usize cut = end;
            for (usize k = end; k > start + kMaxTokens / 2; --k) {
                if (breakable[k - 1] && m.vocab.size() > 0) { cut = k; break; }
            }
            end = cut;
        }
        const std::vector<i64> chunk(ids.begin() + static_cast<std::ptrdiff_t>(start), ids.begin() + static_cast<std::ptrdiff_t>(end));
        const f32* style = (*voice)->data() + (std::min)(chunk.size(), kMaxTokens - 1) * kStyleDim;
#ifdef YR_AUDIO_GEN_HAS_ORT
        auto audio = m.run(chunk, style, req.speed);
        if (!audio) return std::unexpected(audio.error());
        res.pcm.samples.insert(res.pcm.samples.end(), audio->begin(), audio->end());
#else
        (void)style;
        return make_error(ErrorCode::UnsupportedFeature, "yr_audio_gen was built without ONNX Runtime.");
#endif
        ++res.chunks;
        start = end;
    }
    res.infer_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t1).count();
    res.audio_s = static_cast<f64>(res.pcm.samples.size()) / 24000.0;
    res.rtf = res.audio_s > 0.0 ? (res.g2p_ms + res.infer_ms) / 1000.0 / res.audio_s : 0.0;
    return res;
}

} // namespace yr::audio_gen
