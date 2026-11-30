# YunReal Engine — Agent Rules & Project Guidelines

This file applies to all AI agents (`Antigravity`, `Codex`, `Claude`, subagents, and Orca Orchestration workers) operating in `YunReal`.

## 1. Language Policy (Mandatory)

- **Internal Work = English**:
  - Write ALL source code, identifiers, comments, docstrings, architecture docs, ADRs, schemas, tests, git commit messages, internal plans, task specs, and inter-agent orchestration messages in **English**.
- **User-Facing Output = Korean (무조건 한글)**:
  - Write ALL replies, explanations, progress updates, questions, summaries, and final reports presented to the user in **Korean**.
  - Preserve exact file paths, code identifiers, CLI commands, and standard technical terms where appropriate, while keeping prose and explanations in natural Korean.

## 2. Architecture & Build Reference

- Overview & Layering: `docs/architecture/00-overview.md`
- Library Stack ADR: `docs/adr/0001-library-stack.md`
- C++23 Standards: `docs/architecture/01-cpp23-standards.md`
- RHI & Render Graph: `docs/architecture/02-rhi-and-render-graph.md`
- ECS & Scene Schemas: `docs/architecture/03-ecs-and-scene-schema.md`
- Scripting & Hot-Reload: `docs/architecture/04-scripting-and-hotreload.md`
- AI Bridge & MCP: `docs/architecture/05-ai-bridge-and-mcp.md`
- Orchestration DAG: `docs/architecture/06-orchestration-dag.md`

### Standard Build & Test Command

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
```

- Shared CPM source cache defaults to `%LOCALAPPDATA%\YunReal\cpm-cache`.
- Do not modify HKLM Windows registry keys; `scripts/build.ps1` provides a process-scoped `VK_ICD_FILENAMES` fallback when Vulkan Loader registry lookup needs it.

## 3. Core Engineering Constraints

- **Unidirectional Dependencies (Layer 4 -> Layer 0)**: Lower layers must never include headers or link targets from higher layers (`yr_core` is Layer 0; `yr_platform`, `yr_rhi`, `yr_ecs` are Layer 1; `yr_asset`, `yr_render`, `yr_physics`, `yr_animation`, `yr_audio` are Layer 2; `yr_scene`, `yr_script` are Layer 3; `yr_ai_bridge`, `yr_runtime`, `apps/*` are Layer 4).
- **C++23 Discipline**:
  - Compile cleanly with zero warnings under MSVC `/W4 /WX` and `/utf-8`.
  - Fallible `yr_*` engine APIs return `yr::Result<T>` (`std::expected<T, yr::Error>`) instead of throwing exceptions across YunReal boundaries.
  - Keep `Flecs` / `Glaze` reflected components and report structs as C++23 aggregate structs (public members, default member initializers, no user-declared constructors) so JSON serialization and `glz::write_json_schema<T>()` stay automatic.
  - Use generational `yr::Handle<Tag>` instead of raw owning pointers for GPU/asset handles; keep files concise and modular (target `< 400` lines).
- **Orca Orchestration Ownership**:
  - Workers in child worktrees must edit ONLY the files/directories explicitly assigned in their task spec.
  - Public contract headers (`engine/*/include/yunreal/...`) and root CMake files remain Coordinator-owned unless explicitly unlocked.
