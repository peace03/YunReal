// Compiler launcher in front of ccache (cmake/BuildCache.cmake builds it at configure time, Windows only).
//
//   yr_ccache_launcher.exe [NAME=VALUE ...] <ccache.exe> <compiler> <args...>
//
// Leading NAME=VALUE tokens are set in the environment (like `cmake -E env`), the rest of the raw
// command line runs unchanged. Why it exists: every worktree shares one ccache store (base_dir =
// its own root, hash_dir off), and a cache hit replays the stdout of the compile that stored it,
// including MSVC /showIncludes lines with the absolute header paths of the worktree that compiled
// it first. Ninja records those lines as the object's header dependencies, so headers edited in
// this worktree did not rebuild the objects (stale class layouts, crashes; LOG_D11, LOG_D12).
// This launcher rewrites such paths to this worktree (CCACHE_BASEDIR): a dependency line
// "<prefix> <path>" whose path is not under the base directory but whose tail, starting at one of
// the base directory's top-level entries, names an existing file under it is redirected there.
// The prefix (localized by cl) is read from <this exe>.prefix, written by CMake. Everything else
// (other stdout lines, stderr, exit code) passes through.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::wstring g_base;                  // CCACHE_BASEDIR, '\\' separators, no trailing separator
std::string g_prefix;                 // /showIncludes prefix bytes
std::vector<std::wstring> g_top;      // lower-case top-level entry names of g_base
std::wstring g_foreign;               // lower-case foreign root found in this output ('\\', trailing '\\')

std::wstring lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring normalize(std::wstring s) {
    for (wchar_t& c : s) {
        if (c == L'/') c = L'\\';
    }
    while (!s.empty() && s.back() == L'\\') s.pop_back();
    return s;
}

bool exists(const std::wstring& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring widen(const std::string& s) {
    for (UINT cp : {static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP)}) {
        const DWORD flags = cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
        const int n = MultiByteToWideChar(cp, flags, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (n > 0) {
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(cp, flags, s.data(), static_cast<int>(s.size()), w.data(), n);
            return w;
        }
    }
    return {};
}

std::string narrow(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

void load_top_level() {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((g_base + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name != L"." && name != L"..") g_top.push_back(lower(name));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Path under this worktree for a foreign path, or empty when it is not one.
std::wstring redirect(const std::wstring& raw) {
    const std::wstring path = normalize(raw);
    const std::wstring key = lower(path);
    const std::wstring base_key = lower(g_base) + L"\\";
    if (key.size() < 3 || key[1] != L':' || key.rfind(base_key, 0) == 0) return {};
    if (!g_foreign.empty() && key.rfind(g_foreign, 0) == 0) {
        std::wstring mapped = g_base + L"\\" + path.substr(g_foreign.size());
        return exists(mapped) ? mapped : std::wstring{};
    }
    // Try each component that names a top-level entry of the base directory, outermost first.
    for (size_t i = key.find(L'\\'); i != std::wstring::npos; i = key.find(L'\\', i + 1)) {
        const size_t end = key.find(L'\\', i + 1);
        if (end == std::wstring::npos) break; // the tail must keep a directory
        const std::wstring component = key.substr(i + 1, end - i - 1);
        bool top = false;
        for (const std::wstring& t : g_top) top = top || t == component;
        if (!top) continue;
        std::wstring mapped = g_base + path.substr(i);
        if (exists(mapped)) {
            g_foreign = key.substr(0, i + 1);
            return mapped;
        }
    }
    return {};
}

void emit(HANDLE out, const std::string& line) {
    std::string text = line;
    if (!g_prefix.empty() && !g_base.empty() && text.rfind(g_prefix, 0) == 0) {
        size_t start = g_prefix.size();
        while (start < text.size() && text[start] == ' ') ++start;
        size_t stop = text.size();
        while (stop > start && (text[stop - 1] == '\n' || text[stop - 1] == '\r')) --stop;
        const std::wstring mapped = redirect(widen(text.substr(start, stop - start)));
        if (!mapped.empty()) text = text.substr(0, start) + narrow(mapped) + text.substr(stop);
    }
    DWORD written = 0;
    WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

// Next token of a Windows command line (quotes removed, no backslash escapes: leading tokens are
// plain paths and NAME=VALUE pairs). Returns the position after it.
const wchar_t* next_token(const wchar_t* p, std::wstring& token) {
    token.clear();
    while (*p == L' ' || *p == L'\t') ++p;
    bool quoted = false;
    for (; *p != L'\0'; ++p) {
        if (*p == L'"') {
            quoted = !quoted;
        } else if (!quoted && (*p == L' ' || *p == L'\t')) {
            break;
        } else {
            token.push_back(*p);
        }
    }
    return p;
}

} // namespace

int main() {
    const wchar_t* cursor = GetCommandLineW();
    std::wstring token;
    cursor = next_token(cursor, token); // this executable
    for (;;) {
        const wchar_t* after = next_token(cursor, token);
        const size_t eq = token.find(L'=');
        if (token.empty() || eq == std::wstring::npos || eq == 0 || token.find_first_of(L"\\/") < eq) break;
        SetEnvironmentVariableW(token.substr(0, eq).c_str(), token.substr(eq + 1).c_str());
        cursor = after;
    }
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    if (*cursor == L'\0') {
        std::fputs("yr_ccache_launcher: missing command\n", stderr);
        return 2;
    }

    wchar_t buffer[32768];
    const DWORD n = GetEnvironmentVariableW(L"CCACHE_BASEDIR", buffer, 32768);
    if (n > 0 && n < 32768) {
        g_base = normalize(buffer);
        load_top_level();
    }
    if (GetModuleFileNameW(nullptr, buffer, 32768) > 0) {
        HANDLE f = CreateFileW((std::wstring(buffer) + L".prefix").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            char data[512];
            DWORD got = 0;
            if (ReadFile(f, data, sizeof(data), &got, nullptr)) g_prefix.assign(data, got);
            CloseHandle(f);
            while (!g_prefix.empty() && (g_prefix.back() == '\n' || g_prefix.back() == '\r')) g_prefix.pop_back();
        }
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE read_end = nullptr;
    HANDLE write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) return 2;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = write_end;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    std::wstring command = cursor;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "yr_ccache_launcher: cannot start command (error %lu)\n", GetLastError());
        return 2;
    }
    CloseHandle(write_end);

    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    std::string pending;
    char chunk[65536];
    DWORD got = 0;
    while (ReadFile(read_end, chunk, sizeof(chunk), &got, nullptr) && got > 0) {
        pending.append(chunk, got);
        size_t start = 0;
        for (size_t nl = pending.find('\n'); nl != std::string::npos; nl = pending.find('\n', start)) {
            emit(out, pending.substr(start, nl + 1 - start));
            start = nl + 1;
        }
        pending.erase(0, start);
    }
    if (!pending.empty()) emit(out, pending);
    CloseHandle(read_end);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
}
