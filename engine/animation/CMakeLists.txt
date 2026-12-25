file(GLOB_RECURSE YR_ANIMATION_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_animation STATIC ${YR_ANIMATION_SOURCES})
add_library(yr::animation ALIAS yr_animation)

target_include_directories(yr_animation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_animation
    PUBLIC
        yr::core
        yr::ecs
        yr_compiler_options
    PRIVATE
        yr::asset
        glaze::glaze
        ozz_animation
        ozz_animation_offline
        ozz_base
        fastgltf::fastgltf
)
