# Phase G2-b: asset hot reload core (debounce, content hash, reverse dependency DAG, worker build,
# frame-boundary commit). Knows nothing about shaders or the GPU: that glue lives in yr_runtime.
add_library(yr_hot_reload STATIC src/hot_reloader.cpp)
add_library(yr::hot_reload ALIAS yr_hot_reload)
target_include_directories(yr_hot_reload PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_hot_reload PUBLIC yr::core yr_compiler_options)
