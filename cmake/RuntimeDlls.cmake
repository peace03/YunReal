# Runtime DLLs of the Vulkan SDK's Slang next to every first-party executable.
#
# Vulkan::Slang links the import library slang.lib only. slang.dll is a thin loader that pulls in
# slang-compiler.dll, which in turn loads slang-glslang.dll and friends at run time; none of them is
# on PATH unless the SDK's Bin is (a per-user SDK install outside C:\VulkanSDK is not). Without the
# copy the Windows loader stops every test executable before main with a modal "slang.dll was not
# found" dialog.

set(YR_SLANG_RUNTIME_DLLS "")
if(WIN32 AND YR_SLANG_LIBRARY)
    get_filename_component(_yr_slang_bin "${YR_SLANG_LIBRARY}/../../Bin" ABSOLUTE)
    foreach(_yr_dll IN ITEMS slang slang-compiler slang-glslang slang-glsl-module slang-rt)
        if(EXISTS "${_yr_slang_bin}/${_yr_dll}.dll")
            list(APPEND YR_SLANG_RUNTIME_DLLS "${_yr_slang_bin}/${_yr_dll}.dll")
        endif()
    endforeach()
    if(NOT EXISTS "${_yr_slang_bin}/slang.dll")
        message(WARNING "slang.dll not found in ${_yr_slang_bin}: executables need it on PATH.")
    endif()
endif()

# Executable targets defined in `dir` and its subdirectories, first-party sources only (CPM
# packages live in the CPM cache, outside PROJECT_SOURCE_DIR or inside the build tree).
function(yr_collect_executables dir out)
    set(result "")
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(type STREQUAL "EXECUTABLE")
            list(APPEND result ${target})
        endif()
    endforeach()
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(sub IN LISTS subdirs)
        cmake_path(IS_PREFIX PROJECT_SOURCE_DIR "${sub}" NORMALIZE inside)
        cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${sub}" NORMALIZE in_build)
        if(inside AND NOT in_build)
            yr_collect_executables("${sub}" sub_result)
            list(APPEND result ${sub_result})
        endif()
    endforeach()
    set(${out} ${result} PARENT_SCOPE)
endfunction()

# Call once at the end of the top-level CMakeLists, after every executable is defined. Each
# executable depends on the copy, so the DLLs are in place before it links and before
# catch_discover_tests runs it as a POST_BUILD step.
function(yr_deploy_slang_runtime)
    if(NOT YR_SLANG_RUNTIME_DLLS)
        return()
    endif()
    yr_collect_executables("${PROJECT_SOURCE_DIR}" executables)
    if(NOT executables)
        return()
    endif()
    # Hard links (no extra disk; ~32 MB per folder otherwise), a copy when the SDK is on another volume.
    # The file list is joined with "|": an unescaped ";" list would be split into separate command
    # arguments and only the first DLL (slang.dll) would ever reach -DFILES.
    list(JOIN YR_SLANG_RUNTIME_DLLS "|" slang_dll_arg)
    set(commands "")
    foreach(exe IN LISTS executables)
        list(APPEND commands
            COMMAND "${CMAKE_COMMAND}" "-DDEST=$<TARGET_FILE_DIR:${exe}>" "-DFILES=${slang_dll_arg}"
                    -P "${PROJECT_SOURCE_DIR}/cmake/LinkOrCopy.cmake")
    endforeach()
    add_custom_target(yr_slang_runtime ${commands} COMMENT "Linking Slang runtime DLLs next to executables" VERBATIM)
    foreach(exe IN LISTS executables)
        add_dependencies(${exe} yr_slang_runtime)
    endforeach()
endfunction()
