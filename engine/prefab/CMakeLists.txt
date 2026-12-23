add_library(yr_prefab STATIC
    src/prefab_guid.cpp
    src/prefab_ecs_sync.cpp
    src/prefab_registry.cpp
    src/command_stack.cpp
    src/schema_validator.cpp
)
add_library(yr::prefab ALIAS yr_prefab)

target_include_directories(yr_prefab
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_prefab
    PUBLIC
        yr::core
        yr::ecs
    PRIVATE
        glaze::glaze
        yr_compiler_options
)

if(MSVC)
    # Glaze reflection of SceneComponents exceeds default COFF section count in Debug (C1128).
    set_source_files_properties(src/prefab_ecs_sync.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
endif()
