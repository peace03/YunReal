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

    if(TARGET yr::runtime)
        add_executable(yr_phase4_e2e_tests
            test_phase4_e2e.cpp
        )

        target_link_libraries(yr_phase4_e2e_tests
            PRIVATE
                yr::runtime
                yr::ai_bridge
                yr::core
                Catch2::Catch2WithMain
                yr_compiler_options
        )

        if(TARGET yunreal_player)
            add_dependencies(yr_phase4_e2e_tests yunreal_player)
            target_compile_definitions(yr_phase4_e2e_tests
                PRIVATE
                    YR_PHASE4_PLAYER_EXE="$<TARGET_FILE:yunreal_player>"
            )
        endif()

        if(MSVC)
            # Glaze scene reflection (item 196: three more components) overflows the COFF section count in Debug (C1128).
            set_source_files_properties(test_phase4_e2e.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
        endif()

        catch_discover_tests(yr_phase4_e2e_tests)
    endif()

    if(TARGET yunreal_player AND TARGET yunreal_cli AND TARGET yr::runtime AND TARGET yr::script AND TARGET yr::ui)
        add_executable(yr_external_project_e2e_tests
            test_external_project_e2e.cpp
        )

        target_link_libraries(yr_external_project_e2e_tests
            PRIVATE
                yr::ai_bridge
                yr::core
                yr::ecs
                yr::platform
                yr::script
                yr::ui
                Catch2::Catch2WithMain
                yr_compiler_options
        )

        add_dependencies(yr_external_project_e2e_tests yunreal_player yunreal_cli)
        target_compile_definitions(yr_external_project_e2e_tests
            PRIVATE
                YR_EXTPROJ_PLAYER_EXE="$<TARGET_FILE:yunreal_player>"
                YR_EXTPROJ_CLI_EXE="$<TARGET_FILE:yunreal_cli>"
                YR_EXTPROJ_ENGINE_ROOT="${CMAKE_SOURCE_DIR}"
        )

        catch_discover_tests(yr_external_project_e2e_tests)
    endif()
endif()
