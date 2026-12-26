// Item 239 (Phase G2-c): JSON and structural checks of a sequence (see sequence.hpp).
#include "yunreal/sequencer/sequence.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <initializer_list>
#include <utility>

namespace yr::sequencer {

namespace seq_json {

// EventStep::params is an arbitrary JSON object: raw here, a string in the public type.
struct StepJson {
    f32 wait_s = 0.0f;
    std::string tool;
    glz::raw_json params{"{}"};
};

struct EventJson {
    std::string name;
    f32 t = 0.0f;
    bool mandatory = false;
    std::vector<StepJson> steps;
};

struct SequenceJson {
    u32 version = 1;
    std::string name;
    f32 duration_s = 0.0f;
    bool skippable = true;
    bool block_input = true;
    f32 blend_out_s = 0.6f;
    std::string blend_out = "smooth";
    std::vector<CameraShot> camera;
    std::vector<AnimationClip> animation;
    std::vector<TransformTrack> transforms;
    std::vector<DialogueCue> dialogue;
    std::vector<AudioCue> audio;
    std::vector<LightTrack> lights;
    std::vector<EventJson> events;
};

} // namespace seq_json

namespace {

class Checker {
public:
    std::vector<Issue> issues;

    bool expect(bool ok, const std::string& path, std::string message) {
        if (!ok) issues.push_back({path, std::move(message)});
        return ok;
    }
    void range(f32 v, f32 lo, f32 hi, const std::string& path) {
        expect(std::isfinite(v) && v >= lo && v <= hi, path, std::format("must be in [{}, {}]", lo, hi));
    }
    void vec(const Vec3Array& v, const std::string& path) {
        expect(std::ranges::all_of(v, [](f32 x) { return std::isfinite(x) && std::abs(x) <= 1.0e6f; }), path,
               "must be finite");
    }
    void one_of(const std::string& v, std::initializer_list<std::string_view> allowed, const std::string& path) {
        if (std::ranges::find(allowed, v) != allowed.end()) return;
        std::string list;
        for (const std::string_view a : allowed) list += (list.empty() ? "" : " | ") + std::string(a);
        expect(false, path, "must be " + list);
    }
    void ease(const std::string& v, const std::string& path) { one_of(v, {"smooth", "linear", "step", "in", "out"}, path); }
    void span(f32 start, f32 end, f32 duration, const std::string& path) {
        range(start, 0.0f, duration, path + ".start_s");
        range(end, 0.0f, duration, path + ".end_s");
        expect(end > start, path + ".end_s", "must be after start_s");
    }
    template <typename Keys>
    void key_times(const Keys& keys, f32 duration, const std::string& path) {
        expect(!keys.empty(), path, "needs at least one key");
        for (usize i = 0; i < keys.size(); ++i) {
            range(keys[i].t, 0.0f, duration, std::format("{}[{}].t", path, i));
            expect(i == 0 || keys[i].t > keys[i - 1].t, std::format("{}[{}].t", path, i), "must be after the previous key");
        }
    }
};

template <typename Range, typename Less>
void sort_by(Range& r, Less less) {
    std::ranges::stable_sort(r, less);
}

} // namespace

std::vector<Issue> validate(const Sequence& s) {
    Checker c;
    c.expect(s.version == 1, "version", "must be 1");
    if (!c.expect(std::isfinite(s.duration_s) && s.duration_s > 0.0f && s.duration_s <= 3600.0f, "duration_s",
                  "must be in (0, 3600]")) {
        return std::move(c.issues);
    }
    const f32 dur = s.duration_s;
    c.range(s.blend_out_s, 0.0f, 10.0f, "blend_out_s");
    c.one_of(s.blend_out, {"smooth", "inertialize"}, "blend_out");
    for (usize i = 0; i < s.camera.size(); ++i) {
        const CameraShot& shot = s.camera[i];
        const std::string p = std::format("camera[{}]", i);
        c.span(shot.start_s, shot.end_s, dur, p);
        c.range(shot.blend_in_s, 0.0f, std::max(shot.end_s - shot.start_s, 0.0f), p + ".blend_in_s");
        c.one_of(shot.path, {"linear", "spline"}, p + ".path");
        c.vec(shot.look_offset, p + ".look_offset");
        c.one_of(shot.move, {"", "locked", "handheld", "steadicam", "crane"}, p + ".move");
        c.range(shot.move_strength, 0.0f, 4.0f, p + ".move_strength");
        c.expect(std::isfinite(shot.shutter_angle_deg) && shot.shutter_angle_deg <= 360.0f, p + ".shutter_angle_deg", "must be at most 360");
        const auto all_or_none = [&](f32 CameraKey::*field, f32 lo, f32 hi, const char* name) {
            const auto used = std::ranges::count_if(shot.keys, [&](const CameraKey& k) { return k.*field != 0.0f; });
            if (used == 0) return;
            c.expect(used == std::ssize(shot.keys), p + ".keys", std::string(name) + " must be on every key of the shot or on none");
            for (usize k = 0; k < shot.keys.size(); ++k) c.range(shot.keys[k].*field, lo, hi, std::format("{}.keys[{}].{}", p, k, name));
        };
        all_or_none(&CameraKey::focal_mm, 8.0f, 800.0f, "focal_mm");
        all_or_none(&CameraKey::f_stop, 0.7f, 64.0f, "f_stop");
        all_or_none(&CameraKey::focus_m, 0.05f, 1.0e4f, "focus_m");
        c.key_times(shot.keys, std::max(shot.end_s - shot.start_s, 0.0f) + 1.0e-3f, p + ".keys");
        for (usize k = 0; k < shot.keys.size(); ++k) {
            const std::string kp = std::format("{}.keys[{}]", p, k);
            c.vec(shot.keys[k].position, kp + ".position");
            c.range(shot.keys[k].yaw_deg, -3600.0f, 3600.0f, kp + ".yaw_deg");
            c.range(shot.keys[k].pitch_deg, -90.0f, 90.0f, kp + ".pitch_deg");
            c.range(shot.keys[k].fov_deg, 5.0f, 150.0f, kp + ".fov_deg");
            c.range(shot.keys[k].roll_deg, -180.0f, 180.0f, kp + ".roll_deg");
            c.ease(shot.keys[k].ease, kp + ".ease");
        }
        for (usize j = 0; j < i; ++j) {
            c.expect(shot.start_s >= s.camera[j].end_s || shot.end_s <= s.camera[j].start_s, p,
                     std::format("overlaps camera[{}] (use blend_in_s for a crossfade)", j));
        }
    }
    for (usize i = 0; i < s.animation.size(); ++i) {
        const AnimationClip& a = s.animation[i];
        const std::string p = std::format("animation[{}]", i);
        c.expect(!a.entity.empty(), p + ".entity", "is required");
        c.expect(!a.clip.empty(), p + ".clip", "is required");
        c.span(a.start_s, a.end_s, dur, p);
        c.range(a.clip_start_s, 0.0f, 3600.0f, p + ".clip_start_s");
        c.range(a.speed, 0.0f, 10.0f, p + ".speed");
        c.range(a.blend_in_s, 0.0f, 10.0f, p + ".blend_in_s");
        for (usize j = 0; j < i; ++j) {
            const AnimationClip& b = s.animation[j];
            c.expect(a.entity != b.entity || a.start_s >= b.end_s || a.end_s <= b.start_s, p,
                     std::format("overlaps animation[{}] of the same entity", j));
        }
    }
    for (usize i = 0; i < s.transforms.size(); ++i) {
        const TransformTrack& t = s.transforms[i];
        const std::string p = std::format("transforms[{}]", i);
        c.expect(!t.entity.empty(), p + ".entity", "is required");
        c.one_of(t.path, {"linear", "spline"}, p + ".path");
        c.one_of(t.on_end, {"keep", "restore"}, p + ".on_end");
        c.key_times(t.keys, dur, p + ".keys");
        for (usize k = 0; k < t.keys.size(); ++k) {
            const std::string kp = std::format("{}.keys[{}]", p, k);
            c.vec(t.keys[k].position, kp + ".position");
            c.vec(t.keys[k].rotation_euler_deg, kp + ".rotation_euler_deg");
            c.ease(t.keys[k].ease, kp + ".ease");
        }
        for (usize j = 0; j < i; ++j) c.expect(t.entity != s.transforms[j].entity, p + ".entity", "has two transform tracks");
    }
    for (usize i = 0; i < s.dialogue.size(); ++i) {
        const DialogueCue& d = s.dialogue[i];
        const std::string p = std::format("dialogue[{}]", i);
        c.span(d.start_s, d.end_s, dur, p);
        c.range(d.volume, 0.0f, 4.0f, p + ".volume");
        c.expect(!d.text.empty() || !d.key.empty() || !d.voice.empty(), p, "needs text, key or voice");
        c.expect(d.lipsync.empty() || !d.speaker.empty(), p + ".speaker", "is required with lipsync");
    }
    for (usize i = 0; i < s.audio.size(); ++i) {
        const AudioCue& a = s.audio[i];
        const std::string p = std::format("audio[{}]", i);
        c.expect(!a.clip.empty(), p + ".clip", "is required");
        c.span(a.start_s, a.end_s, dur, p);
        c.range(a.clip_start_s, 0.0f, 3600.0f, p + ".clip_start_s");
        c.range(a.volume, 0.0f, 4.0f, p + ".volume");
        c.range(a.fade_in_s, 0.0f, 600.0f, p + ".fade_in_s");
        c.range(a.fade_out_s, 0.0f, 600.0f, p + ".fade_out_s");
    }
    for (usize i = 0; i < s.lights.size(); ++i) {
        const LightTrack& l = s.lights[i];
        const std::string p = std::format("lights[{}]", i);
        c.expect(!l.entity.empty(), p + ".entity", "is required");
        c.one_of(l.on_end, {"keep", "restore"}, p + ".on_end");
        c.key_times(l.keys, dur, p + ".keys");
        for (usize k = 0; k < l.keys.size(); ++k) {
            const std::string kp = std::format("{}.keys[{}]", p, k);
            c.expect(l.keys[k].intensity || l.keys[k].color, kp, "needs intensity or color");
            if (l.keys[k].intensity) c.range(*l.keys[k].intensity, 0.0f, 1.0e6f, kp + ".intensity");
            if (l.keys[k].color) c.vec(*l.keys[k].color, kp + ".color");
            c.ease(l.keys[k].ease, kp + ".ease");
        }
        for (usize j = 0; j < i; ++j) c.expect(l.entity != s.lights[j].entity, p + ".entity", "has two light tracks");
    }
    for (usize i = 0; i < s.events.size(); ++i) {
        const EventCue& e = s.events[i];
        const std::string p = std::format("events[{}]", i);
        c.expect(!e.name.empty(), p + ".name", "is required");
        c.range(e.t, 0.0f, dur, p + ".t");
        c.expect(!e.steps.empty(), p + ".steps", "needs at least one step");
        for (usize k = 0; k < e.steps.size(); ++k) {
            const std::string kp = std::format("{}.steps[{}]", p, k);
            c.range(e.steps[k].wait_s, 0.0f, 600.0f, kp + ".wait_s");
            c.expect(!e.steps[k].tool.empty() || e.steps[k].wait_s > 0.0f, kp, "needs a tool or wait_s");
        }
        for (usize j = 0; j < i; ++j) c.expect(e.name != s.events[j].name, p + ".name", "is used twice");
    }
    return std::move(c.issues);
}

Result<Sequence> parse_sequence(std::string_view json) {
    seq_json::SequenceJson j;
    const std::string text(json);
    if (const auto ec = glz::read_json(j, text); ec) {
        return make_error(ErrorCode::ParseError, "sequence JSON parse failed", glz::format_error(ec, text));
    }
    Sequence s{.version = j.version, .name = std::move(j.name), .duration_s = j.duration_s, .skippable = j.skippable,
               .block_input = j.block_input, .blend_out_s = j.blend_out_s,
               .blend_out = std::move(j.blend_out), .camera = std::move(j.camera),
               .animation = std::move(j.animation), .transforms = std::move(j.transforms),
               .dialogue = std::move(j.dialogue), .audio = std::move(j.audio), .lights = std::move(j.lights),
               .events = {}};
    for (seq_json::EventJson& e : j.events) {
        EventCue cue{.name = std::move(e.name), .t = e.t, .mandatory = e.mandatory, .steps = {}};
        for (seq_json::StepJson& st : e.steps) {
            cue.steps.push_back({.wait_s = st.wait_s, .tool = std::move(st.tool), .params = std::move(st.params.str)});
        }
        s.events.push_back(std::move(cue));
    }
    const auto by_start = [](const auto& a, const auto& b) { return a.start_s < b.start_s; };
    sort_by(s.camera, by_start);
    sort_by(s.animation, by_start);
    sort_by(s.dialogue, by_start);
    sort_by(s.audio, by_start);
    sort_by(s.events, [](const EventCue& a, const EventCue& b) { return a.t < b.t; });
    return s;
}

Result<Sequence> load_sequence(std::string_view json) {
    auto s = parse_sequence(json);
    if (!s) return s;
    const std::vector<Issue> issues = validate(*s);
    if (issues.empty()) return s;
    std::string detail;
    for (const Issue& i : issues) detail += (detail.empty() ? "" : "; ") + i.path + " " + i.message;
    return make_error(ErrorCode::SchemaValidationError, "sequence is not valid", detail);
}

} // namespace yr::sequencer
