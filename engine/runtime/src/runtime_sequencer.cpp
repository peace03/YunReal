// Item 239 (Phase G2-c): playback of cutscene sequences: assets, start / end, event coroutines and the
// per-step tick. Writing the evaluated state onto the scene is in runtime_sequencer_apply.cpp.
#include "runtime_sequencer_state.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <sstream>

namespace yr::runtime {

namespace {

/// Tools an event step may call: gameplay side effects. File, capture, load and playback tools are out.
constexpr std::array kEventTools{"scene.patch",      "character.drive",  "narrative.act", "narrative.hint",
                                 "forensics.scan",   "forensics.break",  "camera.director", "facial.play",
                                 "facial.set",       "weather.set",      "voxel.edit",    "ai.noise",
                                 "interact.input",   "trigger.teleport", "camera.splash",  "camera.lens",
                                 "camera.impulse",   "camera.rig",       "camera.optics",
                                 "surface_fx.set",   "screen_fx.set",    "screen_fx.shockwave", "screen_fx.transition",
                                 "render.set_style_preset", "camera.set_projection"};

[[nodiscard]] Result<std::string> read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Cannot read the sequence file.", detail::path_to_utf8(p));
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

bool EngineRuntime::Impl::sequence_event_tool_allowed(std::string_view tool) {
    return std::ranges::find(kEventTools, tool) != kEventTools.end();
}

void EngineRuntime::Impl::SequencerRuntimeDeleter::operator()(SequencerRuntime* p) const noexcept { delete p; }

void EngineRuntime::Impl::ensure_sequencer() {
    if (!sequencer_rt) sequencer_rt.reset(new SequencerRuntime());
}

bool EngineRuntime::Impl::sequence_installed() const noexcept { return sequencer_rt && sequencer_rt->installed; }

bool EngineRuntime::Impl::sequence_holds_sim() const noexcept {
    return sequence_installed() && sequencer_rt->player.state() == sequencer::PlayState::Paused;
}

bool EngineRuntime::Impl::sequence_blocks_input() const noexcept {
    return sequence_installed() && sequencer_rt->player.active() && sequencer_rt->player.sequence().block_input;
}

void EngineRuntime::Impl::prepare_sequence(const std::string& path, bool reload) {
    ensure_sequencer();
    SequencerRuntime& rt = *sequencer_rt;
    if (const auto it = rt.assets.find(path); it != rt.assets.end() && !reload) return;
    SequencerRuntime::Asset a;
    if (auto file = f2a_tool_path(path); !file) {
        a.error = describe(file.error());
    } else {
        a.file = *file;
        std::error_code ec;
        a.mtime = std::filesystem::last_write_time(a.file, ec);
        auto text = read_file(a.file);
        auto seq = text ? sequencer::load_sequence(*text) : Result<sequencer::Sequence>(std::unexpected(text.error()));
        if (seq) {
            for (const sequencer::DialogueCue& d : seq->dialogue) {
                if (d.lipsync.empty()) continue;
                rt.face_warm.insert(d.speaker);
                (void)sequence_facial_clip(d.lipsync);
            }
            a.sequence = std::make_shared<const sequencer::Sequence>(std::move(*seq));
        } else {
            a.error = describe(seq.error());
        }
    }
    if (!a.error.empty()) log_warn("Sequence '" + path + "': " + a.error);
    rt.assets.insert_or_assign(path, std::move(a));
}

std::shared_ptr<const facial::FacialClip> EngineRuntime::Impl::sequence_facial_clip(const std::string& path) {
    SequencerRuntime& rt = *sequencer_rt;
    if (const auto it = rt.facial_clips.find(path); it != rt.facial_clips.end()) return it->second;
    std::shared_ptr<const facial::FacialClip> out;
    auto file = f2a_tool_path(path);
    auto clip = file ? facial::load_clip(*file) : Result<facial::FacialClip>(std::unexpected(file.error()));
    if (clip) out = std::make_shared<const facial::FacialClip>(std::move(*clip));
    else log_warn("Sequence lipsync '" + path + "': " + describe(clip.error())); // once: the null is cached
    rt.facial_clips.emplace(path, out);
    return out;
}

Result<void> EngineRuntime::Impl::start_sequence(const std::string& path, f64 start_s, bool paused, bool watch) {
    ensure_sequencer();
    SequencerRuntime& rt = *sequencer_rt;
    if (rt.installed) return make_error(ErrorCode::AlreadyExists, "A sequence is already active (sequence.control stop / skip first).", rt.path);
    const bool stale = watch || (rt.assets.contains(path) && rt.assets.at(path).sequence == nullptr);
    prepare_sequence(path, stale);
    const SequencerRuntime::Asset& a = rt.assets.at(path);
    if (!a.sequence) return make_error(ErrorCode::InvalidArgument, "Sequence is not usable.", a.error);
    sequence_end_blend_out(); // a running blend-out is cut: the new sequence owns the camera
    rt.path = path;
    rt.watch = watch;
    rt.watch_clock = 0.0f;
    ++rt.play_id;
    rt.player.start(*a.sequence, start_s, paused);
    rt.base_pose = sequence_gameplay_pose();
    rt.installed = true;
    rt.add_log("started", rt.player.sequence().name.empty() ? path : rt.player.sequence().name);
    refresh_sequence();
    return {};
}

void EngineRuntime::Impl::refresh_sequence() {
    SequencerRuntime& rt = *sequencer_rt;
    rt.state = sequencer::evaluate(rt.player.sequence(), rt.player.time());
    rt.hash = sequencer::state_hash(rt.state);
    apply_sequence_state();
}

coro::Task<> EngineRuntime::Impl::SequencerRuntime::run_event(Impl* impl, sequencer::EventCue cue,
                                                              std::shared_ptr<EventRun> run, bool fast) {
    f64 due = 0.0;
    for (u32 i = run->next; i < cue.steps.size(); ++i) {
        const sequencer::EventStep& step = cue.steps[i];
        due += step.wait_s;
        if (!fast && step.wait_s > 0.0f) co_await coro::until([run, due] { return run->clock >= due; });
        run->next = i + 1; // before the call: a step never runs twice
        if (step.tool.empty()) continue;
        if (!sequence_event_tool_allowed(step.tool)) {
            impl->sequencer_rt->add_log("error", cue.name, "tool not available to sequence events: " + step.tool);
            continue;
        }
        const auto r = impl->mcp_registry->invoke(step.tool, step.params);
        impl->sequencer_rt->add_log(r ? "step" : "error", cue.name, r ? step.tool : step.tool + ": " + describe(r.error()));
        if (!r) log_warn("Sequence event '" + cue.name + "', " + step.tool + ": " + describe(r.error()));
    }
    run->done = true;
}

void EngineRuntime::Impl::spawn_sequence_event(const sequencer::EventCue& cue, bool fast, u32 first_step) {
    auto run = std::make_shared<SequencerRuntime::EventRun>();
    run->next = first_step;
    const coro::ProcessId id =
        coro_scheduler().spawn(SequencerRuntime::run_event(this, cue, run, fast), {.name = "sequence:" + cue.name});
    if (!run->done) sequencer_rt->running.push_back({.cue = cue, .run = run, .process = id});
}

void EngineRuntime::Impl::consume_sequence_step(const sequencer::Step& step) {
    SequencerRuntime& rt = *sequencer_rt;
    if (step.end == sequencer::EndReason::Skipped) {
        // Mandatory events in flight run their remaining steps now, before the later ones; the rest stops.
        auto running = std::move(rt.running);
        rt.running.clear();
        for (const SequencerRuntime::Running& r : running) {
            if (r.run->done) continue;
            (void)coro_scheduler().cancel(r.process);
            if (r.cue.mandatory) spawn_sequence_event(r.cue, true, r.run->next);
        }
    } else if (step.end == sequencer::EndReason::Stopped) {
        cancel_sequence_events();
    }
    for (const sequencer::FiredEvent& e : step.fired) {
        const sequencer::EventCue cue = rt.player.sequence().events[e.index];
        rt.add_log("event", cue.name, e.fast_forward ? "fast_forward" : "");
        spawn_sequence_event(cue, e.fast_forward, 0);
    }
    if (step.end != sequencer::EndReason::None) end_sequence(step.end);
}

void EngineRuntime::Impl::cancel_sequence_events() {
    for (const SequencerRuntime::Running& r : sequencer_rt->running) {
        if (!r.run->done) (void)coro_scheduler().cancel(r.process);
    }
    sequencer_rt->running.clear();
}

void EngineRuntime::Impl::end_sequence(sequencer::EndReason reason) {
    SequencerRuntime& rt = *sequencer_rt;
    release_sequence_overrides(reason != sequencer::EndReason::Stopped);
    rt.installed = false;
    rt.watch = false;
    if (reason == sequencer::EndReason::Completed && rt.camera.held && rt.player.sequence().blend_out_s > 0.0f) {
        rt.blend_out_s = rt.player.sequence().blend_out_s;
        rt.blend_out_t = 0.0f;
        rt.inertia.cancel();
        if (rt.player.sequence().blend_out == "inertialize") rt.inertia.start(rt.shown, rt.live_history, rt.blend_out_s, 1.0 / 61.0);
    } else {
        sequence_end_blend_out();
    }
    rt.add_log(sequencer::end_reason_name(reason), rt.path);
}

bool EngineRuntime::Impl::skip_active_sequence() {
    if (!sequence_installed()) return false;
    SequencerRuntime& rt = *sequencer_rt;
    const sequencer::Step step = rt.player.skip();
    if (step.end == sequencer::EndReason::None) return false;
    refresh_sequence(); // the end state is what "keep" tracks leave behind
    consume_sequence_step(step);
    return true;
}

void EngineRuntime::Impl::stop_active_sequence() {
    if (sequence_installed()) consume_sequence_step(sequencer_rt->player.stop());
}

void EngineRuntime::Impl::poll_sequence_file(f32 dt) {
    SequencerRuntime& rt = *sequencer_rt;
    if (!rt.watch || !rt.installed || (rt.watch_clock += dt) < 0.25f) return;
    rt.watch_clock = 0.0f;
    std::error_code ec;
    const auto now = std::filesystem::last_write_time(rt.assets.at(rt.path).file, ec);
    if (ec || now == rt.assets.at(rt.path).mtime) return;
    const auto keep = rt.assets.at(rt.path).sequence;
    prepare_sequence(rt.path, true);
    SequencerRuntime::Asset& a = rt.assets.at(rt.path);
    if (!a.sequence) { // a broken save keeps the running version
        rt.add_log("error", rt.path, a.error);
        a.sequence = keep;
        return;
    }
    release_sequence_overrides(false); // tracks may be gone: start from the gameplay values again
    rt.player.replace(*a.sequence);
    rt.add_log("reloaded", rt.path);
    refresh_sequence();
}

void EngineRuntime::Impl::sequencer_paused_step(f32 unscaled_dt) {
    if (!sequence_installed()) return;
    if (!sequencer_rt->voices.empty()) stop_sequence_voices(); // they start again at the held time
    poll_sequence_file(unscaled_dt);
}

void EngineRuntime::Impl::tick_sequencer(f32 dt) {
    if (!sequencer_rt && world.raw().count<ecs::TriggerVolume>() == 0) return;
    const auto t0 = std::chrono::steady_clock::now();
    if (sequencer_rt) {
        SequencerRuntime& rt = *sequencer_rt;
        std::erase_if(rt.running, [](const SequencerRuntime::Running& r) { return r.run->done; });
        for (const SequencerRuntime::Running& r : rt.running) r.run->clock += sequencer::step_seconds(dt);
        rt.camera_clock += dt;
        if (rt.installed) {
            poll_sequence_file(dt);
            const sequencer::Step step = rt.player.tick(sequencer::step_seconds(dt));
            refresh_sequence();
            sync_sequence_audio();
            consume_sequence_step(step);
        } else {
            tick_sequence_blend_out(dt);
            if (!rt.queue.empty()) {
                const std::string next = rt.queue.front();
                rt.queue.pop_front();
                if (auto r = start_sequence(next, 0.0, false, false); !r) log_warn("Queued sequence: " + describe(r.error()));
            }
        }
    }
    tick_triggers(dt);
    if (sequencer_rt) {
        SequencerRuntime& rt = *sequencer_rt;
        rt.cpu_ms_last = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        rt.cpu_ms_max = (std::max)(rt.cpu_ms_max, rt.cpu_ms_last);
    }
}

void EngineRuntime::Impl::reset_sequencer() {
    if (!sequencer_rt) return;
    SequencerRuntime& rt = *sequencer_rt;
    if (rt.installed) {
        (void)rt.player.stop();
        rt.add_log("stopped", rt.path, "scene changed");
    }
    cancel_sequence_events();
    stop_sequence_voices();
    for (const sequencer::TriggerEvent& ev : rt.triggers.clear()) {
        rt.trigger_log.push_back({.serial = ++rt.trigger_serial, .time_s = ev.time_s, .kind = "exit",
                                  .volume = rt.labels[ev.volume], .actor = rt.labels[ev.actor],
                                  .reason = sequencer::exit_reason_name(ev.reason), .inside_s = ev.inside_s});
    }
    // The entities go away with the scene: nothing to restore. Logs and serials live on.
    rt.installed = false;
    rt.watch = false;
    rt.queue.clear();
    rt.assets.clear();
    rt.facial_clips.clear();
    rt.face_warm.clear();
    rt.labels.clear();
    rt.teleported.clear();
    rt.base_transforms.clear();
    rt.base_lights.clear();
    rt.lips.clear();
    rt.camera = {};
    rt.blend_out_s = 0.0f;
}

SequenceView EngineRuntime::sequence_view(std::string_view locale) const {
    SequenceView v;
    if (!impl_ || !impl_->sequence_installed()) return v;
    const Impl::SequencerRuntime& rt = *impl_->sequencer_rt;
    const sequencer::Sequence& s = rt.player.sequence();
    v = {.active = true, .paused = rt.player.state() == sequencer::PlayState::Paused, .authoring = rt.watch,
         .skippable = s.skippable, .blocks_input = impl_->sequence_blocks_input(), .name = s.name,
         .time_s = static_cast<f32>(rt.player.time()), .duration_s = s.duration_s, .subtitles = {}};
    for (const sequencer::DialogueState& d : rt.state.dialogue) {
        const sequencer::DialogueCue& cue = s.dialogue[d.index];
        v.subtitles.push_back({.key = cue.key, .speaker = cue.speaker_name, .text = sequencer::subtitle_text(cue, locale)});
    }
    return v;
}

bool EngineRuntime::sequence_blocks_input() const noexcept { return impl_ && impl_->sequence_blocks_input(); }

bool EngineRuntime::skip_sequence() { return impl_ && impl_->skip_active_sequence(); }

void EngineRuntime::sync_sequence_input(platform::InputActionSystem& input) const {
    constexpr std::string_view kContext = "sequence";
    const bool want = sequence_blocks_input();
    const bool have = std::ranges::any_of(input.layers(), [&](const auto& l) { return l.context == kContext; });
    if (want == have) return;
    if (!want) {
        input.pop_context(kContext);
        return;
    }
    input.define(kContext, {{.name = std::string(kSequenceSkipAction), .bindings = {"key:space", "pad:b"},
                             .trigger = platform::Trigger::Hold, .trigger_s = 0.6f}});
    input.push_context(kContext, platform::input_priority::kCutscene, true);
}

} // namespace yr::runtime
