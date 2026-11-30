# 02. Thin RHI, Slang Shaders & Declarative Render Graph

## 1. `yr_rhi`: Thin Facade over NVIDIA `NVRHI` + `vk-bootstrap`
- **Primary Backend**: Vulkan 1.4 (via `vk-bootstrap` + `nvrhi::vulkan::createDevice`) on Windows (`RTX 3060 Ti`).
- **Secondary Compatibility**: NVRHI makes adding a DirectX 12 Ultimate backend localized exclusively inside `engine/rhi/`.
- **Headless Mode First-Class**: `RhiDeviceDesc::headless = true` creates a `VkInstance` and `VkDevice` without any WSI/swapchain (`VK_KHR_surface`) extensions, enabling instantaneous offscreen GPU rendering inside CLI/MCP/CI tests.
- **Required GPU Features**:
  - Timeline Semaphores & Dynamic Rendering (Vulkan 1.3+)
  - Bindless Descriptor Table (`VK_EXT_descriptor_indexing`)
  - Buffer Device Address (`VK_KHR_buffer_device_address`)
  - Timestamp Queries (per-pass GPU profiling in milliseconds)
  - Tier 3 Optional Queries: `VK_EXT_mesh_shader` (Meshlets) and `VK_KHR_ray_query` + `VK_KHR_acceleration_structure` (Hardware RT).
- **Validation Gate**: Debug builds enable Vulkan Validation Layers by default (`RhiDeviceDesc::enable_validation = true`). Zero validation errors or warnings is a mandatory merge gate.

## 2. Slang Shading Pipeline (`shaders/` + `yr_asset`)
- **Language**: Slang (`slangc` + `libslang` runtime API).
- **Why Slang**: Clean module imports (`import common.pbr;`), generics/interfaces, cross-compilation to SPIR-V (Vulkan) and DXIL (DX12), and full parameter reflection.
- **Reflection Sync**: Compiling a `.slang` shader extracts uniform/push-constant/resource bindings into JSON reflection data, automatically validating material parameter compatibility with `.yun.mat.json`.
- **Hot-Reload**: File watcher triggers incremental Slang compilation; compilation diagnostics return structured `{ file, line, column, severity, message }` JSON to both the editor and AI Bridge (`shader.recompile`).

## 3. Declarative Render Graph (`yr_rdg`)
- Render pipelines can be inspected and composed declaratively via `.yun.rdg.json` or the C++ `RenderGraphBuilder` API.
- **Responsibilities**:
  1. Topological pass sorting & dead-pass culling (especially useful when capturing specific AOVs).
  2. Automatic NVRHI resource state transitions (`setResourceStates` / barriers).
  3. **Transient Resource Aliasing**: Non-overlapping render targets share VRAM heaps to keep peak memory lean on 8 GB GPUs like the RTX 3060 Ti.
  4. **Built-in AOV Export Hooks**: Any pass output (`gbuffer_albedo`, `gbuffer_normal`, `depth`, `hdr_lit`, `meshlet_vis`, `overdraw_heat`, `final_ldr`) can be read back to CPU PNG/EXR cleanly via staging buffers.
  5. **Graph Export**: Emits pass topology + GPU timings + VRAM usage per pass to `yr::FrameReport`.

## 4. AAA Rendering Progression
- **Tier 1 (Phase 1)**: Headless/Windowed PBR G-Buffer/Forward+, glTF 2.0 Metallic-Roughness, Directional + Point Lights, Multi-AOV export, Timestamp Profiler.
- **Tier 2 (Phase 2)**: Full Deferred PBR + Image-Based Lighting (Prefiltered Env/Irradiance/BRDF LUT), Cascaded Shadow Maps (CSM + PCSS), Ground-Truth Ambient Occlusion (GTAO), Procedural Sky & Aerial Perspective, Froxel Volumetric Fog, Temporal Anti-Aliasing (TAA), Bloom, AgX Filmic Tonemapping.
- **Tier 3 (Phase 3)**: `meshoptimizer` Meshlets + Two-Pass GPU Hi-Z Occlusion Culling + `VK_EXT_mesh_shader` (`dispatchMesh`), plus `VK_KHR_ray_query` Hardware Ray-Traced Shadows, Reflections, and Hybrid Diffuse GI.
