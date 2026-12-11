// Linked into every test executable. Under ctest nobody can click a modal dialog, so the whole
// run would hang on one:
// - Windows error mode (every build): no "program stopped working" box for a crash and no
//   critical-error box, also when a test is run by hand; child processes a test starts inherit
//   it. A DLL missing at load time is reported by the loader before this code runs: under ctest
//   the launcher (support/test_launcher.cpp) sets the same mode before the test starts, and the
//   build copies the Slang DLLs next to each executable (cmake/RuntimeDlls.cmake).
// - Debug MSVC CRT: abort(), assert() and CRT checks go to stderr instead of a "Debug Error!" box.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#if defined(_DEBUG)
#include <crtdbg.h>
#include <cstdlib>
#include <initializer_list>
#endif

namespace {

const bool kNoCrashDialogs = [] {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#if defined(_DEBUG)
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
#endif
    return true;
}();

} // namespace
#endif
