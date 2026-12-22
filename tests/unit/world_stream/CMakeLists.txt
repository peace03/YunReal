add_executable(yr_world_stream_tests
    test_world_stream.cpp
)

target_link_libraries(yr_world_stream_tests
    PRIVATE
        yr::core
        yr::rhi
        yr::world_stream
        Catch2::Catch2WithMain
        yr_compiler_options
)
target_include_directories(yr_world_stream_tests PRIVATE "${CMAKE_SOURCE_DIR}/engine/rhi/src")

catch_discover_tests(yr_world_stream_tests)
