// Item 239 (Phase G2-c): event crossing, seek and the Mandatory-on-Skip rule.
#include "yunreal/sequencer/sequence_player.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <random>
#include <set>

using namespace yr;
using namespace yr::sequencer;

namespace {

[[nodiscard]] Sequence make() {
    auto s = load_sequence(R"({"duration_s":4,"events":[
        {"name":"start","t":0,"steps":[{"tool":"x"}]},
        {"name":"flag","t":1,"mandatory":true,"steps":[{"tool":"x"}]},
        {"name":"spark","t":2,"steps":[{"tool":"x"}]},
        {"name":"door","t":3,"mandatory":true,"steps":[{"tool":"x"}]},
        {"name":"last","t":4,"mandatory":true,"steps":[{"tool":"x"}]}]})");
    if (!s) FAIL(describe(s.error()));
    return *s;
}

void add(std::vector<u32>& all, const Step& s) {
    for (const FiredEvent& e : s.fired) all.push_back(e.index);
}

} // namespace

TEST_CASE("Playback crosses every event once, both ends included", "[sequencer][player]") {
    for (const f64 dt : {1.0 / 60.0, 0.25, 0.9, 10.0}) {
        SequencePlayer p;
        p.start(make());
        std::vector<u32> fired;
        EndReason end = EndReason::None;
        while (p.active()) {
            const Step s = p.tick(dt);
            add(fired, s);
            if (s.end != EndReason::None) end = s.end;
        }
        REQUIRE(fired == std::vector<u32>{0, 1, 2, 3, 4});
        REQUIRE(end == EndReason::Completed);
        REQUIRE(p.time() == 4.0);
        REQUIRE(p.tick(1.0).fired.empty());
    }
}

TEST_CASE("Skip runs the mandatory events that are left, in order, and nothing else", "[sequencer][player]") {
    SequencePlayer p;
    p.start(make());
    std::vector<u32> before;
    add(before, p.tick(1.5));
    REQUIRE(before == std::vector<u32>{0, 1});
    const Step s = p.skip();
    REQUIRE(s.end == EndReason::Skipped);
    REQUIRE(s.fired.size() == 2);
    REQUIRE((s.fired[0].index == 3 && s.fired[1].index == 4));
    REQUIRE((s.fired[0].fast_forward && s.fired[1].fast_forward));
    REQUIRE(p.skip().end == EndReason::None); // already over

    Sequence locked = make();
    locked.skippable = false;
    p.start(locked);
    REQUIRE(p.skip().end == EndReason::None);
    REQUIRE(p.active());
    REQUIRE(p.stop().fired.empty()); // abort: no side effects
    REQUIRE(p.end_reason() == EndReason::Stopped);
}

TEST_CASE("Seeking fires nothing; passed mandatory events run at the end", "[sequencer][player]") {
    SequencePlayer p;
    p.start(make());
    p.seek(2.5);
    std::vector<u32> fired;
    add(fired, p.tick(1.0));
    REQUIRE(fired == std::vector<u32>{3}); // door
    p.seek(0.5);
    add(fired, p.tick(3.0)); // flag, spark; door is done already
    REQUIRE(fired == std::vector<u32>{3, 1, 2});
    add(fired, p.tick(1.0));
    REQUIRE(fired == std::vector<u32>{3, 1, 2, 4});

    p.start(make(), 3.5);
    Step s = p.tick(1.0);
    REQUIRE(s.fired.size() == 3); // last by playback, then flag and door by finish
    REQUIRE((s.fired[0].index == 4 && !s.fired[0].fast_forward));
    REQUIRE((s.fired[1].index == 1 && s.fired[1].fast_forward && s.fired[2].index == 3));
}

TEST_CASE("Any mix of play, pause, seek and skip runs each mandatory event exactly once", "[sequencer][player]") {
    std::mt19937 rng(11);
    std::uniform_real_distribution<f64> time(0.0, 4.0);
    for (int run = 0; run < 2000; ++run) {
        SequencePlayer p;
        p.start(make(), rng() % 2u == 0u ? 0.0 : time(rng), rng() % 4u == 0u);
        std::map<u32, int> n;
        for (int i = 0; p.active(); ++i) {
            Step s;
            switch (i > 40 ? 5u : rng() % 6u) {
            case 0: p.seek(time(rng)); break;
            case 1: p.pause(); break;
            case 2: p.resume(); break;
            case 5: s = rng() % 8u == 0u || i > 40 ? p.skip() : Step{}; break;
            default: s = p.tick(time(rng) * 0.2); break;
            }
            for (const FiredEvent& e : s.fired) ++n[e.index];
        }
        REQUIRE((n[1] == 1 && n[3] == 1 && n[4] == 1));
    }
}

TEST_CASE("Played time does not drift from the time typed into a seek", "[sequencer][player]") {
    SequencePlayer p;
    p.start(make());
    for (int i = 1; i < 240; ++i) {
        (void)p.tick(step_seconds(1.0f / 60.0f));
        REQUIRE(p.time() == quantize_time(p.sequence(), i / 60.0));
    }
}

TEST_CASE("Hot reload keeps the time and the events that already ran", "[sequencer][player]") {
    SequencePlayer p;
    p.start(make());
    (void)p.tick(1.5);
    Sequence edited = make();
    edited.duration_s = 6.0f;
    edited.events.insert(edited.events.begin(), EventCue{.name = "new", .t = 0.5f, .steps = {{.tool = "x"}}});
    p.replace(edited);
    REQUIRE(p.time() == 1.5);
    REQUIRE((p.event_done(2) && !p.event_done(0)));
    REQUIRE(p.skip().fired.size() == 2);
}
