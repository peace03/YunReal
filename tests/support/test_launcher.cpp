// Every test executable runs through this launcher: Catch2 discovery and each test ctest starts
// (CROSSCOMPILING_EMULATOR, set in tests/CMakeLists.txt).
//
// ctest creates test processes with the default error mode, so a mode set in the shell or a build
// script never reaches a test. A DLL missing at load time then makes the Windows loader show a
// modal "... was not found" system dialog before main, and the run waits until someone clicks it.
// The launcher sets SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX and starts the test, which
// inherits the mode: a missing DLL ends the test with 0xC0000135 and no dialog, and a crash ends it
// without the "stopped working" box. The test runs in a kill-on-close job, so a ctest timeout that
// terminates the launcher also ends the test. The test's exit code is returned unchanged.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <string>

int wmain() {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);

    // The raw command line minus argv[0], so the test's arguments keep their exact quoting.
    const wchar_t* rest = GetCommandLineW();
    if (*rest == L'"') {
        ++rest;
        while (*rest != L'\0' && *rest != L'"') ++rest;
        if (*rest == L'"') ++rest;
    } else {
        while (*rest != L'\0' && *rest != L' ' && *rest != L'\t') ++rest;
    }
    while (*rest == L' ' || *rest == L'\t') ++rest;
    if (*rest == L'\0') {
        std::fputs("usage: yr_test_launcher <test executable> [arguments...]\n", stderr);
        return 2;
    }
    std::wstring command(rest); // CreateProcessW may write to its command-line buffer

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &startup, &process)) {
        std::fprintf(stderr, "yr_test_launcher: cannot start %ls (error %lu)\n", command.c_str(), GetLastError());
        return 1;
    }
    if (job != nullptr) AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);

    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}
