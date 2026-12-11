add_library(yr_core STATIC
    src/logging.cpp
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
)
