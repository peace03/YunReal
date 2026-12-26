# Item 235 (Phase G1-b): Game Flow screen Push/Pop stack, delta save slots, settings,
# and atomic input+audio snapshot transactions.
# Layer 3: depends on yr_core, yr_platform, yr_ecs, yr_audio, yr_ui (IUIBackend only).
file(GLOB_RECURSE YR_FLOW_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_flow STATIC ${YR_FLOW_SOURCES})
add_library(yr::flow ALIAS yr_flow)

target_include_directories(yr_flow PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_flow
    PUBLIC
        yr::core
        yr::camera
        yr::platform
        yr::ecs
        yr::audio
        yr::ui
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
