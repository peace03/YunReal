add_executable(yr_ui_tests
    test_ui.cpp
)

target_link_libraries(yr_ui_tests
    PRIVATE
        yr::ui
        yr::rhi
        yr::asset
        Catch2::Catch2WithMain
        yr_compiler_options
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_ui_tests)
else()
    include(Catch)
    catch_discover_tests(yr_ui_tests)
endif()
