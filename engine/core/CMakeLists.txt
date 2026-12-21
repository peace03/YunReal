add_library(yr_core STATIC
    src/fixed_step.cpp
    src/heap_stats.cpp
    src/logging.cpp
    src/noise.cpp
    src/profile.cpp
    src/jobs.cpp
    src/rng.cpp
    src/source_path.cpp
    src/vfs.cpp
)
add_library(yr::core ALIAS yr_core)

# yr::source_path resolves the relative __FILE__ of cached builds against this build root.
set_source_files_properties(src/source_path.cpp PROPERTIES
    COMPILE_DEFINITIONS "YR_BUILD_ROOT=\"${CMAKE_BINARY_DIR}\"")

target_include_directories(yr_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_core
    PUBLIC
        yr_compiler_options
        glm::glm
        spdlog::spdlog
        Taskflow
    PRIVATE
        FastNoiseLite::FastNoiseLite
)

# Phase B2: optional Tracy backend for YR_PROFILE_SCOPE (only profile.cpp sees Tracy).
if(YR_ENABLE_TRACY)
    target_link_libraries(yr_core PRIVATE Tracy::TracyClient)
    set_property(SOURCE src/profile.cpp APPEND PROPERTY COMPILE_DEFINITIONS YR_ENABLE_TRACY=1)
endif()

# Counting global operator new/delete (heap_stats.hpp). Link into executables only.
add_library(yr_heap_tracking OBJECT src/heap_tracking_new.cpp)
add_library(yr::heap_tracking ALIAS yr_heap_tracking)
target_link_libraries(yr_heap_tracking PRIVATE yr_core)
