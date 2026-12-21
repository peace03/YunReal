// Item 219 (Phase F1): procedural SFX v2 - embedded JSON presets, every v2 recipe through the WAV
// gate on the first attempt, determinism, modal physics (size / mass / speed / impulse trends, bar
// mode ratios, loss-factor decay), the "modal:" clip grammar and the Analysis-by-Synthesis fit.

#include "yunreal/audio_gen/generate.hpp"
#include "yunreal/audio_gen/sfx_v2.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>

using namespace yr;
using namespace yr::audio_gen;

TEST_CASE("v2 presets are embedded and cover every v1 recipe", "[audio_gen][sfx_v2]") {
    std::set<std::string> mats;
    for (const auto& m : modal_materials()) mats.insert(m.name);
    for (const char* need : {"metal", "glass", "stone", "wood", "concrete", "casing"}) CHECK(mats.contains(need));
    std::set<std::string> v2;
    for (const auto& p : sfx_v2_presets()) {
        v2.insert(p.name);
        CHECK_FALSE(p.keywords.empty());
        CHECK_FALSE(p.layers.empty());
    }
    for (const auto& k : sfx_keywords()) CHECK(v2.contains(k.recipe));
    for (const char* need : {"door_creak", "glass_break", "casing_drop", "hydraulic_door"}) CHECK(v2.contains(need));
    CHECK(v2.size() >= 22);
}

TEST_CASE("every v2 recipe passes the WAV gate on the first attempt", "[audio_gen][sfx_v2]") {
    for (const auto& preset : sfx_v2_presets()) {
        for (u64 seed : {1ull, 2ull, 3ull}) {
            auto p = sfx_v2_from_prompt(preset.keywords.front(), seed);
            REQUIRE(p);
            CHECK(p->name == preset.name);
            auto gen = generate_sfx_v2(*p, seed, {.max_attempts = 1, .use_cache = false});
            REQUIRE(gen);
            const auto& att = gen->attempts.back();
            std::string why;
            for (const auto& f : att.raw.failures) why += "raw:" + f + " ";
            for (const auto& f : att.final_report.failures) why += f + " ";
            INFO(preset.name << " seed " << seed << ": " << why << " flatness " << att.final_report.spectral_flatness);
            CHECK(gen->pass);
            CHECK(gen->pcm.samples.size() > 1000);
        }
    }
}

TEST_CASE("v2 renders are deterministic per seed and vary across seeds", "[audio_gen][sfx_v2]") {
    for (const char* prompt : {"explosion", "glass break", "rusty door creak", "steam"}) {
        auto a = sfx_v2_from_prompt(prompt, 5), b = sfx_v2_from_prompt(prompt, 5), c = sfx_v2_from_prompt(prompt, 6);
        REQUIRE((a && b && c));
        auto pa = render_sfx_v2(*a, 48000, 5), pb = render_sfx_v2(*b, 48000, 5), pc = render_sfx_v2(*c, 48000, 6);
        REQUIRE((pa && pb && pc));
        CHECK(pa->samples == pb->samples);
        CHECK(pa->samples != pc->samples);
    }
    CHECK_FALSE(sfx_v2_from_prompt("a sound of nothing in particular", 1));
    auto metal = sfx_v2_from_prompt("wood impact", 0);
    REQUIRE(metal);
    CHECK(metal->name == "impact");
    CHECK(metal->layers.front().material == "wood"); // material word overrides the modal layer
}

TEST_CASE("modal banks follow the physical trends", "[audio_gen][sfx_v2]") {
    const f32 fs = 48000.0f;
    auto base = build_modal_bank({.material = "metal", .impulse = 5.0f, .speed = 2.0f, .size = 0.4f, .seed = 1}, fs);
    auto small = build_modal_bank({.material = "metal", .impulse = 5.0f, .speed = 2.0f, .size = 0.2f, .seed = 1}, fs);
    REQUIRE((base && small));
    // f ~ 1 / size (plate family with exponent 1): half the size -> twice the lowest mode.
    CHECK(*std::ranges::min_element(small->hz) == Catch::Approx(2.0f * *std::ranges::min_element(base->hz)).epsilon(0.05));
    // Heavier body -> longer Hertz contact; faster approach -> shorter.
    auto heavy = build_modal_bank({.material = "metal", .mass = 20.0f, .seed = 1}, fs);
    auto light = build_modal_bank({.material = "metal", .mass = 0.5f, .seed = 1}, fs);
    auto fast = build_modal_bank({.material = "metal", .speed = 10.0f, .mass = 2.0f, .seed = 1}, fs);
    auto slow = build_modal_bank({.material = "metal", .speed = 0.5f, .mass = 2.0f, .seed = 1}, fs);
    REQUIRE((heavy && light && fast && slow));
    CHECK(heavy->contact_s > light->contact_s);
    CHECK(fast->contact_s < slow->contact_s);
    CHECK(*std::ranges::min_element(heavy->hz) < *std::ranges::min_element(light->hz));
    // Impulse sets the strength continuously (log scale).
    auto soft = build_modal_bank({.material = "wood", .impulse = 1.0f}, fs);
    auto hard = build_modal_bank({.material = "wood", .impulse = 40.0f}, fs);
    REQUIRE((soft && hard));
    CHECK(soft->strength < hard->strength);
    // Loss factor: wood rings far shorter than metal; decay grows with frequency.
    auto wood = build_modal_bank({.material = "wood", .size = 0.4f}, fs);
    REQUIRE(wood);
    CHECK(wood->seconds < base->seconds);
    const auto hi = std::ranges::max_element(base->hz) - base->hz.begin(), lo = std::ranges::min_element(base->hz) - base->hz.begin();
    CHECK(base->decay[static_cast<usize>(hi)] > base->decay[static_cast<usize>(lo)]);
    // Mode count clamps to 8 .. 128.
    auto many = build_modal_bank({.material = "metal", .modes = 500}, fs);
    REQUIRE(many);
    CHECK(many->hz.size() <= 128);
    CHECK_FALSE(build_modal_bank({.material = "cheese"}, fs));
}

TEST_CASE("bar material keeps the Euler-Bernoulli mode ratios", "[audio_gen][sfx_v2]") {
    const ModalMaterial* bar = find_modal_material("bell_bar");
    REQUIRE(bar != nullptr);
    const ModalMaterial original = *bar;
    ModalMaterial formula = original;
    formula.table.clear();
    formula.freq_jitter = 0.0f;
    REQUIRE(load_sfx_v2_preset_json(modal_material_to_json(formula)));
    auto b = build_modal_bank({.material = "bell_bar", .size = original.ref_size_m, .modes = 8}, 48000.0f);
    REQUIRE(b);
    std::vector<f32> hz = b->hz;
    std::ranges::sort(hz);
    REQUIRE(hz.size() >= 3);
    CHECK(hz[1] / hz[0] == Catch::Approx(2.7565f).epsilon(0.01));
    CHECK(hz[2] / hz[0] == Catch::Approx(5.4039f).epsilon(0.01));
    REQUIRE(load_sfx_v2_preset_json(modal_material_to_json(original))); // restore
}

TEST_CASE("modal clip grammar", "[audio_gen][sfx_v2]") {
    auto c = parse_modal_clip("modal:glass?impulse=12.5&speed=3&mass=0.4&size=0.2&seed=9&modes=32");
    REQUIRE(c);
    CHECK(c->material == "glass");
    CHECK(c->impulse == Catch::Approx(12.5f));
    CHECK(c->mass == Catch::Approx(0.4f));
    CHECK(c->modes == 32);
    CHECK(c->seed == 9);
    CHECK_FALSE(parse_modal_clip("modal:cheese"));
    CHECK_FALSE(parse_modal_clip("modal:metal?bogus=1"));
    CHECK_FALSE(parse_modal_clip("modal:metal?impulse=abc"));
    auto pcm = render_modal_impact(*c);
    REQUIRE(pcm);
    audio::PcmSnapshot fin = *pcm;
    finish_pcm(fin);
    CHECK(verify_pcm(fin).pass);
}

TEST_CASE("streaming modal voice matches the one-shot render", "[audio_gen][sfx_v2]") {
    for (const char* mat : {"metal", "glass", "wood", "casing"}) {
        const ModalImpact im{.material = mat, .impulse = 9.0f, .speed = 2.5f, .seed = 4};
        auto whole = render_modal_impact(im);
        auto voice = ModalVoice::create(im);
        REQUIRE((whole && voice));
        CHECK((*voice)->total_frames() == whole->samples.size());
        std::vector<f32> streamed;
        std::vector<f32> buf(333); // odd block size: the voice re-blocks internally
        for (;;) {
            const u32 n = (*voice)->render(buf.data(), static_cast<u32>(buf.size()));
            streamed.insert(streamed.end(), buf.begin(), buf.begin() + n);
            if (n < buf.size()) break;
        }
        CHECK(streamed == whole->samples);
    }
}

TEST_CASE("Analysis-by-Synthesis recovers the reference modes", "[audio_gen][sfx_v2]") {
    const ModalMaterial original = *find_modal_material("metal");
    ModalMaterial m = original;
    m.table.clear();
    auto ref = render_modal_reference(m, 128, 48000, 1.5f);
    REQUIRE(ref);
    auto fit = fit_modal_material(m, *ref, 32);
    REQUIRE(fit);
    REQUIRE(fit->table.size() >= 16);
    // Each strong fitted mode decays like the loss-factor law it was rendered with.
    const auto modes = analyze_modes(*ref, 16);
    REQUIRE(modes.size() >= 8);
    for (const auto& fm : modes) {
        const f32 k = fm.hz / 1e4f;
        const f32 decay_formula = m.decay_floor + 3.14159265f * fm.hz * m.loss_factor + m.air_decay * k * k;
        INFO("mode " << fm.hz << " Hz decay " << fm.decay << " vs " << decay_formula);
        CHECK(fm.decay == Catch::Approx(decay_formula).epsilon(0.25));
    }
    // Round trip through JSON keeps the table; the fitted material renders.
    REQUIRE(load_sfx_v2_preset_json(modal_material_to_json(*fit)));
    CHECK(find_modal_material("metal")->table.size() == fit->table.size());
    auto again = build_modal_bank({.material = "metal", .modes = 24}, 48000.0f);
    REQUIRE(again);
    CHECK(again->hz.size() <= 24);
    REQUIRE(load_sfx_v2_preset_json(modal_material_to_json(original))); // restore
    CHECK_FALSE(load_sfx_v2_preset_json(R"({"name":"x","bogus_key":1})"));
    CHECK_FALSE(load_sfx_v2_preset_json("{not json"));
}
