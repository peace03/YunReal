add_executable(yr_phase2_e2e_tests
    test_phase2_e2e.cpp
)

target_link_libraries(yr_phase2_e2e_tests
    PRIVATE
        yr::core
        yr::platform
        yr::rhi
        yr::ecs
        yr::asset
        yr::render
        yr::scene
        yr::script
        yr::ai_bridge
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_phase2_e2e_tests)

if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    add_executable(yr_phase3_e2e_tests
        test_phase3_e2e.cpp
    )

    target_link_libraries(yr_phase3_e2e_tests
        PRIVATE
            yr::core
            yr::platform
            yr::rhi
            yr::ecs
            yr::asset
            yr::render
            yr::physics
            yr::audio
            yr::animation
            yr::ai_bridge
            Catch2::Catch2WithMain
            yr_compiler_options
    )

    catch_discover_tests(yr_phase3_e2e_tests)
endif()
