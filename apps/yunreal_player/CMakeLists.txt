add_executable(yunreal_player
    src/main.cpp
)

target_link_libraries(yunreal_player
    PRIVATE
        yr::runtime
        yr_compiler_options
)
