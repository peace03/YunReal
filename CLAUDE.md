# YunReal Engine — Claude Agent Guide

Read and follow [AGENTS.md](AGENTS.md) as the canonical project rulebook.

## Mandatory Language Policy

- **Internal Work = English**: Write all code, comments, docs, schemas, tests, commits, plans, review notes, and inter-agent messages in **English**.
- **User-Facing Output = Korean (무조건 한글)**: Always write every message, report, question, or summary shown directly to the user in **Korean**.

## Engineering Checklist

- Respect strict Layer 4 -> Layer 0 unidirectional dependencies (`docs/architecture/00-overview.md`).
- Enforce zero-warning C++23 (`/W4 /WX`, `/utf-8`), `yr::Result<T>` (`std::expected`) error handling, generational `yr::Handle<Tag>`, and C++23 aggregate structs for Glaze/Flecs components.
- Verify changes with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`.
