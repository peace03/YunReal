# Item 215 (Phase E5): yr_audio_gen (YR_ENABLE_AUDIO_GEN only): WAV gate, WAV I/O, procedural SFX,
# G2P rules on an inline lexicon, the gated generation loop and, when the Kokoro files are already in
# the model cache (no download in tests), an end-to-end TTS check.
file(GLOB YR_AUDIO_GEN_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_audio_gen_tests ${YR_AUDIO_GEN_TEST_SOURCES})

target_link_libraries(yr_audio_gen_tests
    PRIVATE
        yr::audio_gen
        yr::audio
        yr::core
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_audio_gen_tests)
