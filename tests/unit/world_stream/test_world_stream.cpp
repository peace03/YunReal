#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/world_stream/deferred_destroy.hpp"
#include "yunreal/world_stream/entity_guid.hpp"
#include "yunreal/world_stream/persistent_world.hpp"
#include "yunreal/world_stream/transition.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <vector>

using namespace yr;
using namespace yr::world_stream;

namespace {

constexpr f32 kDt = 0.1f;

std::vector<TransitionEventKind> kinds(const TransitionTracker& t, u64 after = 0) {
    std::vector<TransitionEventKind> out;
    for (const auto& e : t.events_after(after)) out.push_back(e.kind);
    return out;
}

} // namespace

TEST_CASE("Entity GUIDs are deterministic and separate level from entity", "[world_stream]") {
    const EntityGuid a = make_entity_guid("station/deck_a", "door");
    CHECK(a == make_entity_guid("station/deck_a", "door"));
    CHECK(a != make_entity_guid("station/deck_b", "door"));
    CHECK(make_entity_guid("ab", "c") != make_entity_guid("a", "bc"));
    // Pinned: save files store GUIDs, so the derivation must never change silently.
    CHECK(to_string(a).size() == 32);
    const auto back = parse_entity_guid(to_string(a));
    REQUIRE(back);
    CHECK(*back == a);
    CHECK_FALSE(parse_entity_guid("xyz"));
    CHECK_FALSE(parse_entity_guid(std::string(32, '0')));
    CHECK_FALSE(parse_entity_guid(std::string(31, 'a') + "g"));
}

TEST_CASE("Level handles go stale at the swap and GUIDs resolve again on return", "[world_stream]") {
    LevelRegistry reg;
    const std::vector<std::pair<std::string, u64>> deck_a{{"door", 500}, {"lamp", 501}};
    const std::vector<std::pair<std::string, u64>> deck_b{{"door", 500}};
    REQUIRE(reg.reset("a", deck_a));
    const EntityGuid door_a = make_entity_guid("a", "door");
    const LevelEntityHandle old = reg.find(door_a);
    REQUIRE(old.is_valid());
    CHECK(reg.resolve(old) == 500u);

    REQUIRE(reg.reset("b", deck_b));
    CHECK_FALSE(reg.resolve(old)); // same slot and same reused ECS id, still refused
    CHECK(reg.entity_id(old) == nullptr);
    CHECK_FALSE(reg.find(door_a).is_valid());

    const std::vector<std::pair<std::string, u64>> deck_a2{{"lamp", 900}, {"door", 901}};
    REQUIRE(reg.reset("a", deck_a2));
    CHECK_FALSE(reg.resolve(old));
    CHECK(reg.resolve(reg.find(door_a)) == 901u);
    CHECK_FALSE(reg.resolve(LevelEntityHandle{}));

    const std::vector<std::pair<std::string, u64>> dup{{"x", 1}, {"x", 2}};
    CHECK_FALSE(reg.reset("c", dup));
    CHECK(reg.level_id() == "a");
}

TEST_CASE("Persistent world validates, round-trips and rejects bad documents", "[world_stream]") {
    PersistentWorld w;
    REQUIRE(w.set_progress("quest.power", 1.0));
    REQUIRE(w.add_item("keycard", 2));
    CHECK_FALSE(w.add_item("keycard", -3));
    CHECK(w.item_count("keycard") == 2);
    CHECK_FALSE(w.add_item("keycard", (std::numeric_limits<i64>::max)()));
    CHECK_FALSE(w.add_item("keycard", (std::numeric_limits<i64>::min)()));
    REQUIRE(w.set_volume("master", 3.0f));
    CHECK(w.state().mixer.at("master") == 1.0f);
    CHECK_FALSE(w.set_volume("master", std::numeric_limits<f32>::quiet_NaN()));
    CHECK_FALSE(w.set_progress("", 1.0));
    REQUIRE(w.set_setting("language", "ko"));
    const auto guid = w.set_ref("quest.target", "station/deck_a", "door");
    REQUIRE(guid);

    const auto json = w.to_json();
    REQUIRE(json);
    PersistentWorld copy;
    REQUIRE(copy.from_json(*json));
    CHECK(copy.progress("quest.power") == 1.0);
    CHECK(copy.item_count("keycard") == 2);
    CHECK(copy.ref("quest.target") == *guid);
    CHECK_FALSE(copy.ref("missing"));

    const u64 rev = copy.revision();
    CHECK_FALSE(copy.from_json("{\"version\":1,"));
    CHECK_FALSE(copy.from_json("{\"version\":9}"));
    CHECK_FALSE(copy.from_json(R"({"version":1,"refs":{"q":{"level":"a","entity":"b","guid":"zz"}}})"));
    CHECK(copy.revision() == rev);
    CHECK(copy.item_count("keycard") == 2);

    REQUIRE(w.add_item("keycard", -2));
    CHECK(w.state().inventory.empty());
}

TEST_CASE("A fade transition covers before it swaps and reveals after it settles", "[world_stream]") {
    TransitionTracker t;
    REQUIRE(t.begin({.scene_path = "b.yun.scene.json", .fade_s = 0.2f, .min_warm_frames = 2}, "a"));
    CHECK_FALSE(t.begin({.scene_path = "c"}, "a")); // one at a time

    CHECK(t.update(kDt, {.units_done = 1, .units_total = 4}) == TransitionPhase::Loading);
    CHECK(t.status().cover == Catch::Approx(0.5f));
    const f32 p1 = t.status().progress;
    CHECK(p1 > 0.0f);
    (void)t.update(kDt, {.units_done = 0, .units_total = 8}); // more work discovered
    CHECK(t.status().progress == p1);                          // the bar never goes back
    CHECK_FALSE(t.status().gameplay_blocked);

    CHECK(t.update(kDt, {.loaded = true}) == TransitionPhase::Covering);
    CHECK(t.status().cover == 1.0f);
    CHECK(t.status().gameplay_blocked);
    CHECK(t.update(kDt, {.loaded = true}) == TransitionPhase::Swapping);
    CHECK(t.update(kDt, {}) == TransitionPhase::Swapping);
    CHECK_FALSE(t.cancel()); // too late
    CHECK(t.update(kDt, {.swapped = true}) == TransitionPhase::Warming);
    CHECK(t.update(kDt, {.frame_settled = true}) == TransitionPhase::Warming); // min_warm_frames
    CHECK(t.update(kDt, {.frame_settled = false}) == TransitionPhase::Warming);
    CHECK(t.status().cover == 1.0f);
    CHECK(t.update(kDt, {.frame_settled = true}) == TransitionPhase::Revealing);
    CHECK_FALSE(t.status().gameplay_blocked);
    CHECK(t.update(kDt, {}) == TransitionPhase::Revealing);
    CHECK(t.update(kDt, {}) == TransitionPhase::Completed);
    CHECK(t.status().progress == 1.0f);
    CHECK(t.status().cover == 0.0f);
    CHECK_FALSE(t.status().active);

    using K = TransitionEventKind;
    CHECK(kinds(t) == std::vector<K>{K::Started, K::Covered, K::Swapped, K::Completed});
    CHECK(kinds(t, 3) == std::vector<K>{K::Completed});
    CHECK(kinds(t).size() == 4); // reading does not consume: other listeners see them too
    CHECK(t.begin({.scene_path = "a"}, "b"));
}

TEST_CASE("cover_after_load keeps the old level visible until everything is resident", "[world_stream]") {
    TransitionTracker t;
    REQUIRE(t.begin({.scene_path = "b", .fade_s = 0.1f, .cover_after_load = true}, "a"));
    for (int i = 0; i < 5; ++i) (void)t.update(kDt, {});
    CHECK(t.status().cover == 0.0f);
    CHECK(t.update(kDt, {.loaded = true}) == TransitionPhase::Covering);
    CHECK(t.update(kDt, {}) == TransitionPhase::Covering); // cover reaches 1 on this frame...
    CHECK(t.status().cover == 1.0f);
    CHECK(t.update(kDt, {}) == TransitionPhase::Swapping); // ...and it was shown before the swap
}

TEST_CASE("A door transition waits for the leaves and fails when they never shut", "[world_stream]") {
    TransitionTracker t;
    CHECK_FALSE(t.begin({.scene_path = "b", .cover = CoverMode::Door}, "a")); // no door id
    const TransitionDesc desc{.scene_path = "b", .cover = CoverMode::Door, .door = "airlock", .door_timeout_s = 0.35f};
    REQUIRE(t.begin(desc, "a"));
    CHECK(t.update(kDt, {.loaded = true}) == TransitionPhase::Covering);
    CHECK(t.update(kDt, {}) == TransitionPhase::Covering);
    CHECK(t.status().cover == 0.0f);
    CHECK(t.update(kDt, {.door_shut = true}) == TransitionPhase::Swapping);
    t.fail("activation");
    CHECK(t.status().phase == TransitionPhase::Failed);

    REQUIRE(t.begin(desc, "a"));
    CHECK(t.status().error.empty());
    (void)t.update(kDt, {.loaded = true});
    for (int i = 0; i < 5; ++i) (void)t.update(kDt, {});
    CHECK(t.status().phase == TransitionPhase::Failed);
    CHECK(kinds(t).back() == TransitionEventKind::Failed);
    CHECK(t.events_after(0).back().error.find("airlock") != std::string::npos);
}

TEST_CASE("Transitions cancel before the swap, cap the warm-up and reject bad numbers", "[world_stream]") {
    TransitionTracker t;
    CHECK_FALSE(t.begin({}, "a"));
    CHECK_FALSE(t.begin({.scene_path = "b", .fade_s = -1.0f}, "a"));
    CHECK_FALSE(t.begin({.scene_path = "b", .upload_budget_ms = std::numeric_limits<f32>::infinity()}, "a"));
    REQUIRE(t.begin({.scene_path = "b"}, "a"));
    (void)t.update(kDt, {});
    CHECK(t.cancel());
    CHECK(t.status().cover == 0.0f);
    CHECK(kinds(t).back() == TransitionEventKind::Cancelled);

    REQUIRE(t.begin({.scene_path = "b", .cover = CoverMode::None, .min_warm_frames = 1, .max_warm_frames = 3}, "a"));
    CHECK(t.update(kDt, {.loaded = true}) == TransitionPhase::Covering);
    CHECK(t.update(kDt, {}) == TransitionPhase::Swapping);
    CHECK(t.update(kDt, {.swapped = true}) == TransitionPhase::Warming);
    (void)t.update(kDt, {});
    (void)t.update(kDt, {});
    CHECK(t.update(kDt, {}) == TransitionPhase::Revealing); // never settled: max_warm_frames
}

TEST_CASE("Deferred destruction follows the timeline semaphore and never waits", "[world_stream][device]") {
    rhi::RhiDeviceDesc desc{};
    desc.headless = true;
    auto device = rhi::create_rhi_device(desc);
    if (!device) {
        SKIP("No Vulkan device: " + device.error().message);
    }
    rhi::IRhiDevice& dev = **device;
    const u32 buffers0 = dev.resource_stats().buffers;
    const u32 textures0 = dev.resource_stats().textures;

    DeferredDestroyQueue q;
    q.retire(rhi::BufferHandle{}, 1); // ignored
    CHECK(q.stats().retired == 0);
    for (int i = 0; i < 4; ++i) {
        auto b = dev.create_buffer({.size_bytes = 256, .debug_name = "retired"});
        REQUIRE(b);
        q.retire(*b, 0);
    }
    auto tex = dev.create_texture({.width = 4, .height = 4, .format = rhi::Format::RGBA8_UNORM, .debug_name = "retired"});
    REQUIRE(tex);
    // A value no submission has reached yet: everything queued behind it must stay alive.
    const u64 future = dev.last_submission_id() + 1;
    q.retire(*tex, future);
    CHECK(q.collect(dev, 3) == 3); // bounded per call
    CHECK(q.collect(dev) == 1);
    CHECK(q.collect(dev) == 0);
    CHECK(q.stats().pending == 1);
    CHECK(q.stats().oldest_timeline_value == future);
    CHECK(dev.resource_stats().textures == textures0 + 1);

    auto cmd = dev.create_command_list();
    REQUIRE(cmd);
    (*cmd)->begin();
    (*cmd)->end();
    REQUIRE(dev.submit(**cmd)); // waits: the counter reached `future`
    CHECK(dev.timeline_completed_value() >= future);
    CHECK(q.collect(dev) == 1);
    CHECK(dev.resource_stats().buffers == buffers0);
    CHECK(dev.resource_stats().textures == textures0);
    CHECK(q.stats().retired == q.stats().destroyed);
    CHECK(dev.validation_error_count() == 0);
}
