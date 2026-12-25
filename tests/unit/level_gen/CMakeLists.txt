add_executable(yr_level_gen_tests
    test_level_gen.cpp
    test_trim_level.cpp
)

target_link_libraries(yr_level_gen_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::level_gen
        Catch2::Catch2WithMain
        yr_compiler_options
)
target_compile_definitions(yr_level_gen_tests PRIVATE
    YR_TRIM_SHEETS_DIR="${PROJECT_SOURCE_DIR}/samples/trim_sheets")

if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    target_link_libraries(yr_level_gen_tests
        PRIVATE
            yr::physics
            yr::navigation
            yr::ai
    )
    target_compile_definitions(yr_level_gen_tests PRIVATE YR_LEVEL_GEN_TEST_PHASE3=1)
endif()

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_level_gen_tests)
else()
    include(Catch)
    catch_discover_tests(yr_level_gen_tests)
endif()
