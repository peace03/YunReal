file(GLOB_RECURSE YR_SCENE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_library(yr_scene STATIC ${YR_SCENE_SOURCES})
add_library(yr::scene ALIAS yr_scene)

target_include_directories(yr_scene
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_scene
    PUBLIC
        yr::core
        yr::platform
        yr::ecs
        glaze::glaze
        yr_compiler_options
)

if(MSVC)
    # Reflection over every scene component passes the default section limit of a debug object (Phase J-4).
    set_source_files_properties(src/prefab_loader.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
endif()
