// The only file that talks to a sound card (miniaudio device) and to miniaudio's decoders; it also
// carries the miniaudio implementation for the whole library.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/backend.hpp"

#include <array>
#include <atomic>
#include <chrono>

namespace yr::audio {

namespace {

class MiniaudioBackend final : public IAudioBackend {
public:
    ~MiniaudioBackend() override { stop(); }
    const char* name() const noexcept override { return "miniaudio"; }

    Result<void> open(const BackendDesc& desc, RenderFn render, void* user) override {
        if (render == nullptr) return make_error(ErrorCode::InvalidArgument, "Audio backend needs a render function.");
        stop();
        render_ = render;
        user_ = user;
        rate_ = desc.sample_rate;
        ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = desc.channels;
        cfg.sampleRate = desc.sample_rate;
        cfg.dataCallback = callback;
        cfg.pUserData = this;
        cfg.noPreSilencedOutputBuffer = MA_TRUE; // every frame is written
        cfg.noClip = MA_TRUE;                    // the engine clips
        ma_result r = ma_device_init(nullptr, &cfg, &device_);
        if (r != MA_SUCCESS) return make_error(ErrorCode::UnsupportedFeature, "No audio output device.", ma_result_description(r));
        open_ = true;
        period_ms_ = 1000.0f * static_cast<f32>(device_.playback.internalPeriodSizeInFrames) /
                     static_cast<f32>((std::max)(device_.playback.internalSampleRate, 1u));
        r = ma_device_start(&device_);
        if (r != MA_SUCCESS) {
            stop();
            return make_error(ErrorCode::UnsupportedFeature, "The audio device did not start.", ma_result_description(r));
        }
        return {};
    }
    void close() override { stop(); }
    Result<void> pump(f32*, u32) override {
        return make_error(ErrorCode::UnsupportedFeature, "The device backend renders on its own thread.");
    }
    BackendStats stats() const noexcept override {
        return {callbacks_.load(std::memory_order_relaxed), frames_.load(std::memory_order_relaxed),
                dropouts_.load(std::memory_order_relaxed), max_load_.load(std::memory_order_relaxed), period_ms_};
    }

private:
    void stop() {
        if (open_) ma_device_uninit(&device_); // joins the device thread
        open_ = false;
    }
    static void callback(ma_device* device, void* out, const void*, ma_uint32 frames) {
        auto& self = *static_cast<MiniaudioBackend*>(device->pUserData);
        const auto t0 = std::chrono::steady_clock::now();
        self.render_(self.user_, static_cast<f32*>(out), frames);
        const f32 s = std::chrono::duration<f32>(std::chrono::steady_clock::now() - t0).count();
        const f32 load = s * static_cast<f32>(self.rate_) / static_cast<f32>((std::max)(frames, 1u));
        self.callbacks_.fetch_add(1, std::memory_order_relaxed);
        self.frames_.fetch_add(frames, std::memory_order_relaxed);
        if (load > 1.0f) self.dropouts_.fetch_add(1, std::memory_order_relaxed);
        if (load > self.max_load_.load(std::memory_order_relaxed)) self.max_load_.store(load, std::memory_order_relaxed);
    }

    ma_device device_{};
    RenderFn render_ = nullptr;
    void* user_ = nullptr;
    u32 rate_ = 48000;
    bool open_ = false;
    f32 period_ms_ = 0.0f;
    std::atomic<u64> callbacks_{0}, frames_{0}, dropouts_{0};
    std::atomic<f32> max_load_{0.0f};
};

class NullBackend final : public IAudioBackend {
public:
    const char* name() const noexcept override { return "null"; }
    Result<void> open(const BackendDesc&, RenderFn render, void* user) override {
        if (render == nullptr) return make_error(ErrorCode::InvalidArgument, "Audio backend needs a render function.");
        render_ = render;
        user_ = user;
        return {};
    }
    void close() override { render_ = nullptr; }
    Result<void> pump(f32* out, u32 frames) override {
        if (render_ == nullptr || out == nullptr) return make_error(ErrorCode::InvalidArgument, "The null backend is closed.");
        render_(user_, out, frames);
        ++stats_.callbacks;
        stats_.frames += frames;
        return {};
    }
    BackendStats stats() const noexcept override { return stats_; }

private:
    RenderFn render_ = nullptr;
    void* user_ = nullptr;
    BackendStats stats_;
};

ma_result open_decoder(const std::filesystem::path& path, const ma_decoder_config& cfg, ma_decoder* dec) {
#ifdef _WIN32
    return ma_decoder_init_file_w(path.c_str(), &cfg, dec);
#else
    return ma_decoder_init_file(path.c_str(), &cfg, dec);
#endif
}

} // namespace

std::unique_ptr<IAudioBackend> create_miniaudio_backend() { return std::make_unique<MiniaudioBackend>(); }
std::unique_ptr<IAudioBackend> create_null_backend() { return std::make_unique<NullBackend>(); }
const char* miniaudio_version() noexcept { return ma_version_string(); }

Result<PcmSnapshot> decode_audio_file(const std::filesystem::path& path, u32 sample_rate) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return make_error(ErrorCode::NotFound, "Audio file not found.", path.string());
    ma_decoder dec;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, sample_rate);
    ma_result r = open_decoder(path, cfg, &dec);
    if (r == MA_SUCCESS && dec.outputChannels > 2) {
        ma_decoder_uninit(&dec);
        cfg.channels = 2;
        r = open_decoder(path, cfg, &dec);
    }
    if (r != MA_SUCCESS) return make_error(ErrorCode::IoError, "Failed to decode audio file.", path.string());
    PcmSnapshot out{.sample_rate = dec.outputSampleRate, .channels = dec.outputChannels, .samples = {}};
    std::vector<f32> chunk(static_cast<usize>(4096) * out.channels);
    for (;;) {
        ma_uint64 read = 0;
        r = ma_decoder_read_pcm_frames(&dec, chunk.data(), 4096, &read);
        out.samples.insert(out.samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(read * out.channels));
        if (r != MA_SUCCESS || read == 0) break;
        if (out.samples.size() > static_cast<usize>(out.sample_rate) * out.channels * 1800) { // 30 min
            ma_decoder_uninit(&dec);
            return make_error(ErrorCode::OutOfMemory, "Audio file is longer than 30 minutes.", path.string());
        }
    }
    ma_decoder_uninit(&dec);
    if (r != MA_SUCCESS && r != MA_AT_END) return make_error(ErrorCode::IoError, "Audio file is damaged.", path.string());
    return out;
}

} // namespace yr::audio
