add_library(yr_platform STATIC
    src/platform_stub.cpp
)
add_library(yr::platform ALIAS yr_platform)

target_include_directories(yr_platform
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_platform
    PUBLIC
        yr::core
        yr_compiler_options
)
