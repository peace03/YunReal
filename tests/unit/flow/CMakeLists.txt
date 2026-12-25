add_executable(yr_flow_tests
    test_flow.cpp
    test_flow_layout.cpp
)

target_link_libraries(yr_flow_tests
    PRIVATE
        yr::flow
        yr::ui
        yr::ecs
        yr::audio
        yr::platform
        Catch2::Catch2WithMain
        yr_compiler_options
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_flow_tests)
else()
    include(Catch)
    catch_discover_tests(yr_flow_tests)
endif()
