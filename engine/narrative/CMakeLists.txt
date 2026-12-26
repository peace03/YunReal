# Item 208 (Phase D1-d): narrative and direction (yr_narrative). Layer 2, pure logic: clue /
# deduction DAG (JSON source of truth, Ink-compatible export), Blackboard hint escalation, priority
# stack camera director (collision via callbacks), greybox telemetry accumulators. ECS / physics /
# MCP glue lives in yr_runtime.
file(GLOB_RECURSE YR_NARRATIVE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_narrative STATIC ${YR_NARRATIVE_SOURCES})
add_library(yr::narrative ALIAS yr_narrative)

target_include_directories(yr_narrative PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_narrative
    PUBLIC
        yr::camera
        yr::core
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
