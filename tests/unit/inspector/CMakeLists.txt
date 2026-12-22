add_executable(yr_inspector_tests
    test_inspector.cpp
)

target_link_libraries(yr_inspector_tests
    PRIVATE
        yr::core
        yr::inspector
        Catch2::Catch2WithMain
        yr_compiler_options
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_inspector_tests)
else()
    include(Catch)
    catch_discover_tests(yr_inspector_tests)
endif()
