#include "test_temp.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/crash/crash.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>

#include <windows.h>

namespace fs = std::filesystem;
using namespace yr;

namespace {

std::string env(const char* name) {
    char* value = nullptr;
    std::size_t len = 0;
    std::string out;
    if (_dupenv_s(&value, &len, name) == 0 && value != nullptr) out = value;
    std::free(value);
    return out;
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

fs::path find_file(const fs::path& root, std::string_view extension) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == extension) return it->path();
    }
    return {};
}

/// The user name must be in no byte of the bundle, as UTF-8 or UTF-16LE.
void require_no_user_name(const fs::path& bundles) {
    const std::string user = env("USERNAME");
    if (user.size() < 3) return;
    std::string wide;
    for (const char c : user) {
        wide += c;
        wide += '\0';
    }
    for (fs::recursive_directory_iterator it(bundles), end; it != end; ++it) {
        if (!it->is_regular_file()) continue;
        const std::string data = read_file(it->path());
        INFO(it->path().filename().string());
        CHECK(data.find(user) == std::string::npos);
        CHECK(data.find(wide) == std::string::npos);
    }
}

rhi::ComputePipelineHandle make_compute(rhi::IRhiDevice& device, const char* source, const char* name) {
    const fs::path path = test::unique_temp_path(std::string(name) + ".slang");
    std::ofstream(path) << source;
    auto compiler = asset::create_slang_compiler();
    REQUIRE(compiler.has_value());
    auto code = (*compiler)->compile({.source_path = path.string(), .entry_point = "csMain", .debug_info = false,
                                      .use_cache = false});
    REQUIRE(code.has_value());
    auto shader = device.create_shader(
        {.stage = rhi::ShaderStage::Compute, .spirv = code->bytecode, .entry_point = "main", .debug_name = name});
    REQUIRE(shader.has_value());
    auto pipeline = device.create_compute_pipeline(
        {.compute_shader = *shader,
         .bindings = {{.set = 0, .binding = 0, .kind = rhi::BindingKind::StorageBufferUav}},
         .debug_name = name});
    REQUIRE(pipeline.has_value());
    return *pipeline;
}

void run(rhi::IRhiDevice& device, rhi::ComputePipelineHandle pipeline, rhi::BufferHandle buffer, const char* name) {
    auto cmd = device.create_command_list();
    REQUIRE(cmd.has_value());
    (*cmd)->begin();
    (*cmd)->set_compute_pipeline(pipeline);
    (*cmd)->set_storage_buffer(0, 0, buffer);
    (*cmd)->dispatch(1, 1, 1, name);
    (*cmd)->end();
    if (auto r = device.submit(**cmd); !r) WARN(describe(r.error()));
}

constexpr const char* kFill = R"(
RWByteAddressBuffer g_data;
[shader("compute")] [numthreads(1,1,1)]
void csMain() { g_data.Store(4, 42); }
)";

struct Device {
    fs::path root;
    std::unique_ptr<rhi::IRhiDevice> device;
};

Device make_device(const char* name, rhi::GpuDiagnostics mode, bool validation) {
    Device d{.root = env("YR_CRASH_DIR").empty() ? test::unique_temp_dir(name) : fs::path(env("YR_CRASH_DIR"))};
    auto device = rhi::create_rhi_device(
        {.headless = true, .enable_validation = validation, .gpu_diagnostics = mode, .crash_dir = d.root});
    REQUIRE(device.has_value());
    d.device = std::move(*device);
    return d;
}

bool inject_allowed() {
    if (env("YR_CRASH_INJECT") == "1") return true;
    SKIP("set YR_CRASH_INJECT=1: this test hangs or faults the GPU on purpose (driver reset)");
}

} // namespace

TEST_CASE("flight recorder keeps the newest lines and scrub blanks the user name", "[crash]") {
    for (int i = 0; i < 1500; ++i) crash::record("line " + std::to_string(i) + "\nsecond");
    const std::string ring = crash::flight_snapshot();
    CHECK(ring.find("line 1499 second") != std::string::npos);
    CHECK(ring.find("line 100 ") == std::string::npos);

    const std::string user = env("USERNAME");
    if (user.size() >= 3) {
        std::string text = "C:\\Users\\" + user + "\\x";
        crash::scrub(text);
        CHECK(text == "C:\\Users\\" + std::string(user.size(), '_') + "\\x");
    }
}

// Child of the next test: a real access violation.
TEST_CASE("crash child", "[.crashchild]") {
    const fs::path root = env("YR_CRASH_TEST_ROOT");
    REQUIRE_FALSE(root.empty());
    REQUIRE(crash::initialize(root).has_value());
    crash::record("about to crash");
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    volatile int* bad = nullptr;
    *bad = 1;
}

TEST_CASE("a crashing process leaves a scrubbed minidump with the flight recorder", "[crash][minidump]") {
    const fs::path root = test::unique_temp_dir("crash_child");
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\" [.crashchild]";
    SetEnvironmentVariableW(L"YR_CRASH_TEST_ROOT", root.c_str());
    STARTUPINFOW si{.cb = sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION pi{};
    REQUIRE(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    CHECK(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    SetEnvironmentVariableW(L"YR_CRASH_TEST_ROOT", nullptr);

    fs::path dump;
    for (int i = 0; i < 300 && dump.empty(); ++i) { // the handler bundles after the child is gone
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        dump = find_file(root / "bundles", ".dmp");
    }
    REQUIRE_FALSE(dump.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const std::string data = read_file(dump);
    CHECK(data.starts_with("MDMP"));
    CHECK(data.find("about to crash") != std::string::npos);
    require_no_user_name(root / "bundles");
}

TEST_CASE("markers mode renders correctly with no validation errors and no bundle", "[crash][gpu]") {
    Device d = make_device("crash_clean", rhi::GpuDiagnostics::Markers, true);
    const auto fill = make_compute(*d.device, kFill, "CleanFill");
    auto out = d.device->create_buffer({.size_bytes = 16, .storage_buffer = true, .debug_name = "CleanOut"});
    auto staging = d.device->create_buffer({.size_bytes = 16, .cpu_readable = true, .debug_name = "CleanStaging"});
    REQUIRE((out && staging));
    auto cmd = d.device->create_command_list();
    (*cmd)->begin();
    (*cmd)->set_compute_pipeline(fill);
    (*cmd)->set_storage_buffer(0, 0, *out);
    (*cmd)->dispatch(1, 1, 1, "CleanFill");
    (*cmd)->copy_buffer(*out, *staging, 16);
    (*cmd)->end();
    REQUIRE(d.device->submit(**cmd).has_value());
    std::array<u32, 4> got{};
    auto ready = d.device->read_buffer(*staging, std::span<u8>(reinterpret_cast<u8*>(got.data()), 16));
    REQUIRE((ready && *ready));
    CHECK(got[1] == 42u);
    CHECK(d.device->validation_error_count() == 0);
    CHECK(find_file(d.root / "bundles", ".txt").empty());
}

TEST_CASE("injected GPU hang dumps the shader and the unfinished dispatch", "[.gpuhang]") {
    if (!inject_allowed()) return;
    // YR_GPU_DIAG=cdl selects the LunarG layer for this run.
    Device d = make_device("crash_hang", rhi::GpuDiagnostics::Markers, false);
    const auto fill = make_compute(*d.device, kFill, "WarmUpFill");
    // Bounded: 2^32 atomics, far longer than the Windows 2 s timeout but never endless.
    const auto hang = make_compute(*d.device, R"(
globallycoherent RWByteAddressBuffer g_data;
[shader("compute")] [numthreads(1,1,1)]
void csMain() {
    uint seen = 0;
    for (uint i = 0; i < 0xffffffffu && seen == 0; ++i) g_data.InterlockedAdd(0, 0, seen);
    g_data.Store(4, seen);
}
)", "InjectedHang");
    auto data = d.device->create_buffer({.size_bytes = 16, .storage_buffer = true, .debug_name = "HangData"});
    REQUIRE(data.has_value());
    run(*d.device, fill, *data, "WarmUpFill");
    try {
        run(*d.device, hang, *data, "InjectedHang");
        d.device->wait_idle();
    } catch (const std::exception&) {
        // vk::DeviceLostError from the submit: the report is already written.
    }
    const fs::path report = find_file(d.root / "bundles", ".txt");
    REQUIRE_FALSE(report.empty());
    const std::string text = read_file(report.parent_path() / "gpu_report.txt");
    CHECK(text.find("InjectedHang") != std::string::npos);
    CHECK_FALSE(find_file(report.parent_path(), ".spv").empty());
    CHECK_FALSE(find_file(report.parent_path(), ".dmp").empty());
    require_no_user_name(d.root / "bundles");
    static_cast<void>(d.device.release()); // a lost device is not torn down
}

TEST_CASE("injected use-after-free reports the address, access type and freed buffer", "[.gpuuaf]") {
    if (!inject_allowed()) return;
    Device d = make_device("crash_uaf", rhi::GpuDiagnostics::Markers, false);
    const auto poke = make_compute(*d.device, R"(
RWByteAddressBuffer g_data;
[shader("compute")] [numthreads(64,1,1)]
void csMain(uint3 id : SV_DispatchThreadID) {
    const uint2 a = g_data.Load2(0);
    uint* p = (uint*)((uint64_t(a.y) << 32) | uint64_t(a.x));
    p[id.x * 1048576] = 0xdead;
}
)", "InjectedUseAfterFree");
    auto victim = d.device->create_buffer(
        {.size_bytes = 512ull * 1024 * 1024, .storage_buffer = true, .debug_name = "FreedVictimBuffer"});
    auto data = d.device->create_buffer({.size_bytes = 16, .storage_buffer = true, .debug_name = "UafData"});
    REQUIRE((victim && data));
    const u64 address = d.device->buffer_device_address(*victim);
    REQUIRE(address != 0);
    REQUIRE(d.device->upload_buffer(*data, std::span<const u8>(reinterpret_cast<const u8*>(&address), 8)).has_value());
    // Control: the same pointer write lands while the buffer is alive.
    auto staging = d.device->create_buffer({.size_bytes = 16, .cpu_readable = true, .debug_name = "UafStaging"});
    REQUIRE(staging.has_value());
    run(*d.device, poke, *data, "ControlWrite");
    auto copy = d.device->create_command_list();
    (*copy)->begin();
    (*copy)->copy_buffer(*victim, *staging, 16);
    (*copy)->end();
    REQUIRE(d.device->submit(**copy).has_value());
    copy->reset(); // it holds a reference to the victim
    u32 first = 0;
    auto ready = d.device->read_buffer(*staging, std::span<u8>(reinterpret_cast<u8*>(&first), 4));
    REQUIRE((ready && *ready));
    REQUIRE(first == 0xdeadu);
    d.device->wait_idle();
    d.device->destroy_buffer(*victim);
    d.device->wait_idle(); // the memory is really released
    std::this_thread::sleep_for(std::chrono::seconds(1)); // WDDM unmaps lazily
    try {
        run(*d.device, poke, *data, "InjectedUseAfterFree");
        d.device->wait_idle();
    } catch (const std::exception&) {
    }
    const fs::path report = find_file(d.root / "bundles", ".txt");
    REQUIRE_FALSE(report.empty());
    const std::string text = read_file(report.parent_path() / "gpu_report.txt");
    CHECK(text.find("InjectedUseAfterFree") != std::string::npos);
    CHECK(text.find("write_invalid") != std::string::npos);
    CHECK(text.find("FreedVictimBuffer") != std::string::npos);
    CHECK(text.find("USE-AFTER-FREE") != std::string::npos);
    static_cast<void>(d.device.release());
}
