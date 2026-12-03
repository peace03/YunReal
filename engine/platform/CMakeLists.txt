add_library(yr_platform STATIC
    src/file_watch.cpp
    src/gamepad.cpp
    src/input_actions.cpp
    src/user_store.cpp
    src/window.cpp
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
    PRIVATE
        SDL3::SDL3-static
        glaze::glaze
        shell32
        ole32
)
