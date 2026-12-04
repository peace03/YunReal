// SPIR-V disk cache of the Slang compiler: hit == fresh compile byte for byte, and every input change
// (include content, define, shadowing file, corrupt entry) falls back to a real compile.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/shader_compiler.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

using namespace yr;
namespace fs = std::filesystem;

namespace {

void write_text(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

struct Fixture {
    fs::path root = fs::temp_directory_path() /
                    ("yr_shader_cache_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path src = root / "shaders" / "main.slang";
    fs::path inc_dir = root / "inc";
    fs::path cache = root / "cache";

    Fixture() {
        write_text(src, "#include \"common.slang\"\n"
                        "#include \"sub/extra.slang\"\n"
                        "#ifndef SCALE\n#define SCALE 1.0\n#endif\n"
                        "RWStructuredBuffer<float> out_buf;\n"
                        "[shader(\"compute\")][numthreads(1, 1, 1)]\n"
                        "void cs_main(uint3 id : SV_DispatchThreadID) { out_buf[id.x] = kValue * SCALE * kExtra; }\n");
        write_text(inc_dir / "common.slang", "static const float kValue = 2.0;\n");
        write_text(inc_dir / "sub" / "extra.slang", "static const float kExtra = 1.0;\n");
        write_text(src.parent_path() / "sub" / "notes.txt", "unrelated\n"); // the sub-folder already exists
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    [[nodiscard]] asset::ShaderCompileDesc desc(std::vector<std::string> defines = {}) const {
        return {.source_path = src.string(), .entry_point = "cs_main", .include_dirs = {inc_dir.string()},
                .defines = std::move(defines)};
    }
    [[nodiscard]] asset::CompiledShader compile(const fs::path& cache_dir, std::vector<std::string> defines = {}) const {
        auto compiler = asset::create_slang_compiler(cache_dir);
        REQUIRE(compiler);
        auto r = (*compiler)->compile(desc(std::move(defines)));
        REQUIRE(r);
        REQUIRE_FALSE(r->bytecode.empty());
        return std::move(*r);
    }
    [[nodiscard]] std::vector<fs::path> entries() const {
        std::vector<fs::path> out;
        std::error_code ec;
        for (fs::directory_iterator it(cache, ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
        return out;
    }
};

} // namespace

TEST_CASE("Shader cache hit is byte-identical to a fresh compile", "[asset][slang][shader_cache]") {
    Fixture f;
    const auto fresh = f.compile({});
    CHECK_FALSE(fresh.from_cache);
    CHECK(f.entries().empty()); // empty cache dir = cache disabled

    const auto miss = f.compile(f.cache);
    CHECK_FALSE(miss.from_cache);
    REQUIRE(f.entries().size() == 1);

    auto compiler = asset::create_slang_compiler(f.cache);
    REQUIRE(compiler);
    auto one_shot = f.desc();
    one_shot.use_cache = false;
    auto uncached = (*compiler)->compile(one_shot);
    REQUIRE(uncached);
    CHECK_FALSE(uncached->from_cache);
    CHECK(f.entries().size() == 1);

    const auto hit = f.compile(f.cache);
    CHECK(hit.from_cache);
    CHECK(hit.bytecode == fresh.bytecode);
    CHECK(miss.bytecode == fresh.bytecode);
    REQUIRE(hit.bindings.size() == fresh.bindings.size());
    for (size_t i = 0; i < hit.bindings.size(); ++i) {
        CHECK(hit.bindings[i].name == fresh.bindings[i].name);
        CHECK(hit.bindings[i].binding == fresh.bindings[i].binding);
        CHECK(hit.bindings[i].kind == fresh.bindings[i].kind);
    }
}

TEST_CASE("Shader cache is invalidated by include edits, defines and shadowing files", "[asset][slang][shader_cache]") {
    Fixture f;
    const auto before = f.compile(f.cache);
    REQUIRE(f.compile(f.cache).from_cache);

    SECTION("edited #include content") {
        write_text(f.inc_dir / "common.slang", "static const float kValue = 3.0;\n");
        const auto after = f.compile(f.cache);
        CHECK_FALSE(after.from_cache);
        CHECK(after.bytecode != before.bytecode);
        CHECK(after.bytecode == f.compile({}).bytecode);
        CHECK(f.compile(f.cache).from_cache);
        CHECK(f.entries().size() == 1); // same key: the entry is overwritten, not duplicated
    }
    SECTION("edited source") {
        std::ofstream(f.src, std::ios::app) << "// touched\n";
        CHECK_FALSE(f.compile(f.cache).from_cache);
    }
    SECTION("different define") {
        const auto scaled = f.compile(f.cache, {"SCALE=4.0"});
        CHECK_FALSE(scaled.from_cache);
        CHECK(scaled.bytecode == f.compile({}, {"SCALE=4.0"}).bytecode);
        CHECK(f.compile(f.cache).from_cache); // the original entry is still valid
    }
    SECTION("include overwritten with its old timestamp kept") {
        const auto inc = f.inc_dir / "common.slang";
        const auto old_time = fs::last_write_time(inc);
        write_text(inc, "static const float kValue = 3.0;\n");
        fs::last_write_time(inc, old_time);
        const auto after = f.compile(f.cache);
        CHECK_FALSE(after.from_cache);
        CHECK(after.bytecode == f.compile({}).bytecode);
    }
    SECTION("new file in an existing sub-folder that would shadow a sub-folder include") {
        write_text(f.src.parent_path() / "sub" / "extra.slang", "static const float kExtra = 7.0;\n");
        const auto shadowed = f.compile(f.cache);
        CHECK_FALSE(shadowed.from_cache);
        CHECK(shadowed.bytecode != before.bytecode);
        CHECK(shadowed.bytecode == f.compile({}).bytecode);
    }
    SECTION("new file that would shadow the include") {
        write_text(f.src.parent_path() / "common.slang", "static const float kValue = 5.0;\n");
        const auto shadowed = f.compile(f.cache);
        CHECK_FALSE(shadowed.from_cache);
        CHECK(shadowed.bytecode == f.compile({}).bytecode);
    }
}

TEST_CASE("Shader cache never pairs bytes changed during a compile with that compile's SPIR-V",
          "[asset][slang][shader_cache]") {
    Fixture f;
    const auto inc = f.inc_dir / "common.slang";
    const auto old_bytes = f.compile({}).bytecode;

    // Slang has already read the include; it is then replaced (timestamp kept, as a copy tool does)
    // before the entry is written.
    asset::detail::set_shader_cache_test_hook([&] {
        const auto old_time = fs::last_write_time(inc);
        write_text(inc, "static const float kValue = 3.0;\n");
        fs::last_write_time(inc, old_time);
    });
    const auto during = f.compile(f.cache);
    asset::detail::set_shader_cache_test_hook({});
    CHECK(during.bytecode == old_bytes);

    const auto next = f.compile(f.cache);
    CHECK_FALSE(next.from_cache);
    CHECK(next.bytecode != old_bytes);
    CHECK(next.bytecode == f.compile({}).bytecode);
    CHECK(f.compile(f.cache).from_cache);
}

TEST_CASE("A read error is not recorded as an absent include", "[asset][slang][shader_cache]") {
    Fixture f;
    // An include candidate searched before inc/ exists but cannot be read (held with no sharing, as
    // another process or a virus scanner can). Slang falls back to inc/common.slang; caching that
    // as "candidate absent" would keep serving it once the candidate becomes readable.
    const auto candidate = f.src.parent_path() / "common.slang";
    write_text(candidate, "static const float kValue = 5.0;\n");
    int fd = -1;
    REQUIRE(_wsopen_s(&fd, candidate.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYRW, _S_IREAD) == 0);

    SECTION("compile: not stored") {
        const auto locked = f.compile(f.cache); // the compile result itself is still returned
        CHECK_FALSE(locked.from_cache);
        CHECK(f.entries().empty());
        _close(fd);
        const auto readable = f.compile(f.cache);
        CHECK_FALSE(readable.from_cache);
        CHECK(readable.bytecode != locked.bytecode);
        CHECK(readable.bytecode == f.compile({}).bytecode);
    }
    SECTION("lookup: an entry recorded the candidate as absent, which can no longer be confirmed") {
        _close(fd);
        fs::remove(candidate);
        const auto before = f.compile(f.cache);
        REQUIRE(f.compile(f.cache).from_cache);
        write_text(candidate, "static const float kValue = 5.0;\n");
        REQUIRE(_wsopen_s(&fd, candidate.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYRW, _S_IREAD) == 0);
        CHECK_FALSE(f.compile(f.cache).from_cache);
        _close(fd);
        const auto after = f.compile(f.cache);
        CHECK_FALSE(after.from_cache);
        CHECK(after.bytecode != before.bytecode);
    }
}

TEST_CASE("Corrupt or truncated shader cache entries are recompiled and rewritten", "[asset][slang][shader_cache]") {
    Fixture f;
    const auto fresh = f.compile(f.cache);
    const auto files = f.entries();
    REQUIRE(files.size() == 1);
    const auto size = fs::file_size(files[0]);

    SECTION("truncated") { fs::resize_file(files[0], size / 2); }
    SECTION("flipped byte") {
        std::fstream io(files[0], std::ios::binary | std::ios::in | std::ios::out);
        io.seekp(static_cast<std::streamoff>(size / 2));
        io.put('\x5A');
    }
    SECTION("empty") { fs::resize_file(files[0], 0); }

    const auto again = f.compile(f.cache);
    CHECK_FALSE(again.from_cache);
    CHECK(again.bytecode == fresh.bytecode);
    CHECK(fs::file_size(files[0]) == size); // rewritten atomically
    CHECK(f.entries().size() == 1);         // no temp files left behind
    CHECK(f.compile(f.cache).from_cache);
}

TEST_CASE("YR_SHADER_CACHE_DIR overrides or disables the default shader cache", "[asset][slang][shader_cache]") {
    char* old = nullptr;
    size_t len = 0;
    const bool had = _dupenv_s(&old, &len, "YR_SHADER_CACHE_DIR") == 0 && old;
    const std::string saved = had ? old : "";
    free(old);

    REQUIRE(_putenv_s("YR_SHADER_CACHE_DIR", "off") == 0);
    CHECK(asset::default_shader_cache_dir().empty());
    REQUIRE(_putenv_s("YR_SHADER_CACHE_DIR", "C:\\yr_cache_probe") == 0);
    CHECK(asset::default_shader_cache_dir() == fs::path("C:\\yr_cache_probe"));

    REQUIRE(_putenv_s("YR_SHADER_CACHE_DIR", saved.c_str()) == 0); // "" removes it
}
