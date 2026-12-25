# Phase G4-b: crash diagnostics. Local files only (no upload URL, uploads disabled in the database).
add_library(yr_crash STATIC
    src/bundle.cpp
    src/crash.cpp
    src/flight_recorder.cpp
    src/scrub.cpp
)
add_library(yr::crash ALIAS yr_crash)

target_include_directories(yr_crash PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_crash PUBLIC yr::core PRIVATE yr_compiler_options)

if(WIN32)
    set(_yr_crashpad_inc "${crashpad_SOURCE_DIR}" "${crashpad_SOURCE_DIR}/third_party/mini_chromium/mini_chromium")
    target_include_directories(yr_crash SYSTEM PRIVATE ${_yr_crashpad_inc})
    target_link_libraries(yr_crash PRIVATE crashpad_client advapi32)

    # Out-of-process handler: Crashpad's handler, then it turns the new minidumps into scrubbed bundles.
    add_executable(yr_crash_handler WIN32 src/handler_main.cpp)
    if(MSVC)
        target_sources(yr_crash_handler PRIVATE ${YR_UTF8_MANIFEST})
    endif()
    target_include_directories(yr_crash_handler SYSTEM PRIVATE ${_yr_crashpad_inc})
    target_link_libraries(yr_crash_handler PRIVATE yr::crash crashpad_handler_lib crashpad_tools yr_compiler_options)
    # Fallback for developer builds; a packaged game ships the handler next to its exe.
    target_compile_definitions(yr_crash PRIVATE "YR_CRASH_HANDLER_BUILD_PATH=\"$<TARGET_FILE:yr_crash_handler>\"")
endif()
