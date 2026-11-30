include_guard(GLOBAL)

add_library(yr_compiler_options INTERFACE)
target_compile_features(yr_compiler_options INTERFACE cxx_std_23)

if(MSVC)
    target_compile_options(yr_compiler_options INTERFACE
        /utf-8
        /W4
        /WX
        /external:anglebrackets
        /external:W0
        /wd4324
        /permissive-
        /Zc:__cplusplus
        /EHsc
        /MP
    )
    target_compile_definitions(yr_compiler_options INTERFACE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
else()
    target_compile_options(yr_compiler_options INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endif()
