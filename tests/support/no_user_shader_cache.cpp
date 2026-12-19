// Linked into every test executable. Tests must not read or fill the developer's
// %LOCALAPPDATA% shader cache (a hit would skip the real Slang compile a test means to exercise),
// whether they run through ctest or directly; shader-cache tests pass their own temp folders.
// The persistent Vulkan pipeline cache (YR_PIPELINE_CACHE_DIR) is turned off the same way.
#ifdef _WIN32
#include <cstdlib>

namespace {

const bool kNoUserShaderCache = [] {
    char* value = nullptr;
    size_t len = 0;
    const bool set = _dupenv_s(&value, &len, "YR_SHADER_CACHE_DIR") == 0 && value && *value;
    std::free(value);
    if (!set) _putenv_s("YR_SHADER_CACHE_DIR", "off");
    // Phase B2: same for the persistent Vulkan pipeline cache.
    value = nullptr;
    const bool pso_set = _dupenv_s(&value, &len, "YR_PIPELINE_CACHE_DIR") == 0 && value && *value;
    std::free(value);
    if (!pso_set) _putenv_s("YR_PIPELINE_CACHE_DIR", "off");
    return true;
}();

} // namespace
#endif
