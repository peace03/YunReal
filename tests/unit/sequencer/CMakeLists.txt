# Item 239 (Phase G2-c): trigger volumes, sequence evaluation, playback / skip rules.
add_executable(yr_sequencer_tests
    test_trigger_volume.cpp
    test_sequence.cpp
    test_sequence_player.cpp
)

target_link_libraries(yr_sequencer_tests
    PRIVATE
        yr::sequencer
        yr::core
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_sequencer_tests)
