file(GLOB_RECURSE YR_ANIM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_anim STATIC ${YR_ANIM_SOURCES})
add_library(yr::anim ALIAS yr_anim)

target_include_directories(yr_anim PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_anim
    PUBLIC
        yr::core
        yr::ecs
        yr::animation
        yr_compiler_options
    PRIVATE
        ozz_animation
        ozz_animation_offline
        ozz_base
        glaze::glaze
)
