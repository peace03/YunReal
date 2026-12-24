add_library(yr_ai_bridge STATIC
    src/image_diff.cpp
    src/mcp_anim_io.cpp
    src/mcp_anim_tools.cpp
    src/mcp_batch_tool.cpp
    src/mcp_asset_condition.cpp
    src/mcp_asset_generated.cpp
    src/mcp_asset_import.cpp
    src/mcp_asset_material.cpp
    src/mcp_asset_tools.cpp
    src/mcp_audio_tools.cpp
    src/mcp_asset_validation.cpp
    src/mcp_frame_qa_tool.cpp
    src/mcp_look_tools.cpp
    src/mcp_meta_tools.cpp
    src/look_live.cpp
    src/qa_gate.cpp
    src/mcp_default_tools.cpp
    src/mcp_mesh_tools.cpp
    src/mcp_polyhaven_tools.cpp
    src/mcp_mesh_quality.cpp
    src/mcp_rig_tools.cpp
    src/mcp_rig_auto_tool.cpp
    src/mcp_character_condition_tool.cpp
    src/mcp_shape_diff_tool.cpp
    src/mcp_terrain_tools.cpp
    src/mcp_e1_tools.cpp
    src/mcp_e4_tools.cpp
    src/mcp_server.cpp
    src/review_pack.cpp
)
add_library(yr::ai_bridge ALIAS yr_ai_bridge)

target_include_directories(yr_ai_bridge
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_ai_bridge
    PUBLIC
        yr::core
        yr::ecs
        yr::asset
        yr::scene
        glaze::glaze
        yr_compiler_options
    PRIVATE
        yr::animation
        yr::audio
)

# Item 215 (Phase E5): audio generation tools only when yr_audio_gen is built (YR_ENABLE_AUDIO_GEN).
if(TARGET yr::audio_gen)
    target_sources(yr_ai_bridge PRIVATE src/mcp_audio_gen_tools.cpp src/mcp_audio_gen_v2_tools.cpp
        src/mcp_audio_vocal_tool.cpp)
    target_link_libraries(yr_ai_bridge PRIVATE yr::audio_gen)
endif()

if(YR_ENABLE_FLIP AND TARGET nvflip::flip)
    target_link_libraries(yr_ai_bridge PRIVATE nvflip::flip)
    target_compile_definitions(yr_ai_bridge PRIVATE YR_HAS_NVIDIA_FLIP=1)
endif()
