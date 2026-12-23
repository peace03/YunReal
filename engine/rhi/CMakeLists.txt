add_library(yr_rhi STATIC
    src/rhi_command_list_ext_vk.cpp
    src/rhi_compute_journal_vk.cpp
    src/rhi_command_list_vk.cpp
    src/rhi_device_ext_vk.cpp
    src/rhi_device_fault_vk.cpp
    src/rhi_gpu_diag_vk.cpp
    src/rhi_hot_swap_vk.cpp
    src/rhi_device_vk.cpp
    src/rhi_native_vk.cpp
    src/rhi_pipeline_cache_vk.cpp
    src/rhi_readback_vk.cpp
    src/rhi_swapchain_vk.cpp
)
add_library(yr::rhi ALIAS yr_rhi)

target_include_directories(yr_rhi
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_rhi
    PUBLIC
        yr::core
        yr::platform
        yr::crash
        yr_compiler_options
    PRIVATE
        nvrhi
        nvrhi_vk
        vk-bootstrap::vk-bootstrap
        Vulkan::Headers
        Vulkan::Vulkan
)
