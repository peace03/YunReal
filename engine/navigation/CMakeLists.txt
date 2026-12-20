# Item 196 (Phase C3): tiled Recast/Detour navigation mesh with dynamic obstacle tile rebuilds and
# crowd avoidance (RVO2 ORCA / DetourCrowd). Layer 2: depends only on yr_core.
file(GLOB_RECURSE YR_NAVIGATION_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_navigation STATIC ${YR_NAVIGATION_SOURCES})
add_library(yr::navigation ALIAS yr_navigation)

target_include_directories(yr_navigation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_navigation
    PUBLIC
        yr::core
        yr_compiler_options
    PRIVATE
        yr_recast
        yr_rvo2
)
