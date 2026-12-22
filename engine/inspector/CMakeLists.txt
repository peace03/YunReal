# Item 229 (Phase F3-A): real-time engine subsystem inspector (SubsystemBrowser MIT pattern).
# Layer 1: depends only on yr_core (glaze PRIVATE). Zero per-frame cost; snapshots on demand only.
file(GLOB_RECURSE YR_INSPECTOR_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_inspector STATIC ${YR_INSPECTOR_SOURCES})
add_library(yr::inspector ALIAS yr_inspector)

target_include_directories(yr_inspector PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_inspector
    PUBLIC
        yr::core
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
