add_executable(yr_vfs_tests
    test_vfs_pak.cpp
)

target_link_libraries(yr_vfs_tests
    PRIVATE
        yr::vfs
        yr::asset
        yr::rhi
        yr::core
        Catch2::Catch2WithMain
        yr_compiler_options
)

target_compile_definitions(yr_vfs_tests PRIVATE
    YR_REPO_ROOT="${PROJECT_SOURCE_DIR}"
    YR_CMAKE_COMMAND="${CMAKE_COMMAND}"
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_vfs_tests)
else()
    include(Catch)
    catch_discover_tests(yr_vfs_tests)
endif()
