// Item 215 (Phase E5): ONNX Runtime loaded by full path (C API through OrtGetApiBase). Search order:
// %YR_ONNXRUNTIME_DIR%, <exe dir>\onnxruntime, then the build's unpacked package lib folder. The
// normal DLL search order is never used, so C:\Windows\System32\onnxruntime.dll (a different
// version shipped with Windows) cannot be picked up.

#include "ort_internal.hpp"

#include <mutex>

#ifdef _WIN32
#include <windows.h>
#endif

namespace yr::audio_gen {

namespace fs = std::filesystem;

namespace {

struct Loaded {
    OrtRuntimeInfo info;
    const OrtApi* api = nullptr;
};

[[nodiscard]] Loaded& state() {
    static Loaded s;
    return s;
}

[[nodiscard]] fs::path exe_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return n > 0 ? fs::path(std::wstring(buf, n)).parent_path() : fs::path{};
#else
    return {};
#endif
}

} // namespace

fs::path onnxruntime_dir() {
#ifdef _WIN32
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(L"YR_ONNXRUNTIME_DIR", buf, 1024);
    if (n > 0 && n < 1024) return fs::path(std::wstring(buf, n));
#endif
    std::error_code ec;
    const fs::path local = exe_dir() / "onnxruntime";
    if (fs::exists(local / "onnxruntime.dll", ec)) return local;
#ifdef YR_ONNXRUNTIME_PACKAGE_DIR
    return fs::path(YR_ONNXRUNTIME_PACKAGE_DIR) / "lib";
#else
    return local;
#endif
}

OrtRuntimeInfo ensure_onnxruntime() {
    static std::mutex m;
    std::scoped_lock lock(m);
    Loaded& s = state();
    if (s.info.loaded || !s.info.error.empty()) return s.info;
#if defined(YR_AUDIO_GEN_HAS_ORT) && defined(_WIN32)
    s.info.compiled = true;
    const fs::path dll = onnxruntime_dir() / "onnxruntime.dll";
    s.info.dll_path = dll.string();
    HMODULE h = LoadLibraryExW(dll.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (h == nullptr) {
        s.info.error = "Cannot load " + dll.string() + " (Windows error " + std::to_string(GetLastError()) + ")";
        return s.info;
    }
    using GetApiBaseFn = decltype(&OrtGetApiBase);
    const auto get_base = reinterpret_cast<GetApiBaseFn>(reinterpret_cast<void*>(GetProcAddress(h, "OrtGetApiBase")));
    const OrtApiBase* base = get_base != nullptr ? get_base() : nullptr;
    s.api = base != nullptr ? base->GetApi(ORT_API_VERSION) : nullptr;
    if (s.api == nullptr) {
        s.info.error = "onnxruntime.dll does not provide ORT API version " + std::to_string(ORT_API_VERSION);
        return s.info;
    }
    s.info.version = base->GetVersionString();
    s.info.loaded = true;
#else
    s.info.error = "yr_audio_gen was built without ONNX Runtime (YR_ENABLE_AUDIO_GEN on Windows x64 only).";
#endif
    return s.info;
}

const OrtApi* ort_api() {
    return ensure_onnxruntime().loaded ? state().api : nullptr;
}

} // namespace yr::audio_gen
