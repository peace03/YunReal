# Item 221 (Phase F2-a): yr_coro scheduler and yr_facial (clips, player, shapes, viseme bake).
file(GLOB_RECURSE YR_CORO_FACIAL_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_coro_facial_tests ${YR_CORO_FACIAL_TEST_SOURCES})

target_compile_definitions(yr_coro_facial_tests PRIVATE
    YR_F2A_CHARACTER_GLB="${PROJECT_SOURCE_DIR}/samples/skyline42/characters/skyline_android.glb"
    YR_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/samples")

target_link_libraries(yr_coro_facial_tests
    PRIVATE
        yr::coro
        yr::facial
        yr::core
        Catch2::Catch2WithMain
        yr_compiler_options
)
if(TARGET yr::animation)
    target_link_libraries(yr_coro_facial_tests PRIVATE yr::animation)
    target_compile_definitions(yr_coro_facial_tests PRIVATE YR_F2A_HAS_ANIMATION=1)
endif()

if(TARGET yr::runtime)
    target_link_libraries(yr_coro_facial_tests PRIVATE yr::runtime yr::render_skin yr::rhi)
    target_compile_definitions(yr_coro_facial_tests PRIVATE YR_F2A_HAS_RUNTIME=1)
endif()

catch_discover_tests(yr_coro_facial_tests)
