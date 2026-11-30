add_library(yr_rhi STATIC
    src/rhi_stub.cpp
)
add_library(yr::rhi ALIAS yr_rhi)

target_include_directories(yr_rhi
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_rhi
    PUBLIC
        yr::core
        yr::platform
        yr_compiler_options
)
