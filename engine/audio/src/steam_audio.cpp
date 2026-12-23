// Steam Audio glue (Phase G3-b), see steam_audio.hpp.

#include "yunreal/audio/steam_audio.hpp"

#ifdef YR_HAS_STEAM_AUDIO

#include "yunreal/core/log.hpp"

#include <phonon.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace yr::audio {

namespace {

/// Owning wrapper of an IPL handle.
template <typename H, void(IPLCALL* Release)(H*)>
struct Handle {
    H h = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset() {
        if (h != nullptr) Release(&h);
        h = nullptr;
    }
    H* out() {
        reset();
        return &h;
    }
};

using Context = Handle<IPLContext, iplContextRelease>;
using Hrtf = Handle<IPLHRTF, iplHRTFRelease>;
using Binaural = Handle<IPLBinauralEffect, iplBinauralEffectRelease>;
using Scene = Handle<IPLScene, iplSceneRelease>;
using Simulator = Handle<IPLSimulator, iplSimulatorRelease>;
using Source = Handle<IPLSource, iplSourceRelease>;
using Reflection = Handle<IPLReflectionEffect, iplReflectionEffectRelease>;
using Decoder = Handle<IPLAmbisonicsDecodeEffect, iplAmbisonicsDecodeEffectRelease>;
using Probes = Handle<IPLProbeBatch, iplProbeBatchRelease>;
using Serialized = Handle<IPLSerializedObject, iplSerializedObjectRelease>;

constexpr u32 kMaxChannels = 9; // order 2

[[nodiscard]] IPLVector3 vec(const Vec3& v) { return {v.x, v.y, v.z}; }

void IPLCALL log_message(IPLLogLevel level, const char* message) {
    if (level == IPL_LOGLEVEL_ERROR || level == IPL_LOGLEVEL_WARNING) log_warn(std::string("Steam Audio: ") + message);
}

[[nodiscard]] std::unexpected<Error> failed(const char* what) {
    return make_error(ErrorCode::Unknown, std::string("Steam Audio: ") + what + " failed.");
}

[[nodiscard]] Result<void> create_context(Context& context) {
    IPLContextSettings s{};
    s.version = STEAMAUDIO_VERSION;
    s.logCallback = log_message;
    s.simdLevel = IPL_SIMDLEVEL_AVX;
    if (iplContextCreate(&s, context.out()) != IPL_STATUS_SUCCESS) return failed("iplContextCreate");
    return {};
}

struct Mesh {
    std::vector<IPLVector3> vertices;
    std::vector<IPLTriangle> triangles;
    std::vector<IPLint32> material_of;
    std::vector<IPLMaterial> materials;
    Vec3 lo{1e9f}, hi{-1e9f};

    IPLint32 add_material(f32 absorption, f32 transmission_db) {
        const f32 a = std::clamp(absorption, 0.01f, 1.0f);
        const f32 t = std::pow(10.0f, std::clamp(transmission_db, -100.0f, 0.0f) / 20.0f);
        // The engine's single coefficient, with the usual rise towards high frequencies.
        materials.push_back({{0.7f * a, a, (std::min)(1.0f, 1.4f * a)}, 0.1f, {t, t * 0.5f, t * 0.25f}});
        return static_cast<IPLint32>(materials.size() - 1);
    }
    void add_vertex(const Vec3& p) {
        vertices.push_back(vec(p));
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    void add(const std::vector<AcousticBox>& boxes, const std::vector<AcousticMesh>& meshes) {
        for (const AcousticBox& b : boxes) {
            const IPLint32 base = static_cast<IPLint32>(vertices.size()), material = add_material(b.absorption, b.transmission_db);
            for (u32 i = 0; i < 8; ++i) {
                const Vec3 corner((i & 1u) ? 1.0f : -1.0f, (i & 2u) ? 1.0f : -1.0f, (i & 4u) ? 1.0f : -1.0f);
                add_vertex(b.center + b.rotation * (corner * b.half_extents));
            }
            // Outward winding (counter-clockwise from outside).
            static constexpr IPLint32 kFaces[12][3] = {{0, 2, 3}, {0, 3, 1}, {4, 5, 7}, {4, 7, 6}, {0, 1, 5}, {0, 5, 4},
                                                       {2, 6, 7}, {2, 7, 3}, {0, 4, 6}, {0, 6, 2}, {1, 3, 7}, {1, 7, 5}};
            for (const auto& f : kFaces) {
                triangles.push_back({{base + f[0], base + f[1], base + f[2]}});
                material_of.push_back(material);
            }
        }
        for (const AcousticMesh& m : meshes) {
            const IPLint32 base = static_cast<IPLint32>(vertices.size()), material = add_material(m.absorption, m.transmission_db);
            for (const Vec3& p : m.positions) add_vertex(p);
            for (usize i = 0; i + 2 < m.indices.size(); i += 3) {
                if ((std::max)({m.indices[i], m.indices[i + 1], m.indices[i + 2]}) >= m.positions.size()) continue;
                triangles.push_back({{base + static_cast<IPLint32>(m.indices[i]), base + static_cast<IPLint32>(m.indices[i + 1]),
                                      base + static_cast<IPLint32>(m.indices[i + 2])}});
                material_of.push_back(material);
            }
        }
    }
};

[[nodiscard]] Result<void> build_scene(IPLContext context, Mesh& mesh, Scene& scene) {
    IPLSceneSettings s{};
    s.type = IPL_SCENETYPE_DEFAULT;
    if (iplSceneCreate(context, &s, scene.out()) != IPL_STATUS_SUCCESS) return failed("iplSceneCreate");
    if (!mesh.triangles.empty()) {
        IPLStaticMeshSettings ms{};
        ms.numVertices = static_cast<IPLint32>(mesh.vertices.size());
        ms.numTriangles = static_cast<IPLint32>(mesh.triangles.size());
        ms.numMaterials = static_cast<IPLint32>(mesh.materials.size());
        ms.vertices = mesh.vertices.data();
        ms.triangles = mesh.triangles.data();
        ms.materialIndices = mesh.material_of.data();
        ms.materials = mesh.materials.data();
        IPLStaticMesh sm = nullptr;
        if (iplStaticMeshCreate(scene.h, &ms, &sm) != IPL_STATUS_SUCCESS) return failed("iplStaticMeshCreate");
        iplStaticMeshAdd(sm, scene.h);
        iplStaticMeshRelease(&sm); // the scene keeps it
    }
    iplSceneCommit(scene.h);
    return {};
}

[[nodiscard]] IPLBakedDataIdentifier reverb_identifier() {
    IPLBakedDataIdentifier id{};
    id.type = IPL_BAKEDDATATYPE_REFLECTIONS;
    id.variation = IPL_BAKEDDATAVARIATION_REVERB;
    return id;
}

[[nodiscard]] IPLCoordinateSpace3 space(const Vec3& position, const Vec3& forward, const Vec3& up) {
    const Vec3 ahead = glm::length(forward) > 1e-4f ? glm::normalize(forward) : Vec3(0.0f, 0.0f, -1.0f);
    Vec3 right = glm::cross(ahead, up);
    right = glm::length(right) > 1e-4f ? glm::normalize(right) : Vec3(1.0f, 0.0f, 0.0f);
    return {vec(right), vec(glm::cross(right, ahead)), vec(ahead), vec(position)};
}

struct ListenerPose {
    Vec3 position{0.0f}, forward{0.0f, 0.0f, -1.0f}, up{0.0f, 1.0f, 0.0f};
};

} // namespace

struct SteamAudio::Impl {
    SteamAudioDesc desc;
    Context context;
    Hrtf hrtf;
    std::vector<std::unique_ptr<Binaural>> binaural;

    // Reverb. The worker owns scene / probes / simulator inputs; the render thread owns the effects.
    Scene scene;
    Probes probes;
    Simulator simulator;
    Source source;
    Reflection reflection;
    Decoder decoder;
    std::array<std::array<f32, kMixBlock>, kMaxChannels> ambi{};
    std::atomic<bool> ready{false}; ///< at least one simulation finished
    // Listener orientation for the render thread (sequence lock over plain atomics).
    std::array<std::atomic<f32>, 6> facing{};

    mutable std::mutex mutex;
    std::condition_variable wake, done;
    bool quit = false, geometry_dirty = false, probes_dirty = false, listener_dirty = false;
    std::unique_ptr<Mesh> pending_mesh;
    std::vector<u8> pending_probes;
    ListenerPose listener;
    u64 requested = 0, finished = 0;
    SteamAudioStats stats;
    std::thread worker;

    ~Impl() {
        if (worker.joinable()) {
            {
                const std::scoped_lock lock(mutex);
                quit = true;
            }
            wake.notify_all();
            worker.join();
        }
    }

    [[nodiscard]] u32 channels() const { return (desc.order + 1) * (desc.order + 1); }
    [[nodiscard]] IPLint32 ir_size() const { return static_cast<IPLint32>(desc.reverb_seconds * static_cast<f32>(desc.sample_rate)); }

    [[nodiscard]] Result<void> init_reverb(IPLAudioSettings& audio) {
        IPLSimulationSettings s{};
        s.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
        s.sceneType = IPL_SCENETYPE_DEFAULT;
        s.reflectionType = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
        s.maxNumRays = static_cast<IPLint32>(desc.rays);
        s.numDiffuseSamples = 32;
        s.maxDuration = desc.reverb_seconds;
        s.maxOrder = static_cast<IPLint32>(desc.order);
        s.maxNumSources = 1;
        s.numThreads = static_cast<IPLint32>(desc.threads);
        s.samplingRate = audio.samplingRate;
        s.frameSize = audio.frameSize;
        if (iplSimulatorCreate(context.h, &s, simulator.out()) != IPL_STATUS_SUCCESS) return failed("iplSimulatorCreate");
        Mesh empty;
        if (auto r = build_scene(context.h, empty, scene); !r) return r;
        iplSimulatorSetScene(simulator.h, scene.h);
        IPLSourceSettings ss{IPL_SIMULATIONFLAGS_REFLECTIONS};
        if (iplSourceCreate(simulator.h, &ss, source.out()) != IPL_STATUS_SUCCESS) return failed("iplSourceCreate");
        iplSourceAdd(source.h, simulator.h);
        iplSimulatorCommit(simulator.h);
        IPLReflectionEffectSettings rs{IPL_REFLECTIONEFFECTTYPE_CONVOLUTION, ir_size(), static_cast<IPLint32>(channels())};
        if (iplReflectionEffectCreate(context.h, &audio, &rs, reflection.out()) != IPL_STATUS_SUCCESS) return failed("iplReflectionEffectCreate");
        IPLAmbisonicsDecodeEffectSettings ds{};
        ds.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
        ds.hrtf = hrtf.h;
        ds.maxOrder = static_cast<IPLint32>(desc.order);
        if (iplAmbisonicsDecodeEffectCreate(context.h, &audio, &ds, decoder.out()) != IPL_STATUS_SUCCESS) return failed("iplAmbisonicsDecodeEffectCreate");
        worker = std::thread([this] { run(); });
        return {};
    }

    void store_facing(const ListenerPose& l) {
        const f32 v[6] = {l.forward.x, l.forward.y, l.forward.z, l.up.x, l.up.y, l.up.z};
        for (usize i = 0; i < 6; ++i) facing[i].store(v[i], std::memory_order_relaxed);
    }

    void run() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); // never ahead of the game or the audio device
#endif
        std::unique_lock lock(mutex);
        while (true) {
            wake.wait(lock, [&] { return quit || geometry_dirty || probes_dirty || listener_dirty; });
            if (quit) return;
            const u64 step = requested;
            const std::unique_ptr<Mesh> mesh = geometry_dirty ? std::move(pending_mesh) : nullptr;
            const bool swap_probes = probes_dirty;
            const std::vector<u8> probe_data = swap_probes ? std::move(pending_probes) : std::vector<u8>{};
            const ListenerPose pose = listener;
            geometry_dirty = probes_dirty = listener_dirty = false;
            lock.unlock();

            const auto t0 = std::chrono::steady_clock::now();
            if (mesh) apply_geometry(*mesh);
            if (swap_probes) apply_probes(probe_data);
            simulate(pose);
            const f32 ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ready.store(true, std::memory_order_release);

            lock.lock();
            ++stats.simulations;
            stats.simulation_ms = ms;
            if (mesh) stats.triangles = static_cast<u32>(mesh->triangles.size());
            if (swap_probes) stats.probes = probes.h != nullptr ? static_cast<u32>(iplProbeBatchGetNumProbes(probes.h)) : 0u;
            finished = step;
            done.notify_all();
            wake.wait_for(lock, std::chrono::duration<f32>(desc.interval_s), [&] { return quit; });
        }
    }

    void apply_geometry(Mesh& mesh) {
        if (auto r = build_scene(context.h, mesh, scene); !r) { // the simulator holds its own reference
            log_error(r.error().message);
            return;
        }
        iplSimulatorSetScene(simulator.h, scene.h);
        iplSimulatorCommit(simulator.h);
    }

    void apply_probes(const std::vector<u8>& data) {
        if (probes.h != nullptr) iplSimulatorRemoveProbeBatch(simulator.h, probes.h);
        probes.reset();
        if (!data.empty()) {
            std::vector<u8> copy = data;
            IPLSerializedObjectSettings so{copy.data(), copy.size()};
            Serialized object;
            if (iplSerializedObjectCreate(context.h, &so, object.out()) != IPL_STATUS_SUCCESS ||
                iplProbeBatchLoad(context.h, object.h, probes.out()) != IPL_STATUS_SUCCESS) {
                log_error("Steam Audio: the baked reverb could not be read; tracing instead.");
                probes.h = nullptr;
            } else {
                iplProbeBatchCommit(probes.h);
                iplSimulatorAddProbeBatch(simulator.h, probes.h);
            }
        }
        iplSimulatorCommit(simulator.h);
    }

    void simulate(const ListenerPose& pose) {
        // The reverb of the listener's own position: source = listener.
        IPLSimulationInputs in{};
        in.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
        in.source = space(pose.position, pose.forward, pose.up);
        in.reverbScale[0] = in.reverbScale[1] = in.reverbScale[2] = 1.0f;
        in.baked = probes.h != nullptr ? IPL_TRUE : IPL_FALSE;
        in.bakedDataIdentifier = reverb_identifier();
        iplSourceSetInputs(source.h, IPL_SIMULATIONFLAGS_REFLECTIONS, &in);
        IPLSimulationSharedInputs shared{};
        shared.listener = in.source;
        shared.numRays = static_cast<IPLint32>(desc.rays);
        shared.numBounces = static_cast<IPLint32>(desc.bounces);
        shared.duration = desc.reverb_seconds;
        shared.order = static_cast<IPLint32>(desc.order);
        shared.irradianceMinDistance = 1.0f;
        iplSimulatorSetSharedInputs(simulator.h, IPL_SIMULATIONFLAGS_REFLECTIONS, &shared);
        iplSimulatorRunReflections(simulator.h);
    }
};

SteamAudio::SteamAudio() : impl_(std::make_unique<Impl>()) {}
SteamAudio::~SteamAudio() = default;
bool SteamAudio::available() noexcept { return true; }

Result<std::unique_ptr<SteamAudio>> SteamAudio::create(const SteamAudioDesc& desc) {
    if (desc.order > 2 || !(desc.reverb_seconds >= 0.2f && desc.reverb_seconds <= 2.0f) || desc.rays < 64 || desc.rays > 65536 ||
        desc.bounces == 0 || desc.bounces > 128 || desc.threads == 0 || desc.threads > 64 || !(desc.interval_s >= 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "SteamAudioDesc: order 0-2, reverb_seconds 0.2-2, rays 64-65536, bounces 1-128.");
    }
    std::unique_ptr<SteamAudio> out(new SteamAudio());
    Impl& m = *out->impl_;
    m.desc = desc;
    if (auto r = create_context(m.context); !r) return std::unexpected(r.error());
    IPLAudioSettings audio{static_cast<IPLint32>(desc.sample_rate), static_cast<IPLint32>(kMixBlock)};
    IPLHRTFSettings hs{};
    hs.type = IPL_HRTFTYPE_DEFAULT;
    hs.volume = 1.0f;
    hs.normType = IPL_HRTFNORMTYPE_RMS;
    if (iplHRTFCreate(m.context.h, &audio, &hs, m.hrtf.out()) != IPL_STATUS_SUCCESS) return failed("iplHRTFCreate");
    IPLBinauralEffectSettings bs{m.hrtf.h};
    for (u32 i = 0; i < desc.slots; ++i) {
        m.binaural.push_back(std::make_unique<Binaural>());
        if (iplBinauralEffectCreate(m.context.h, &audio, &bs, m.binaural.back()->out()) != IPL_STATUS_SUCCESS) return failed("iplBinauralEffectCreate");
    }
    if (desc.reverb) {
        if (auto r = m.init_reverb(audio); !r) return std::unexpected(r.error());
    }
    return out;
}

void SteamAudio::process(u32 slot, bool restart, const Vec3& direction, const f32* mono, f32* stereo) {
    Impl& m = *impl_;
    const IPLBinauralEffect effect = m.binaural[slot]->h;
    if (restart) iplBinauralEffectReset(effect);
    std::array<f32, kMixBlock> left, right;
    f32* in_ptr[1] = {const_cast<f32*>(mono)};
    f32* out_ptr[2] = {left.data(), right.data()};
    IPLAudioBuffer in{1, static_cast<IPLint32>(kMixBlock), in_ptr}, out{2, static_cast<IPLint32>(kMixBlock), out_ptr};
    IPLBinauralEffectParams p{};
    p.direction = {direction.x, direction.y, -direction.z}; // Steam Audio looks down -z
    p.interpolation = m.desc.bilinear ? IPL_HRTFINTERPOLATION_BILINEAR : IPL_HRTFINTERPOLATION_NEAREST;
    p.spatialBlend = 1.0f;
    p.hrtf = m.hrtf.h;
    iplBinauralEffectApply(effect, &p, &in, &out);
    for (u32 i = 0; i < kMixBlock; ++i) {
        stereo[i * 2] = left[i];
        stereo[i * 2 + 1] = right[i];
    }
}

void SteamAudio::process_reverb(const f32* mono, f32* stereo) {
    Impl& m = *impl_;
    if (!m.ready.load(std::memory_order_acquire)) return;
    IPLSimulationOutputs sim{};
    iplSourceGetOutputs(m.source.h, IPL_SIMULATIONFLAGS_REFLECTIONS, &sim);
    IPLReflectionEffectParams p = sim.reflections;
    p.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
    p.numChannels = static_cast<IPLint32>(m.channels());
    p.irSize = m.ir_size();
    std::array<f32*, kMaxChannels> ambi_ptr{};
    for (u32 c = 0; c < m.channels(); ++c) ambi_ptr[c] = m.ambi[c].data();
    f32* in_ptr[1] = {const_cast<f32*>(mono)};
    IPLAudioBuffer in{1, static_cast<IPLint32>(kMixBlock), in_ptr};
    IPLAudioBuffer ambi{p.numChannels, static_cast<IPLint32>(kMixBlock), ambi_ptr.data()};
    iplReflectionEffectApply(m.reflection.h, &p, &in, &ambi, nullptr);

    std::array<f32, 6> v;
    for (usize i = 0; i < 6; ++i) v[i] = m.facing[i].load(std::memory_order_relaxed);
    IPLAmbisonicsDecodeEffectParams d{};
    d.order = static_cast<IPLint32>(m.desc.order);
    d.hrtf = m.hrtf.h;
    d.orientation = space(Vec3(0.0f), Vec3(v[0], v[1], v[2]), Vec3(v[3], v[4], v[5]));
    d.binaural = IPL_TRUE;
    std::array<f32, kMixBlock> left, right;
    f32* out_ptr[2] = {left.data(), right.data()};
    IPLAudioBuffer out{2, static_cast<IPLint32>(kMixBlock), out_ptr};
    iplAmbisonicsDecodeEffectApply(m.decoder.h, &d, &ambi, &out);
    for (u32 i = 0; i < kMixBlock; ++i) {
        stereo[i * 2] += left[i];
        stereo[i * 2 + 1] += right[i];
    }
}

void SteamAudio::set_geometry(const std::vector<AcousticBox>& boxes, const std::vector<AcousticMesh>& meshes) {
    auto mesh = std::make_unique<Mesh>();
    mesh->add(boxes, meshes);
    {
        const std::scoped_lock lock(impl_->mutex);
        impl_->pending_mesh = std::move(mesh);
        impl_->geometry_dirty = true;
        ++impl_->requested;
    }
    impl_->wake.notify_one();
}

void SteamAudio::set_listener(const Vec3& position, const Vec3& forward, const Vec3& up) {
    const ListenerPose pose{position, forward, up};
    impl_->store_facing(pose);
    {
        const std::scoped_lock lock(impl_->mutex);
        const bool moved = glm::length(position - impl_->listener.position) > 0.05f || impl_->requested == 0;
        if (!moved) return;
        impl_->listener = pose;
        impl_->listener_dirty = true;
        ++impl_->requested;
    }
    impl_->wake.notify_one();
}

Result<void> SteamAudio::load_probes(std::span<const u8> data) {
    if (!impl_->desc.reverb) return make_error(ErrorCode::InvalidArgument, "SteamAudioDesc::reverb is off.");
    {
        const std::scoped_lock lock(impl_->mutex);
        impl_->pending_probes.assign(data.begin(), data.end());
        impl_->probes_dirty = true;
        ++impl_->requested;
    }
    impl_->wake.notify_one();
    return {};
}

SteamAudioStats SteamAudio::stats() const {
    const std::scoped_lock lock(impl_->mutex);
    return impl_->stats;
}

void SteamAudio::wait_simulated() {
    std::unique_lock lock(impl_->mutex);
    if (!impl_->worker.joinable()) return;
    const u64 want = impl_->requested;
    impl_->done.wait(lock, [&] { return impl_->finished >= want; });
}

Result<SteamBake> SteamAudio::bake(const std::vector<AcousticBox>& boxes, const std::vector<AcousticMesh>& meshes, const SteamBakeDesc& desc) {
    Mesh mesh;
    mesh.add(boxes, meshes);
    if (mesh.triangles.empty()) return make_error(ErrorCode::InvalidArgument, "Nothing to bake: no acoustic geometry.");
    if (!(desc.probe_spacing >= 0.25f) || desc.order > 2 || desc.rays == 0 || desc.bounces == 0 || desc.threads == 0 ||
        !(desc.reverb_seconds >= 0.2f && desc.reverb_seconds <= 2.0f)) {
        return make_error(ErrorCode::InvalidArgument, "SteamBakeDesc: probe_spacing >= 0.25, order 0-2, reverb_seconds 0.2-2.");
    }
    const auto t0 = std::chrono::steady_clock::now();
    Context context;
    if (auto r = create_context(context); !r) return std::unexpected(r.error());
    Scene scene;
    if (auto r = build_scene(context.h, mesh, scene); !r) return std::unexpected(r.error());
    IPLProbeArray array = nullptr;
    if (iplProbeArrayCreate(context.h, &array) != IPL_STATUS_SUCCESS) return failed("iplProbeArrayCreate");
    const Vec3 centre = 0.5f * (mesh.lo + mesh.hi), size = glm::max(mesh.hi - mesh.lo, Vec3(0.1f));
    IPLProbeGenerationParams gp{};
    gp.type = IPL_PROBEGENERATIONTYPE_UNIFORMFLOOR;
    gp.spacing = desc.probe_spacing;
    gp.height = desc.probe_height;
    gp.transform = {{{size.x, 0, 0, centre.x}, {0, size.y, 0, centre.y}, {0, 0, size.z, centre.z}, {0, 0, 0, 1}}};
    iplProbeArrayGenerateProbes(array, scene.h, &gp);
    Probes batch;
    if (iplProbeBatchCreate(context.h, batch.out()) != IPL_STATUS_SUCCESS) {
        iplProbeArrayRelease(&array);
        return failed("iplProbeBatchCreate");
    }
    SteamBake out{.probes = static_cast<u32>(iplProbeArrayGetNumProbes(array))};
    iplProbeBatchAddProbeArray(batch.h, array);
    iplProbeArrayRelease(&array);
    if (out.probes == 0) return make_error(ErrorCode::InvalidArgument, "No probe found a floor inside the geometry.");
    iplProbeBatchCommit(batch.h);
    IPLReflectionsBakeParams bp{};
    bp.scene = scene.h;
    bp.probeBatch = batch.h;
    bp.sceneType = IPL_SCENETYPE_DEFAULT;
    bp.identifier = reverb_identifier();
    bp.bakeFlags = IPL_REFLECTIONSBAKEFLAGS_BAKECONVOLUTION;
    bp.numRays = static_cast<IPLint32>(desc.rays);
    bp.numDiffuseSamples = 1024;
    bp.numBounces = static_cast<IPLint32>(desc.bounces);
    bp.simulatedDuration = desc.reverb_seconds;
    bp.savedDuration = desc.reverb_seconds;
    bp.order = static_cast<IPLint32>(desc.order);
    bp.numThreads = static_cast<IPLint32>(desc.threads);
    bp.irradianceMinDistance = 1.0f;
    bp.rayBatchSize = 1;
    bp.bakeBatchSize = 1;
    iplReflectionsBakerBake(context.h, &bp, nullptr, nullptr);
    IPLSerializedObjectSettings so{};
    Serialized object;
    if (iplSerializedObjectCreate(context.h, &so, object.out()) != IPL_STATUS_SUCCESS) return failed("iplSerializedObjectCreate");
    iplProbeBatchSave(batch.h, object.h);
    const auto* bytes = iplSerializedObjectGetData(object.h);
    out.data.assign(bytes, bytes + iplSerializedObjectGetSize(object.h));
    out.seconds = std::chrono::duration<f32>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

} // namespace yr::audio

#else

namespace yr::audio {

struct SteamAudio::Impl {};
SteamAudio::SteamAudio() = default;
SteamAudio::~SteamAudio() = default;
bool SteamAudio::available() noexcept { return false; }
Result<std::unique_ptr<SteamAudio>> SteamAudio::create(const SteamAudioDesc&) {
    return make_error(ErrorCode::UnsupportedFeature, "This build has no Steam Audio (YR_ENABLE_STEAM_AUDIO).");
}
void SteamAudio::process(u32, bool, const Vec3&, const f32*, f32*) {}
void SteamAudio::process_reverb(const f32*, f32*) {}
void SteamAudio::set_geometry(const std::vector<AcousticBox>&, const std::vector<AcousticMesh>&) {}
void SteamAudio::set_listener(const Vec3&, const Vec3&, const Vec3&) {}
Result<void> SteamAudio::load_probes(std::span<const u8>) {
    return make_error(ErrorCode::UnsupportedFeature, "This build has no Steam Audio (YR_ENABLE_STEAM_AUDIO).");
}
SteamAudioStats SteamAudio::stats() const { return {}; }
void SteamAudio::wait_simulated() {}
Result<SteamBake> SteamAudio::bake(const std::vector<AcousticBox>&, const std::vector<AcousticMesh>&, const SteamBakeDesc&) {
    return make_error(ErrorCode::UnsupportedFeature, "This build has no Steam Audio (YR_ENABLE_STEAM_AUDIO).");
}

} // namespace yr::audio

#endif
