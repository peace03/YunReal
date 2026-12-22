# Item 221 (Phase F2-a): C++23 coroutine tasks and the game-thread scheduler (latent waits, async
# jobs, cancellation, owner lifetime). Layer 1: depends only on yr_core (Taskflow job system).
file(GLOB_RECURSE YR_CORO_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_coro STATIC ${YR_CORO_SOURCES})
add_library(yr::coro ALIAS yr_coro)

target_include_directories(yr_coro PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_coro
    PUBLIC
        yr::core
        yr_compiler_options
)
