// Render thread: dynamic music. One deck plays the current section; a jump (horizontal resequencing)
// starts another deck on the exact frame of the next beat / bar / section end and cross-fades. Stems
// (vertical layers) follow global parameters.
#include "mixer_state.hpp"

namespace yr::audio {

namespace {

u64 grid_after(u64 pos, f64 unit) {
    const u64 k = static_cast<u64>(std::ceil(static_cast<f64>(pos) / unit - 1e-6));
    return static_cast<u64>(std::llround(static_cast<f64>(k) * unit));
}

void release_deck(MusicDeck& d) {
    if (d.track != nullptr) d.track->users.fetch_sub(1, std::memory_order_release);
    d.track = nullptr;
}

} // namespace

void Mixer::Impl::start_deck(const MusicData* next_track, u32 segment, u64 pos, u32 fade_frames) {
    RenderState& s = *r;
    MusicDeck& old = s.decks[s.deck];
    u32 next = s.deck;
    for (u32 k = 1; k < s.decks.size(); ++k) { // a free deck, else the quietest one
        const u32 i = (s.deck + k) % static_cast<u32>(s.decks.size());
        if (!s.decks[i].active()) {
            next = i;
            break;
        }
        if (next == s.deck || s.decks[i].gain < s.decks[next].gain) next = i;
    }
    if (fade_frames > 0 && old.active()) old.step = -1.0f / static_cast<f32>(fade_frames);
    MusicDeck& d = s.decks[next];
    release_deck(d);
    const bool same = old.track == next_track;
    d.track = next_track;
    next_track->users.fetch_add(1, std::memory_order_relaxed);
    d.segment = segment;
    d.pos = pos;
    d.gain = fade_frames > 0 ? 0.0f : 1.0f;
    d.step = fade_frames > 0 ? 1.0f / static_cast<f32>(fade_frames) : 0.0f;
    if (same) {
        d.stem = old.stem;
    } else {
        for (usize k = 0; k < next_track->stems.size(); ++k) {
            const auto& st = next_track->stems[k];
            d.stem[k] = st.gain * (st.rtpc >= 0 ? range_gain(st.range, s.rtpc[static_cast<usize>(st.rtpc)]) : 1.0f);
        }
    }
    s.deck = next;
}

void Mixer::Impl::music_command(const MixCommand& c) {
    RenderState& s = *r;
    switch (c.type) {
    case MixCommand::Type::MusicPlay:
        s.music_target = -1;
        start_deck(c.music, c.music->start, 0, c.frames);
        c.music->users.fetch_sub(1, std::memory_order_release); // the command's own reference
        break;
    case MixCommand::Type::MusicGoto:
        if (s.decks[s.deck].active() && c.index < s.decks[s.deck].track->segments.size()) {
            s.music_target = static_cast<i32>(c.index);
        }
        break;
    case MixCommand::Type::MusicStop:
        s.music_target = -1;
        for (MusicDeck& d : s.decks) {
            if (d.active()) d.step = -1.0f / static_cast<f32>((std::max)(c.frames, 1u));
        }
        break;
    default: break;
    }
}

void Mixer::Impl::render_music() {
    RenderState& s = *r;
    f32* out = s.bus_in[static_cast<usize>(Bus::Bgm)][0].data();
    for (MusicDeck& d : s.decks) {
        if (!d.active()) continue;
        for (usize k = 0; k < d.track->stems.size(); ++k) {
            const auto& st = d.track->stems[k];
            const f32 target = st.gain * (st.rtpc >= 0 ? range_gain(st.range, s.rtpc[static_cast<usize>(st.rtpc)]) : 1.0f);
            d.stem[k] += (target - d.stem[k]) * st.step;
        }
    }
    u32 offset = 0;
    while (offset < kMixBlock) {
        MusicDeck& cur = s.decks[s.deck];
        u32 n = kMixBlock - offset;
        bool jump = false, wrap = false;
        const MusicData::Transition* tr = nullptr;
        if (cur.active() && cur.step >= 0.0f) {
            const MusicData& t = *cur.track;
            const auto& seg = t.segments[cur.segment];
            u64 at = seg.frames;
            if (s.music_target >= 0) {
                tr = &t.transitions[cur.segment * t.segments.size() + static_cast<usize>(s.music_target)];
                const u64 q = tr->quantize == 0   ? cur.pos
                              : tr->quantize == 1 ? grid_after(cur.pos, t.beat_frames)
                              : tr->quantize == 2 ? grid_after(cur.pos, t.beat_frames * t.beats_per_bar)
                                                  : seg.frames;
                at = (std::min)(at, q);
                jump = at < cur.pos + n;
            } else {
                wrap = at < cur.pos + n;
            }
            if (jump || wrap) n = static_cast<u32>(at - (std::min)(at, cur.pos));
        }
        for (MusicDeck& d : s.decks) {
            if (!d.active()) continue;
            const auto& seg = d.track->segments[d.segment];
            u64 longest = seg.frames;
            for (usize k = 0; k < d.track->stems.size(); ++k) {
                const PcmAsset* a = seg.clips[k];
                if (a == nullptr) continue;
                longest = (std::max)(longest, static_cast<u64>(a->frames));
                const f32 sg = d.stem[k] * d.track->gain;
                if (sg < 1e-5f || d.pos >= a->frames) continue;
                const u32 count = static_cast<u32>((std::min)(static_cast<u64>(n), a->frames - d.pos));
                const f32* x = a->samples.data() + (d.pos + 1) * a->channels; // + guard frame
                f32* y = out + offset * 2;
                f32 g = d.gain;
                for (u32 i = 0; i < count; ++i) {
                    g = std::clamp(g + d.step, 0.0f, 1.0f);
                    y[i * 2] += x[i * a->channels] * g * sg;
                    y[i * 2 + 1] += x[i * a->channels + a->channels - 1] * g * sg;
                }
            }
            d.pos += n;
            d.gain = std::clamp(d.gain + d.step * static_cast<f32>(n), 0.0f, 1.0f);
            if (d.step > 0.0f && d.gain >= 1.0f) d.step = 0.0f;
            const bool faded = d.step < 0.0f && d.gain <= 0.0f;
            if (faded || (&d != &cur && d.pos >= longest)) release_deck(d);
        }
        offset += n;
        if (jump) {
            const u32 to = static_cast<u32>(s.music_target);
            s.music_target = -1;
            const u64 pos = tr->keep_position ? cur.pos % cur.track->segments[to].frames : 0;
            start_deck(cur.track, to, pos, (std::max)(tr->fade_frames, s.mix->micro_fade_frames));
        } else if (wrap) {
            // The authored continuation: no fade, so a clip tail rings over the new section.
            start_deck(cur.track, static_cast<u32>(cur.track->segments[cur.segment].next), 0, 0);
        }
    }
    const MusicDeck& cur = s.decks[s.deck];
    u32 where = 0xFFFFFFFFu;
    if (cur.active()) {
        const f64 bar = cur.track->beat_frames * cur.track->beats_per_bar;
        where = (cur.segment << 16) | (static_cast<u32>(static_cast<f64>(cur.pos) / bar) & 0xFFFFu);
    }
    stats.music_pos.store(where, std::memory_order_relaxed);
}

} // namespace yr::audio
