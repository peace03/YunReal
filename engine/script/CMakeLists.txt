file(GLOB_RECURSE YR_SCRIPT_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_library(yr_script STATIC ${YR_SCRIPT_SOURCES})
add_library(yr::script ALIAS yr_script)

target_include_directories(yr_script
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_script
    PUBLIC
        yr::core
        yr::platform
        yr::ecs
        glaze::glaze
        yr_compiler_options
    PRIVATE
        qjs
        Luau.VM
        Luau.Compiler
)
