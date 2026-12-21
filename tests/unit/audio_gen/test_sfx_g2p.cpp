// Item 215 (Phase E5): procedural SFX recipes, the gated generation loop (fault injection) and the
// G2P rules on an inline misaki-format lexicon; end-to-end TTS only when the model is cached.

#include "yunreal/audio_gen/g2p.hpp"
#include "yunreal/audio_gen/generate.hpp"
#include "yunreal/audio_gen/model_cache.hpp"
#include "yunreal/audio_gen/sfx.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>

using namespace yr;
using namespace yr::audio_gen;

TEST_CASE("every SFX keyword renders a sound that passes the gate", "[audio_gen]") {
    std::set<std::string> recipes;
    for (const auto& k : sfx_keywords()) {
        if (!recipes.insert(k.recipe).second) continue;
        auto r = recipe_from_prompt(k.keyword, 3);
        REQUIRE(r);
        CHECK(recipe_is_tonal(*r) == k.tonal);
        auto gen = generate_sfx(*r, 3, {.use_cache = false});
        REQUIRE(gen);
        INFO(k.recipe << " failures: " << (gen->attempts.empty() ? std::string{} : gen->attempts.back().final_report.failures.empty() ? std::string{} : gen->attempts.back().final_report.failures[0]));
        CHECK(gen->pass);
        CHECK(gen->attempts.size() == 1);
        CHECK(gen->pcm.samples.size() > 1000);
    }
    CHECK(recipes.size() >= 14);
    CHECK_FALSE(recipe_from_prompt("a sound of nothing in particular", 1));
}

TEST_CASE("SFX are deterministic per seed and vary across seeds", "[audio_gen]") {
    auto a = recipe_from_prompt("retro laser zap", 7);
    auto b = recipe_from_prompt("retro laser zap", 7);
    auto c = recipe_from_prompt("retro laser zap", 8);
    REQUIRE((a && b && c));
    CHECK(a->bitcrush > 0.0f);
    auto pa = render_sfx(*a, 48000, 7), pb = render_sfx(*b, 48000, 7), pc = render_sfx(*c, 48000, 8);
    REQUIRE((pa && pb && pc));
    CHECK(pa->samples == pb->samples);
    CHECK(pa->samples != pc->samples);
}

TEST_CASE("gated generation retries injected faults within three attempts", "[audio_gen]") {
    auto r = recipe_from_prompt("coin pickup", 1);
    REQUIRE(r);
    for (const char* fault : {"silence", "clip", "over_level"}) {
        auto gen = generate_sfx(*r, 1, {.max_attempts = 3, .inject_faults = {fault, fault}});
        REQUIRE(gen);
        CHECK(gen->pass);
        REQUIRE(gen->attempts.size() == 3);
        CHECK_FALSE(gen->attempts[0].pass);
        CHECK_FALSE(gen->attempts[1].pass);
        CHECK(gen->attempts[2].pass);
        CHECK(gen->attempts[0].seed != gen->attempts[2].seed);
    }
    auto never = generate_sfx(*r, 1, {.max_attempts = 3, .inject_faults = {"clip", "clip", "clip"}});
    REQUIRE(never);
    CHECK_FALSE(never->pass);
}

namespace {

constexpr const char* kGold = R"({
 "hello": "həlˈO", "world": "wˈɜɹld", "the": "ðə", "cat": "kˈæt", "jump": "ʤˈʌmp", "want": "wˈɑnt",
 "bake": "bˈAk", "fly": "flˈI", "box": "bˈɑks", "one": "wˈʌn", "two": "tˈu", "three": "θɹˈi",
 "hundred": "hˈʌndɹᵻd", "twenty": "twˈɛnti", "first": "fˈɜɹst", "point": "pˈYnt", "five": "fˈIv",
 "to": "tˈu", "go": "ɡˈO", "apple": "ˈæpᵊl", "read": {"DEFAULT": "ɹˈid", "VBD": "ɹˈɛd"},
 "A": "ˈA", "B": "bˈi", "C": "sˈi", "nineteen": "nˌInˈtin", "eighty": "ˈAɾi", "four": "fˈɔɹ"
})";
constexpr const char* kSilver = R"({"robot": "ɹˈObˌɑt"})";

} // namespace

TEST_CASE("G2P lexicon lookup, stems, numbers and function words", "[audio_gen]") {
    auto g = EnglishG2p::from_json(kGold, kSilver);
    REQUIRE(g);
    auto r = (*g)->convert("Hello, world!");
    REQUIRE(r);
    CHECK(r->phonemes == "həlˈO, wˈɜɹld!");
    CHECK(r->gold == 2);

    auto stems = (*g)->convert("cats jumped wanted baking boxes robots");
    REQUIRE(stems);
    CHECK(stems->phonemes == "kˈæts ʤˈʌmpt wˈɑntᵻd bˈAkɪŋ bˈɑksᵻz ɹˈObˌɑts");

    auto func = (*g)->convert("the apple to go");
    REQUIRE(func);
    CHECK(func->phonemes == "ði ˈæpᵊl tə ɡˈO");

    auto num = (*g)->convert("123 1984 21st 3.5");
    REQUIRE(num);
    CHECK(num->words.size() == 12);
    CHECK(num->phonemes.find("nˌInˈtin ˈAɾi fˈɔɹ") != std::string::npos);

    auto acronym = (*g)->convert("ABC");
    REQUIRE(acronym);
    CHECK(acronym->phonemes == "ˌAbˌisˈi");

    auto heteronym = (*g)->convert("read");
    REQUIRE(heteronym);
    CHECK(heteronym->phonemes == "ɹˈid");

    auto unknown = (*g)->convert("hello zxqv world");
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().message.find("zxqv") != std::string::npos);
    auto spelled = (*g)->convert("hello zxqv", {.spell_unknown = true});
    REQUIRE(spelled);
    CHECK(spelled->unknown == std::vector<std::string>{"zxqv"});

    auto korean = (*g)->convert(reinterpret_cast<const char*>(u8"안녕하세요"));
    REQUIRE_FALSE(korean);
    CHECK(korean.error().code == ErrorCode::UnsupportedFeature);
    CHECK(spell_number("1,000,000") == "one million");
    CHECK(spell_number("2nd") == "second");
    CHECK(spell_number("2007") == "two thousand seven");
    CHECK(spell_number("abc").empty());
}

TEST_CASE("Kokoro TTS end to end when the model is cached", "[audio_gen][tts]") {
    const ModelSpec spec = kokoro_model_spec({"af_heart"});
    if (!model_present(spec) || !ensure_onnxruntime().loaded) {
        SKIP("Kokoro files not in the model cache or ONNX Runtime not deployed (tests never download).");
    }
    auto dir = ensure_model(spec, false);
    REQUIRE(dir);
    auto tts = KokoroTts::create({.model_dir = *dir, .threads = 2});
    REQUIRE(tts);
    auto out = (*tts)->synthesize({.text = "The quick brown fox jumps over the lazy dog."});
    REQUIRE(out);
    CHECK(out->pcm.sample_rate == 24000);
    CHECK(out->audio_s > 1.0);
    CHECK(out->dropped_symbols == 0);
    audio::PcmSnapshot fin = out->pcm;
    finish_pcm(fin);
    CHECK(verify_pcm(fin).pass);
}
