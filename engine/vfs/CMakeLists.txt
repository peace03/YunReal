add_library(yr_vfs STATIC
    src/asset_cooker.cpp
    src/compression_gdeflate.cpp
    src/compression_zstd.cpp
    src/gpu_gdeflate.cpp
    src/pak_crypto.cpp
    src/pak_vfs.cpp
    src/release_gate.cpp
)
add_library(yr::vfs ALIAS yr_vfs)

target_include_directories(yr_vfs
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_vfs
    PUBLIC
        yr::core
        yr::rhi
        glaze::glaze
        yr_compiler_options
    PRIVATE
        libzstd_static
        yr::libdeflate_gdeflate
        yr::monocypher
)

if(WIN32)
    # BCryptGenRandom for CSPRNG key generation (zero private keys committed).
    target_link_libraries(yr_vfs PRIVATE bcrypt)
endif()
