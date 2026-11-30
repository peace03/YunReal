# 01. C++23 Coding Standards & AI-Friendly Discipline

YunReal rejects "Unreal C++ Hell" (macro soup, header tools, brittle OOP hierarchies) in favor of modern, predictable, locally readable C++23.

## Compiler & Build Baseline
- **Standard**: C++23 (`cxx_std_23`, `/std:c++latest` on MSVC when required by `<expected>`/`Glaze` reflection).
- **Encoding & Windows Hygiene**: Always compile with `/utf-8`, `/W4`, `/permissive-`, `/Zc:__cplusplus`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`.
- **Warnings**: Engine targets (`yr_*`) must compile with zero warnings under `/W4`.

## Error Handling & Safety Rules
1. **No throwing across YunReal APIs**: Every fallible `yr_*` engine function returns `yr::Result<T>` (`std::expected<T, yr::Error>`).
   - *Note*: Compiler exceptions (`/EHsc`) remain enabled globally because `Catch2`, `Glaze`, `Taskflow`, `fastgltf`, and `spdlog` may use standard exceptions internally. Wrap third-party call boundaries cleanly into `yr::Result<T>`.
2. **No RTTI dependency**: Never rely on `dynamic_cast` or `typeid` in engine architecture; use `yr::Handle<Tag>`, `std::variant`, or Glaze/Flecs compile-time/static type IDs.
3. **Generational Handles (`yr::Handle<Tag>`)**: GPU resources, meshes, materials, and script instances are passed by 64-bit generational handle (`index` + `generation`), never raw owning pointers.
4. **Explicit Lifetimes & Dependencies**: Pass references/interfaces via constructors or `Desc` structs; forbid hidden global mutable singletons.
5. **File Size & Locality**: Target `< 400` lines per source/header file so AI agents can inspect or edit a file in one focused read without context overflow.

## Reflection & Canonical Data Sync (`Glaze` + `Flecs`)
- Data components (`yr::Transform`, `yr::Camera`, `yr::DirectionalLight`, `yr::FrameReport`, etc.) MUST remain **C++23 aggregate structs** (public fields with default member initializers, no user-declared constructors, no private members).
- Keeping structs as aggregates lets **Glaze** automatically:
  1. Serialize/deserialize UTF-8 JSON with zero macros.
  2. Generate JSON Schemas (`glz::write_json_schema<T>()`) straight from C++ types.
  3. Apply RFC 6902 JSON Patch and JSON Pointer queries.
- `yr_ecs` registers those same fields into `Flecs` reflection for runtime queries and Flecs JSON world dumps.

## Formatting & Naming
- Enforced by `.clang-format` and `.clang-tidy`:
  - Namespaces: `yr` (nested lowercase, e.g., `yr::rhi`, `yr::ecs`)
  - Types/Enums/Structs/Classes: `PascalCase` (`RenderGraph`, `ErrorCode::InvalidArgument`)
  - Functions/Variables/Fields: `snake_case` (private class data members end with `_`)
  - Header include guards: `#pragma once`
  - Public header paths: `#include "yunreal/<module>/<file>.hpp"`
