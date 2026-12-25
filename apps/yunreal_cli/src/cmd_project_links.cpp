#include "cmd_project_links.hpp"

#include <cstring>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

namespace yr::cli {

#ifdef _WIN32

bool is_link(const std::filesystem::path& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool create_junction(const std::filesystem::path& link, const std::filesystem::path& target) {
    // REPARSE_DATA_BUFFER (mount point) is a DDK type; this is its layout.
    struct Header {
        DWORD tag;
        WORD data_length;
        WORD reserved;
        WORD substitute_offset;
        WORD substitute_length;
        WORD print_offset;
        WORD print_length;
    };
    const std::wstring print = std::filesystem::path(target).make_preferred().wstring();
    const std::wstring substitute = L"\\??\\" + print;
    const size_t sub_bytes = substitute.size() * sizeof(wchar_t);
    const size_t print_bytes = print.size() * sizeof(wchar_t);
    const size_t total = sizeof(Header) + sub_bytes + print_bytes + 2 * sizeof(wchar_t);
    if (total > MAXIMUM_REPARSE_DATA_BUFFER_SIZE) return false;
    std::vector<unsigned char> buffer(total, 0);
    const Header header{.tag = IO_REPARSE_TAG_MOUNT_POINT,
                        .data_length = static_cast<WORD>(total - 8),
                        .reserved = 0,
                        .substitute_offset = 0,
                        .substitute_length = static_cast<WORD>(sub_bytes),
                        .print_offset = static_cast<WORD>(sub_bytes + sizeof(wchar_t)),
                        .print_length = static_cast<WORD>(print_bytes)};
    std::memcpy(buffer.data(), &header, sizeof(header));
    std::memcpy(buffer.data() + sizeof(Header), substitute.data(), sub_bytes);
    std::memcpy(buffer.data() + sizeof(Header) + header.print_offset, print.data(), print_bytes);

    if (!CreateDirectoryW(link.c_str(), nullptr)) return false;
    const HANDLE handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    DWORD returned = 0;
    const bool ok = handle != INVALID_HANDLE_VALUE &&
                    DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(),
                                    static_cast<DWORD>(buffer.size()), nullptr, 0, &returned, nullptr) != 0;
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    if (!ok) RemoveDirectoryW(link.c_str());
    return ok;
}

bool remove_link(const std::filesystem::path& link) {
    // RemoveDirectoryW on a reparse point removes the link; the target keeps its contents.
    if (!is_link(link)) return false;
    return RemoveDirectoryW(link.c_str()) != 0 || DeleteFileW(link.c_str()) != 0;
}

#else

bool is_link(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_symlink(path, ec);
}

bool create_junction(const std::filesystem::path& link, const std::filesystem::path& target) {
    std::error_code ec;
    std::filesystem::create_directory_symlink(target, link, ec);
    return !ec;
}

bool remove_link(const std::filesystem::path& link) {
    std::error_code ec;
    return is_link(link) && std::filesystem::remove(link, ec);
}

#endif

} // namespace yr::cli
