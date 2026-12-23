add_executable(yr_prefab_tests
    test_prefab.cpp
)

target_link_libraries(yr_prefab_tests
    PRIVATE
        yr::prefab
        yr::ecs
        Catch2::Catch2WithMain
        yr_compiler_options
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_prefab_tests)
else()
    include(Catch)
    catch_discover_tests(yr_prefab_tests)
endif()
