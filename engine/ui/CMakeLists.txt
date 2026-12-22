# Item 235 (Phase G1-b): Frontend UI subsystem (IUIBackend + RmlUi 6.3 MIT + MSDF + Localization QA).
# Layer 2: public interface depends only on yr_core and yr_rhi (zero RmlUi headers in public API).
# RmlUi 6.3 is built with RMLUI_FONT_ENGINE=none (zero FreeType dependency); yr_ui connects
# directly to yr::asset::build_msdf_atlas + stb_truetype (all MIT).
file(GLOB_RECURSE YR_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_ui STATIC ${YR_UI_SOURCES})
add_library(yr::ui ALIAS yr_ui)

target_include_directories(yr_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_ui
    PUBLIC
        yr::core
        yr::rhi
        yr_compiler_options
    PRIVATE
        yr::asset
        RmlUi::RmlUi
        glaze::glaze
        stb::stb
)
