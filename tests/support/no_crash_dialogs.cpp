// Linked into every test executable. In Debug builds the MSVC CRT reports abort(), assert()
// and CRT checks with a modal "Debug Error!" dialog; under ctest nobody can click it, so the
// whole run hangs. Route those reports to stderr and exit instead.
#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#include <cstdlib>
#include <initializer_list>

namespace {

const bool kNoCrashDialogs = [] {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
    return true;
}();

} // namespace
#endif
