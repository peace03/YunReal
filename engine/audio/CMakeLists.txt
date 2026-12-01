file(GLOB_RECURSE YR_AUDIO_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_audio STATIC ${YR_AUDIO_SOURCES})
add_library(yr::audio ALIAS yr_audio)

target_include_directories(yr_audio PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_audio
    PUBLIC
        yr::core
        yr::ecs
        yr_compiler_options
    PRIVATE
        miniaudio::miniaudio
)
