add_library(yr_core STATIC
    src/core.cpp
)
add_library(yr::core ALIAS yr_core)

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
