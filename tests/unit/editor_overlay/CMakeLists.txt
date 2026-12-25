add_executable(yr_editor_overlay_tests
    test_editor_overlay.cpp
    test_overlay_layout.cpp
)

target_link_libraries(yr_editor_overlay_tests
    PRIVATE
        yr::editor_overlay
        yr::runtime
        yr::prefab
        yr::inspector
        yr::asset
        Catch2::Catch2WithMain
        yr_compiler_options
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_editor_overlay_tests)
else()
    include(Catch)
    catch_discover_tests(yr_editor_overlay_tests)
endif()
