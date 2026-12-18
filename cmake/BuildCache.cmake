# Build settings that keep every YunReal worktree from paying for a full build and ~16 GB of disk.
#
# Compile cache: ccache (installed per user without admin, %LOCALAPPDATA%\YunReal\tools\ccache-<ver>-*,
# or on PATH) keeps object files in one store shared by every worktree and every concurrent build
# (%LOCALAPPDATA%\YunReal\ccache, safe under parallel builds). Cache keys are made independent of the
# worktree: base_dir = this source tree rewrites its absolute paths to relative ones, and hash_dir is
# off so the build directory does not enter the key. A worktree's first build therefore reuses the
# objects another worktree compiled. ccache can cache MSVC objects only with /Z7 (debug info inside
# the .obj), not with /Zi's shared compiler .pdb, so the debug information format switches to
# Embedded while the cache is on. Cache hits carry the debug-info source paths of the worktree that
# compiled them first; the sources are the same, only the path shown by the debugger differs.
#
# Also (with or without ccache):
# - No C++20 module dependency scanning: YunReal uses no modules, and the scan doubles the steps.
# - MSVC links without /INCREMENTAL: the .ilk databases took ~2.8 GB per Debug build tree.
option(YR_BUILD_CACHE "Use ccache as the compiler launcher when it is found" ON)

set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(MSVC)
    foreach(_yr_config IN ITEMS DEBUG RELWITHDEBINFO)
        foreach(_yr_kind IN ITEMS EXE SHARED MODULE)
            set(_yr_var CMAKE_${_yr_kind}_LINKER_FLAGS_${_yr_config})
            string(REGEX REPLACE "/INCREMENTAL(:YES)?( |$)" "/INCREMENTAL:NO\\2" ${_yr_var} "${${_yr_var}}")
        endforeach()
    endforeach()
endif()

if(YR_BUILD_CACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    set(_yr_ccache_hints "")
    if(DEFINED ENV{LOCALAPPDATA})
        file(GLOB _yr_ccache_hints LIST_DIRECTORIES true "$ENV{LOCALAPPDATA}/YunReal/tools/ccache-*")
        list(SORT _yr_ccache_hints COMPARE NATURAL ORDER DESCENDING)
    endif()
    find_program(YR_CCACHE_PROGRAM ccache HINTS ${_yr_ccache_hints})
    if(YR_CCACHE_PROGRAM)
        if(DEFINED ENV{CCACHE_DIR})
            file(TO_CMAKE_PATH "$ENV{CCACHE_DIR}" _yr_ccache_dir)
        elseif(DEFINED ENV{LOCALAPPDATA})
            file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/YunReal/ccache" _yr_ccache_dir)
        else()
            set(_yr_ccache_dir "${CMAKE_BINARY_DIR}/.ccache")
        endif()
        # Settings shared by every worktree live in the store's ccache.conf; the per-worktree base_dir
        # (and the store location) go through the environment of each compile.
        set(_yr_ccache_conf "")
        if(EXISTS "${_yr_ccache_dir}/ccache.conf")
            file(READ "${_yr_ccache_dir}/ccache.conf" _yr_ccache_conf)
        endif()
        if(NOT _yr_ccache_conf MATCHES "max_size")
            file(APPEND "${_yr_ccache_dir}/ccache.conf" "max_size = 20G\n")
        endif()
        # A cache hit replays the stdout of the compile that stored it: with MSVC that includes the
        # /showIncludes lines naming headers of the worktree that compiled it first, which ninja
        # would record as this object's dependencies (headers edited here then rebuild nothing;
        # LOG_D11). On Windows a small launcher (cmake/tools/yr_ccache_launcher.cpp, built here)
        # sets the environment like `cmake -E env` and redirects such lines to this worktree.
        set(_yr_env_runner "${CMAKE_COMMAND}" -E env)
        if(CMAKE_HOST_WIN32 AND MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
            set(_yr_launcher_src "${CMAKE_CURRENT_LIST_DIR}/tools/yr_ccache_launcher.cpp")
            set(_yr_launcher_exe "${CMAKE_BINARY_DIR}/yr_ccache_launcher.exe")
            file(SHA256 "${_yr_launcher_src}" _yr_launcher_hash)
            if(NOT EXISTS "${_yr_launcher_exe}" OR NOT YR_CCACHE_LAUNCHER_HASH STREQUAL _yr_launcher_hash)
                try_compile(_yr_launcher_ok
                    SOURCES "${_yr_launcher_src}"
                    CMAKE_FLAGS "-DCMAKE_CXX_COMPILER_LAUNCHER="
                    CXX_STANDARD 17
                    COPY_FILE "${_yr_launcher_exe}"
                    OUTPUT_VARIABLE _yr_launcher_log)
                if(_yr_launcher_ok)
                    set(YR_CCACHE_LAUNCHER_HASH "${_yr_launcher_hash}" CACHE INTERNAL "")
                else()
                    file(REMOVE "${_yr_launcher_exe}")
                    message(WARNING "Build cache: yr_ccache_launcher failed to build; header dependencies of "
                                    "cache hits may name other worktrees (rebuild with -Clean after header edits).\n"
                                    "${_yr_launcher_log}")
                endif()
            endif()
            if(EXISTS "${_yr_launcher_exe}" AND CMAKE_CL_SHOWINCLUDES_PREFIX)
                file(WRITE "${_yr_launcher_exe}.prefix" "${CMAKE_CL_SHOWINCLUDES_PREFIX}")
                set(_yr_env_runner "${_yr_launcher_exe}")
            endif()
        endif()
        set(_yr_launcher ${_yr_env_runner}
            "CCACHE_DIR=${_yr_ccache_dir}"
            "CCACHE_BASEDIR=${PROJECT_SOURCE_DIR}"
            "CCACHE_NOHASHDIR=1"
            "${YR_CCACHE_PROGRAM}")
        set(CMAKE_C_COMPILER_LAUNCHER ${_yr_launcher})
        set(CMAKE_CXX_COMPILER_LAUNCHER ${_yr_launcher})
        if(MSVC)
            set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
        endif()
        # ccache cannot cache a compile that uses a precompiled header (SDL3 and Jolt use them: about
        # 400 of 1250 compiles). Cached plain compiles beat a PCH that every worktree rebuilds.
        set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
        message(STATUS "Build cache: ${YR_CCACHE_PROGRAM} -> ${_yr_ccache_dir} (launcher: ${_yr_env_runner})")
    else()
        message(STATUS "Build cache: ccache not found, compiling without a cache (see AGENTS.md, build cache)")
    endif()
endif()
