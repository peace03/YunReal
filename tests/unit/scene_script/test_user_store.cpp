#include <catch2/catch_test_macros.hpp>

#include "yunreal/platform/user_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <vector>
#include <string>

namespace fs = std::filesystem;
using yr::platform::UserStore;

namespace {

/// Temp dir + YR_USER_DATA_DIR pointing at it (restored on exit; children inherit it).
struct UserDataDir {
    fs::path dir;
    UserDataDir() {
        dir = fs::temp_directory_path() /
              ("yr_user_store_" + std::to_string(GetCurrentProcessId()) + "_" +
               std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        SetEnvironmentVariableW(L"YR_USER_DATA_DIR", dir.c_str());
    }
    ~UserDataDir() {
        SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    UserDataDir(const UserDataDir&) = delete;
    UserDataDir& operator=(const UserDataDir&) = delete;
};

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void spit(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

UserStore open_store(std::string_view name = "TestGame") {
    auto store = UserStore::open(name);
    REQUIRE(store.has_value());
    return std::move(*store);
}

std::string big_payload(char fill) {
    return "{\"fill\":\"" + std::string(256 * 1024, fill) + "\"}";
}

} // namespace

TEST_CASE("UserStore: CRC32 known vector", "[user_store]") {
    CHECK(yr::platform::crc32("123456789") == 0xCBF43926u);
}

TEST_CASE("UserStore S4: names are a trust boundary", "[user_store]") {
    using yr::platform::is_safe_user_name;
    CHECK(is_safe_user_name("slot_1-A"));
    CHECK(is_safe_user_name("COM10"));
    CHECK(is_safe_user_name(std::string(64, 'a')));
    CHECK_FALSE(is_safe_user_name(""));
    CHECK_FALSE(is_safe_user_name(std::string(65, 'a')));
    CHECK_FALSE(is_safe_user_name(".."));
    CHECK_FALSE(is_safe_user_name("a/b"));
    CHECK_FALSE(is_safe_user_name("a\\b"));
    CHECK_FALSE(is_safe_user_name("a.b"));
    CHECK_FALSE(is_safe_user_name("c:"));
    for (const char* reserved : {"CON", "prn", "Aux", "nul", "COM1", "com9", "LPT1", "lpt9"}) {
        INFO(reserved);
        CHECK_FALSE(is_safe_user_name(reserved));
    }
    UserDataDir env;
    CHECK_FALSE(UserStore::open("..").has_value());
    CHECK_FALSE(UserStore::open("NUL").has_value());
    UserStore store = open_store();
    CHECK_FALSE(store.write_save("../evil", 1, "{}").has_value());
    CHECK_FALSE(store.write_save("CON", 1, "{}").has_value());
    CHECK_FALSE(store.read_save("", 1).has_value());
    CHECK(store.root() == env.dir / "TestGame");
}

TEST_CASE("UserStore: save round trip and payload validation", "[user_store]") {
    UserDataDir env;
    UserStore store = open_store();
    CHECK(store.read_save("slot1", 1).error().code == yr::ErrorCode::NotFound);
    REQUIRE(store.write_save("slot1", 1, R"({"hp":3,"name":"\"x\""})").has_value());
    const auto data = store.read_save("slot1", 1);
    REQUIRE(data.has_value());
    CHECK(data->data_version == 1);
    CHECK(data->payload == R"({"hp":3,"name":"\"x\""})");
    CHECK(slurp(store.root() / "saves" / "slot1.sav.json").starts_with(R"({"format":"yunreal.save","envelope":1,)"));
    CHECK_FALSE(store.write_save("slot1", 1, "{not json").has_value());
    CHECK_FALSE(store.write_save("slot1", 1, std::string(yr::platform::kMaxSavePayloadBytes + 1, ' ')).has_value());
}

TEST_CASE("UserStore: concurrent writes in one process use distinct temp files", "[user_store]") {
    UserDataDir env;
    UserStore store = open_store();
    REQUIRE(store.write_save("c", 0, "0").has_value());
    std::vector<std::thread> writers;
    std::atomic<int> failures{0};
    for (int t = 0; t < 4; ++t) {
        writers.emplace_back([&store, &failures, t] {
            for (int i = 0; i < 10; ++i) {
                const auto r = store.write_save("c", static_cast<yr::u32>(t + 1), std::to_string(t * 100 + i));
                if (!r) ++failures;
            }
        });
    }
    for (auto& w : writers) w.join();
    CHECK(failures == 0);
    const auto data = store.read_save("c", 10);
    REQUIRE(data.has_value());
    CHECK(data->payload == std::to_string((data->data_version - 1) * 100 + 9)); // a whole, last write
    for (const auto& e : fs::directory_iterator(store.root() / "saves")) {
        CHECK_FALSE(e.path().filename().string().ends_with(".tmp"));
    }
}

TEST_CASE("UserStore S2: interrupted states recover", "[user_store]") {
    UserDataDir env;
    UserStore store = open_store();
    const fs::path main = store.root() / "saves" / "s.sav.json";
    REQUIRE(store.write_save("s", 1, R"({"v":1})").has_value());

    SECTION("truncated tmp left behind keeps the old value") {
        const std::string good = slurp(main);
        spit(fs::path(main.string() + ".999999.tmp"), good.substr(0, good.size() / 2));
        CHECK(store.read_save("s", 1)->payload == R"({"v":1})");
        REQUIRE(store.write_save("s", 1, R"({"v":2})").has_value()); // also sweeps stale tmp
        CHECK_FALSE(fs::exists(main.string() + ".999999.tmp"));
    }
    SECTION("truncated main with a valid backup reads the backup") {
        REQUIRE(store.write_save("s", 1, R"({"v":2})").has_value()); // .bak = v1
        const std::string text = slurp(main);
        spit(main, text.substr(0, text.size() - 5));
        CHECK(store.read_save("s", 1)->payload == R"({"v":1})");
        // A corrupt main must not replace the good backup on the next write.
        REQUIRE(store.write_save("s", 1, R"({"v":3})").has_value());
        CHECK(slurp(main.string() + ".bak").find(R"({\"v\":1})") != std::string::npos);
    }
    SECTION("both corrupt is an error and the original is preserved") {
        REQUIRE(store.write_save("s", 1, R"({"v":2})").has_value());
        spit(main, "garbage-main");
        spit(main.string() + ".bak", "garbage-bak");
        const auto r = store.read_save("s", 1);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == yr::ErrorCode::ParseError);
        CHECK(slurp(main) == "garbage-main");
        CHECK(slurp(main.string() + ".corrupt") == "garbage-main");
    }
}

TEST_CASE("UserStore S3: checksum rejects single-byte tampering", "[user_store]") {
    UserDataDir env;
    UserStore store = open_store();
    const fs::path main = store.root() / "saves" / "t.sav.json";
    REQUIRE(store.write_save("t", 3, R"({"gold":100})").has_value()); // no .bak yet
    const std::string good = slurp(main);

    SECTION("payload byte") {
        std::string bad = good;
        bad.replace(bad.find("100"), 3, "900");
        spit(main, bad);
    }
    SECTION("data_version byte") {
        std::string bad = good;
        bad.replace(bad.find("\"data_version\":3"), 16, "\"data_version\":2");
        spit(main, bad);
    }
    const auto r = store.read_save("t", 9);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == yr::ErrorCode::ParseError);
}

TEST_CASE("UserStore S5: data_version gating", "[user_store]") {
    UserDataDir env;
    UserStore store = open_store();
    const fs::path main = store.root() / "saves" / "v.sav.json";
    REQUIRE(store.write_save("v", 2, R"({"a":1})").has_value());
    const std::string before = slurp(main);

    const auto older = store.read_save("v", 3); // caller migrates 2 -> 3 once
    REQUIRE(older.has_value());
    CHECK(older->data_version == 2);

    const auto newer = store.read_save("v", 1);
    REQUIRE_FALSE(newer.has_value());
    CHECK(newer.error().code == yr::ErrorCode::SchemaValidationError);
    CHECK(slurp(main) == before);
}

TEST_CASE("UserStore: settings persist across reopen and survive corruption", "[user_store]") {
    UserDataDir env;
    {
        UserStore store = open_store();
        CHECK_FALSE(store.get_setting("input.invert_y").has_value());
        REQUIRE(store.set_setting("input.invert_y", "true").has_value());
        REQUIRE(store.set_setting("audio.master_volume", "0.5").has_value());
        REQUIRE(store.set_setting("input.bindings", R"({"movement":{"jump":["key:e"]}})").has_value());
        CHECK_FALSE(store.set_setting("bad", "{oops").has_value());
    }
    UserStore reopened = open_store();
    CHECK(reopened.get_setting("input.invert_y") == "true");
    CHECK(reopened.get_setting("audio.master_volume") == "0.5");
    CHECK(reopened.get_setting("input.bindings") == R"({"movement":{"jump":["key:e"]}})");
    CHECK(slurp(reopened.root() / "settings.json").find("\"version\": 1") != std::string::npos);

    spit(reopened.root() / "settings.json", "{broken");
    UserStore recovered = open_store(); // falls back to .bak (state before the last set)
    CHECK(recovered.get_setting("input.invert_y") == "true");
    CHECK(slurp(recovered.root() / "settings.json.corrupt") == "{broken");
}

// Child process body for S1: rewrites one slot with A/B forever until killed.
TEST_CASE("UserStore crash writer (child of S1)", "[.writer]") {
    if (GetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr, 0) == 0) SKIP("needs YR_USER_DATA_DIR");
    UserStore store = open_store("CrashGame");
    const std::string a = big_payload('A');
    const std::string b = big_payload('B');
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        REQUIRE(store.write_save("slot", 1, a).has_value());
        REQUIRE(store.write_save("slot", 2, b).has_value());
    }
}

TEST_CASE("UserStore S1: TerminateProcess during writes never corrupts the slot", "[user_store][slow]") {
    UserDataDir env;
    UserStore store = open_store("CrashGame");
    const std::string a = big_payload('A');
    const std::string b = big_payload('B');
    REQUIRE(store.write_save("slot", 1, a).has_value());

    wchar_t exe[MAX_PATH]{};
    REQUIRE(GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0);
    std::mt19937 rng(1234);
    std::uniform_int_distribution<int> delay_ms(0, 60);
    const fs::path slot_file = store.root() / "saves" / "slot.sav.json";
    int saw_a = 0;
    int saw_b = 0;
    for (int i = 0; i < 50; ++i) {
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" \"[writer]\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const auto before = fs::last_write_time(slot_file);
        REQUIRE(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                               nullptr, &si, &pi) != 0);
        // Kill only once the child is really writing (startup is slow under parallel ctest).
        const auto wait_until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (fs::last_write_time(slot_file) == before && std::chrono::steady_clock::now() < wait_until) {
            Sleep(1);
        }
        Sleep(static_cast<DWORD>(delay_ms(rng)));
        TerminateProcess(pi.hProcess, 7);
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        INFO("iteration " << i);
        const auto r = store.read_save("slot", 2);
        REQUIRE(r.has_value());
        if (r->data_version == 1) {
            REQUIRE(r->payload == a);
            ++saw_a;
        } else {
            REQUIRE(r->data_version == 2);
            REQUIRE(r->payload == b);
            ++saw_b;
        }
    }
    CHECK(saw_a + saw_b == 50);
    CHECK(saw_b > 0); // the children really wrote
}
