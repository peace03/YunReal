# Phase G4-a: Enforce Zstd >= 1.6.0 (BSD-3-Clause) to mitigate CVE-2026-124851.
# Zstd v1.5.1 - v1.5.7 have an information-disclosure vulnerability in streaming decompression
# (CVE-2026-124851, fixed in v1.6.0). This check parses ZSTD_VERSION_{MAJOR,MINOR,RELEASE} from
# zstd.h and fails configuration if the resolved version is older than 1.6.0.
#
# Can be included from CMakeLists/Dependencies.cmake or invoked directly as a CMake -P test:
#   cmake -DYR_TEST_ZSTD_HEADER=<path/to/zstd.h> -P cmake/CheckZstdVersion.cmake

function(yr_check_zstd_version zstd_header_path)
    if(NOT EXISTS "${zstd_header_path}")
        message(FATAL_ERROR
            "Zstd header not found at '${zstd_header_path}'. "
            "Zstd >= 1.6.0 (BSD-3-Clause) is required to mitigate CVE-2026-124851.")
    endif()

    file(READ "${zstd_header_path}" _zstd_h_content)

    string(REGEX MATCH "#define[ \t]+ZSTD_VERSION_MAJOR[ \t]+([0-9]+)" _m_maj "${_zstd_h_content}")
    set(_zstd_maj "${CMAKE_MATCH_1}")
    string(REGEX MATCH "#define[ \t]+ZSTD_VERSION_MINOR[ \t]+([0-9]+)" _m_min "${_zstd_h_content}")
    set(_zstd_min "${CMAKE_MATCH_1}")
    string(REGEX MATCH "#define[ \t]+ZSTD_VERSION_RELEASE[ \t]+([0-9]+)" _m_rel "${_zstd_h_content}")
    set(_zstd_rel "${CMAKE_MATCH_1}")

    if(_zstd_maj STREQUAL "" OR _zstd_min STREQUAL "" OR _zstd_rel STREQUAL "")
        message(FATAL_ERROR
            "Could not parse ZSTD_VERSION_{MAJOR,MINOR,RELEASE} from '${zstd_header_path}'. "
            "Zstd >= 1.6.0 is required (CVE-2026-124851).")
    endif()

    set(_zstd_ver "${_zstd_maj}.${_zstd_min}.${_zstd_rel}")
    if(_zstd_ver VERSION_LESS "1.6.0")
        message(FATAL_ERROR
            "Refusing Zstd ${_zstd_ver} from '${zstd_header_path}': "
            "Zstd >= 1.6.0 is required (CVE-2026-124851 affects v1.5.1-v1.5.7; fixed in v1.6.0).")
    endif()

    set(YR_ZSTD_DETECTED_VERSION "${_zstd_ver}" PARENT_SCOPE)
endfunction()

if(DEFINED YR_TEST_ZSTD_HEADER)
    yr_check_zstd_version("${YR_TEST_ZSTD_HEADER}")
    message(STATUS "Zstd version check passed: ${YR_ZSTD_DETECTED_VERSION}")
endif()
