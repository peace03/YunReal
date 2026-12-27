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
- **검증 레이어가 실제로 켜졌는지 (거짓 음성 방지)**: vk-bootstrap은 로더가 찾지 못한 검증 레이어를 조용히 빼므로, 레이어 없이 돈 실행의 `validation_errors: 0`은 아무것도 증명하지 않습니다.
  - `scripts/vulkan_env.ps1`(`build.ps1`·`run.ps1`이 dot-source)은 관리자 권한 없이 사용자 폴더에 푼 SDK(`%LOCALAPPDATA%\YunReal\VulkanSDK\<버전>`)처럼 레지스트리(`ExplicitLayers`)에 없는 SDK의 `Bin`을 `VK_ADD_LAYER_PATH` 앞에 붙이고(기존 값 유지, 프로세스 범위), 레이어 매니페스트가 있으면 `YR_REQUIRE_VALIDATION_LAYER=1`을 켭니다.
  - 엔진은 검증을 요청했는데 `VK_LAYER_KHRONOS_validation`이 없으면 경고 로그를 남기고 `IRhiDevice::validation_layer_active() == false`를 보고합니다. 이 값은 `FrameReport.validation_layer_active`(MCP `render.profile_frame`·`frame_report.json`), `yunreal_cli render` 출력, 플레이어 헤드리스 요약에 `validation_errors` 옆으로 실립니다. **`validation_errors: 0`은 `validation_layer_active: true`일 때만 통과로 봅니다.**
  - `YR_REQUIRE_VALIDATION_LAYER=1`이면 `yr_rhi_tests "[rhi][device]"`가 레이어 활성까지 요구하므로, 레이어가 빠진 전체 시험 실행은 실패합니다.
  - 확인 방법: `powershell -ExecutionPolicy Bypass -File scripts/check_validation_layer.ps1` 가 (1) `vulkaninfo --summary` 레이어 목록, (2) `VK_LOADER_DEBUG=layer` 로더 로그의 `Insert instance layer "VK_LAYER_KHRONOS_validation"` 줄, (3) 엔진 보고(`validation_layer_active`), (4) 음성 대조(`VK_LOADER_LAYERS_DISABLE=VK_LAYER_KHRONOS_validation`이면 같은 시험이 실패하고 경고가 찍힘)를 차례로 확인합니다. 헤드리스 장치 생성 몇 초만 GPU를 씁니다. 수동으로는 `$env:VK_LOADER_DEBUG = "layer"`를 켜고 실행해 로더 로그를 보면 됩니다.

## 2. Slang Shading Pipeline (`shaders/` + `yr_asset`)
- **Language**: Slang (`slangc` + `libslang` runtime API).
- **Why Slang**: Clean module imports (`import common.pbr;`), generics/interfaces, cross-compilation to SPIR-V (Vulkan) and DXIL (DX12), and full parameter reflection.
- **Reflection Sync**: Compiling a `.slang` shader extracts uniform/push-constant/resource bindings into JSON reflection data, automatically validating material parameter compatibility with `.yun.mat.json`.
- **Hot-Reload**: File watcher triggers incremental Slang compilation; compilation diagnostics return structured `{ file, line, column, severity, message }` JSON to both the editor and AI Bridge (`shader.recompile`).
- **SPIR-V 디스크 캐시** (`shader_compiler.cpp`): `IShaderCompiler::compile` 결과(SPIR-V, 리플렉션, 진단)를 디스크에 둡니다. 다음 실행부터는 Slang 컴파일을 건너뛰고, 글로벌 세션도 첫 캐시 미스 때만 만듭니다.
  - 위치: `YR_SHADER_CACHE_DIR`가 있으면 그 폴더 하나만 씁니다(`off`·`0`이면 끔). 없으면 새 항목은 `%LOCALAPPDATA%/YunReal/shader-cache`에 씁니다. exe 옆 `shader-cache` 폴더는 읽기만 합니다. 이 폴더는 `package.ps1`이 headless로 한 번 돌려 채워 함께 싣습니다. 그래서 설치 폴더가 읽기 전용이어도 됩니다.
  - 테스트: 모든 테스트 exe가 시작할 때 `YR_SHADER_CACHE_DIR=off`를 둡니다(`tests/support/no_user_shader_cache.cpp`). ctest로 돌리든 exe를 직접 돌리든 사용자 캐시를 쓰지 않습니다. 캐시 테스트는 임시 폴더를 넘깁니다.
  - 키: Slang 빌드 태그, 타깃·프로필·옵션, 엔트리, 정의, 소스 파일 이름, 소스 폴더 기준 상대 include 경로입니다. 명시 폴더와 배포 캐시의 키에는 절대 경로가 없어 다른 폴더나 PC에서도 맞습니다. 사용자 폴더의 키에는 소스 폴더 절대 경로를 더하므로, 엔진 체크아웃(워크트리) 여러 개가 서로의 항목을 덮어쓰지 않습니다.
  - 무효화: 세션 파일 시스템(`ISlangFileSystem` 래퍼)이 Slang의 모든 `loadFile`을 기록합니다.
    - 항목에는 Slang이 실제로 읽은 바이트의 해시와, 찾아봤지만 없던 경로(include 후보)를 함께 저장합니다.
    - 조회 때는 같은 경로들을 다시 읽어, 바이트가 모두 같고 없던 경로가 여전히 없어야 적중합니다.
    - 그래서 다음 경우에는 다시 컴파일하고 같은 항목을 덮어씁니다. 컴파일 중이나 뒤에 파일이 바뀐 경우(타임스탬프를 보존하는 복사 포함), 앞선 검색 경로의 하위 폴더에 같은 이름 파일이 새로 생겨 include를 가로채는 경우입니다.
  - 확신할 수 없으면 캐시를 쓰지 않습니다. 버전 없는 Slang 빌드, 소스 폴더 기준 상대 경로로 바꿀 수 없는 경로, 한 컴파일 안에서 같은 파일이 다른 바이트로 읽힌 경우, `use_cache=false`(임시 파일 소스)가 여기에 해당합니다.
  - 읽기 오류는 '없음'과 구분합니다. 경로가 없거나 폴더일 때만 '없음'으로 기록합니다. 접근 거부, 다른 프로세스의 잠금, I/O 오류는 Slang에 예전처럼 '찾지 못함'을 돌려주므로 include 해석은 그대로이고, 그 컴파일 결과만 저장하지 않습니다. 조회 때도 '없던 경로'가 읽기 오류를 내면 미스로 처리합니다.
  - 깨진 항목과 쓰기: 잘리거나 깨진 항목은 체크섬으로 걸러 다시 컴파일합니다. 쓰기는 임시 파일을 만든 뒤 `MoveFileExW(REPLACE_EXISTING)`로 원자적으로 교체합니다. 쓰기가 실패해도 컴파일 결과는 그대로 씁니다.
  - 디버그 정보: Slang이 이 파일 시스템을 쓰면 include 파일의 SPIR-V 디버그 문자열이 `이름:내용해시`가 됩니다. 메인 소스는 경로 그대로입니다. 실행 코드는 같으므로 렌더 결과에는 영향이 없습니다.
  - 배포 캐시와 경로: 패키징 PC 경로(사용자 이름)가 실리지 않도록 `package.ps1`은 dist를 빈 드라이브 문자에 `subst`한 뒤 실행해 채웁니다. 디버그 문자열과 진단에는 `Y:\shaders\...`만 남습니다. 빈 문자는 시스템 전체(논리 드라이브, `subst` 목록, WMI 로컬 디스크와 네트워크 연결)를 보고 고릅니다. `subst`가 실패하거나 매핑이 dist를 가리키지 않으면(다른 프로세스가 먼저 그 문자를 차지한 경우 등) 경고하고 캐시를 싣지 않습니다. 패키징은 계속합니다.
  - 한계: 오래된 항목을 지우는 정리 기능은 없습니다. 항목은 셰이더 변형 하나에 파일 하나이고, 내용이 바뀌면 같은 파일을 덮어씁니다.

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

## 5. 프레임 파이프라이닝과 리소스 수명 (Phase 4 이후)
- **비동기 제출**: `IRhiDevice::submit()`은 자기 제출만(타임라인 세마포어) 기다리는 동기 계약을 유지하고, 렌더링 경로는 `submit_async()`로 기다리지 않고 제출합니다. 런타임은 프레임 끝에서 직전 프레임만 기다려 최대 2프레임을 겹칩니다. 패스 타이밍은 제출 완료 후 해석되며(`take_pass_timings`), 일반 프레임은 1프레임 지연, `profile_frame`/`capture_aov`는 현재 프레임을 정확히 보고합니다.
- **`completed_submission_count` 규약**: 사용자 제출·`wait_idle` 시점에만 갱신됩니다. 한 커맨드 리스트를 기록하는 도중 값이 바뀌면 PBR/PostFX 상수 버퍼 링이 아직 제출 전인 리스트가 읽을 페이지를 덮어써 디바이스 로스트가 납니다.
- **업로드 배칭**: `upload_buffer`/`upload_texture`는 하나의 대기 리스트에 기록되고 다음 `submit`/`submit_async`/`readback`/`wait_idle` 직전에 한 번에 제출됩니다. 바인딩 세트는 (desc, layout) 키로 캐시됩니다. 드로우 103개짜리 씬에서 렌더 CPU 17.8ms → 1.75ms.
- **RDG 텍스처 풀**: `compile()`은 이전 컴파일의 물리 텍스처를 파괴하지 않고 키(형식·크기·용도)별 풀로 돌려보내 재사용합니다. 3회 컴파일 동안 안 쓰인 항목은 해제하고, 기준 해상도가 바뀌면 풀을 비웁니다(`RdgCompiledStats::pooled_reuses`).
- **GTAO**: `gtao` 텍스처는 절반 해상도이며 디퍼드 라이팅이 깊이 인지 업샘플로 합성합니다.
- **GPU 타이밍 측정 주의**: GPU는 유휴 시 클럭이 내려가 쉬던 상태의 첫 프레임이 2~3배 느리게 나옵니다(4K Sponza 18~21ms vs 정상 7.3ms). `profile_frame`은 측정 전에 파이프라인 프레임으로 GPU를 데웁니다.
- **노트북 GPU 클럭 상승(항목 180)**: CPU만 쓰는 씬 로드 뒤 RTX 3070 Laptop은 그래픽 클럭이 780 → 1305 MHz로 약 4초에 걸쳐 오르고, 경로 D 프레임 시간은 약 330프레임 동안 24 → 14 ms로 내려갑니다. 절대 p50을 잴 때는 `warmup_frames`를 600으로 두십시오(`scripts/perf_budgets/*.json`).
- **영속 파이프라인 캐시(항목 180)**: `RhiDeviceDesc::pipeline_cache_dir`가 있으면 장치 생성 때 `vk_<vendor>_<device>.yrpc`를 읽어 NVRHI의 `VkPipelineCache` 생성에 넣고(`vkCreatePipelineCache`를 동적 디스패처에서 잠시 가로챔), 장치 소멸·`save_pipeline_cache()` 때 `vkGetPipelineCacheData`로 다시 씁니다(임시 파일 + 이름 바꾸기). 파일은 자체 머리말(매직 `YRPSOC01`, 크기, FNV-1a 64)과 Vulkan 헤더(벤더·장치·`pipelineCacheUUID`)를 모두 맞춰야 쓰고, 아니면 빈 캐시로 시작합니다(드라이버 갱신 = 자동 무효화). 런타임 기본 경로는 `RuntimeConfig::pipeline_cache_dir` → `YR_PIPELINE_CACHE_DIR`(`off`/`0`은 끔) → `%LOCALAPPDATA%\YunReal\pipeline-cache`이고, 시험은 `tests/support/no_user_shader_cache.cpp`가 끕니다. 픽셀은 바뀌지 않습니다. 파이프라인 생성 시간·개수는 `RhiResourceStats`·`IRhiDevice::pipeline_create_counters()`로 셉니다.
- **컴퓨트·RT 파이프라인 저널(항목 236, 기본 꺼짐)**: `RhiDeviceDesc::compute_pipeline_journal`(런타임 `RuntimeConfig::compute_pipeline_journal`, 플레이어 `--compute-prewarm`)을 켜면 이번 세션이 만든 컴퓨트 파이프라인의 SPIR-V·바인딩·진입점을 `vk_<vendor>_<device>.yrcj`에 최대 512개 저장합니다. `prewarm_compute_pipelines()`를 워커에서 부르면 저널을 읽어 `VkPipelineCache`에 미리 컴파일하고, 실제 생성은 캐시 적중이 됩니다. 드라이버 갱신으로 `.yrpc`가 버려져도 저널은 남습니다. 이 엔진의 RT는 전부 인라인 레이 쿼리 컴퓨트라 같은 경로로 처리하며, 가속 구조 바인딩이 있는 항목은 `ray_tracing`으로 따로 셉니다. 손상된 파일은 통째로 버립니다.
- **`timeline_completed_value()`(항목 236)**: 그래픽스 큐 타임라인 세마포어의 현재 값을 바로 읽습니다. `completed_submission_count`(제출 때만 갱신, 상수 링 규약)와 달리 지연 파괴 판정 전용이며, 상수 링에 쓰면 안 됩니다.
- **기록 경로 힙 할당(항목 180)**: 드로·디스패치를 기록할 때 큰 상태(`GraphicsState`·`ComputeState`)는 리스트별 배열에 두고 `std::function`은 그 색인만 잡아 작은 버퍼에 들어갑니다. 휘발성 상수 버퍼 쓰기·재요구 목록은 리스트별 평면 배열의 범위이고, `build_binding_sets`의 바인딩 세트 설명·이전 세트 목록은 호출 사이에 재사용합니다. 경로 D D12의 프레임당 힙 할당이 약 11.5k → 6.3k가 됐습니다.

## 6. glTF 임포트
- 프리미티브마다 인덱스 범위·재질을 보관(`MeshAsset::submeshes`)하고 런타임은 프리미티브별로 드로우합니다. 텍스처(albedo/emissive sRGB, normal/MR 선형)는 전체 밉 체인으로 올리며, 디코딩은 워커 스레드에서 병렬로 합니다.
- `alphaMode: MASK`는 G-Buffer와 CSM 그림자 모두에서 알파 테스트됩니다. `.yun.mat.json`의 `alpha_mode`·`alpha_cutoff`·`uv_transform`이 메시 재질을 덮고(문서 03 "Material"), `PbrMaterialData::uv_transform`(아핀 2×3)은 메시 G-Buffer·CSM 마스크·반투명·식생 G-Buffer·식생 그림자·임포스터 베이크 셰이더가 `shaders/common/uv_transform.slang`으로 같은 방식으로 적용합니다. 식생 패스는 BLEND를 `PbrMaterialData::coverage_cutoff()`(0.5)로 알파 테스트하고, `is_transparent()`는 MASK면 기본 색 알파와 무관하게 거짓입니다.
- **시각·태양 위치**: `SkyAtmosphere.time_of_day_h >= 0`이면 `render::atmosphere::solar_direction()`(위도·연중 일·북쪽 방위)이 프레임 수집 단계(`runtime_frame.cpp`)에서 `DirectionalLight` 회전 대신 `PbrLightData::sun_direction`과 포스트 `sun_direction`을 정합니다. 그 뒤의 동적 하늘 태양 색(투과율)·CSM·안개·물·구름은 이 방향을 그대로 씁니다.
- **하늘·IBL 배율**: `PbrCameraData::sky_radiance_scale`(= `SkyAtmosphere.sky_intensity × sky_tint`)는 디퍼드 조명의 배경 픽셀, 포스트 스카이 패스의 절차·동적 하늘 배경, 물의 환경 반사에, `ibl_intensity`는 디퍼드·반투명의 IBL 확산·반사와 물의 환경 산란광에 곱합니다. 둘 다 노출 전(HDR) 값이며 기본 1이면 이전과 같습니다.
- **`TANGENT` 없는 프리미티브**: `TEXCOORD_0`이 있으면 UV 기준 탄젠트를 만듭니다(`generate_uv_tangents`, meshoptimizer의 MikkTSpace류 모서리별 탄젠트, glTF 규약: `B = cross(N, T) * w`가 이미지 위쪽 = 노멀 맵 녹색 +Y). 거울 UV 이음매에서는 정점을 나눕니다. UV가 없으면 이전처럼 법선에 직교하는 임의 벡터입니다. 적용한 프리미티브 수는 `SceneAsset::uv_tangent_primitives`.
- **`KHR_texture_transform`**: 렌더러는 `TEXCOORD_0`을 그대로 샘플하므로, 로더가 재질의 변환(offset·rotation·scale, 사양의 T·R·S)을 그 재질을 쓰는 프리미티브의 UV에 굽습니다(탄젠트 생성 전). 기본 색 텍스처의 변환을 쓰고, 다른 슬롯의 변환이 다르거나 `TEXCOORD_0` 아닌 좌표를 읽으면 `SceneAsset::warnings`에 남깁니다. 적용 수는 `texture_transform_primitives`.
- 기본 씬의 노드 변환은 노드 하나만 쓰는 메시의 정점에 구워 넣습니다. 여러 노드가 인스턴싱하는 메시는 로컬 공간을 유지하며, 런타임이 `(VB, IB, first_index, index_count, 재질)` 기준으로 그룹화해 `StructuredBuffer` + `SV_InstanceID`(베이스 오프셋은 상수 전달)로 `draw_indexed(instance_count = N)` 1회 GPU 인스턴싱 드로우로 배칭합니다.
- **환경맵(`settings.environment_hdri`)**: 씬 설정에 `.hdr`(Radiance RGBE) 경로 또는 프리셋(`procedural_day`/`procedural_sunset`/`procedural_studio`)을 지정하면 `yr_asset::load_hdr_rgba32f` → `PbrPipeline::bake_ibl` equirectangular 큐브맵 베이크(env 512, prefilter 256~512)로 IBL과 스카이박스를 갱신합니다. 커스텀 HDRI일 때는 스카이 패스가 배경을 덮어쓰지 않으며, 잘못된 경로는 경고 후 `procedural_day`로 폴백합니다.
- **포토리얼리즘 업그레이드 (Phase A·B)**:
  - **PBR/그림자/AO/발광/투명**: Turquin+Fdez-Agüera 멀티스캐터링 에너지 보존, Lagarde Specular Occlusion, Jimenez Multi-Bounce AO, CSM 2048×2048 + 16-tap Vogel PCSS(IGN 회전·캐스케이드 10% 블렌딩), 8-step Screen-Space Contact Shadows, GTAO 시간적 회전 + 3×3 깊이·노멀 bilateral 필터, **HDR 컬러 발광 MRT**(`gbuffer_emissive` RGBA16F + glTF `KHR_materials_emissive_strength`), **유리/물 투명·굴절 포워드 패스**(`render_transparent`: Back-to-Front 스크린 스페이스 굴절·Beer-Lambert 흡수·IOR Schlick Fresnel·IBL/태양 GGX, 불투명 씬 0 오버헤드, epoch 지연 해제).
  - **PostFX/시네마틱**: Halton(2,3) 16-phase TAA 지터 + 3×3 Closest-Depth Velocity Dilation + 5-tap Catmull-Rom + RCAS 샤프닝, 실제 CSM 행렬 연동 Volumetric Fog 갓레이 + IGN 지터, 원경 Aerial Perspective, 64-bin 히스토그램 Auto Exposure(옵트인), 6-mip 에너지 보존 Bloom, AgX 카메라 마감(Vignette/대비/채도).
  - **하드웨어 RT-GI (`--rt-gi`, `--rt-gi-half-res`)**: `VK_KHR_ray_query` 기반 RT 반사·확산 GI·콘 소프트 섀도우에 velocity 재투영 Temporal + 깊이·노멀 인지 2-pass À-Trous 디노이저를 적용하고, `rt_composite` 패스가 반사·간접광(색 번짐)을 메인 `hdr_lit`에 물리적으로 합성합니다. `RtGiPipelineDesc::half_res_trace`(`--rt-gi-half-res`)는 반해상도 트레이싱·디노이징 후 풀 해상도 깊이·노멀 인지 2×2 바이래터럴 업샘플로 4K 고성능 RT-GI를 지원합니다(기본값 `enable_rt_gi = false`). 세 RT 패스를 모두 끈 `RtGiPipelineDesc`는 가속 구조만 빌드하며(파이프라인 컴파일 없음) `RtGiPipeline::ray_scene()`으로 TLAS·인스턴스 머티리얼을 넘깁니다. 수면 `reflection_mode: "rt"`(ECR-G06)가 이 경로를 씁니다.
  - **2026 조명 (`RtLightingPipeline`, 항목 174, 기본 꺼짐)**: 같은 가속 구조로 DDGI식 캐스케이드 프로브 GI(Chebyshev 가시성·프로브 이동)와 ReSTIR DI 다중 광원(타일 컬링·RIS·시공간 저장소 재사용·그림자 광선·À-Trous)을 `deferred_lighting` 앞의 RDG 패스 `rt_lighting` 하나로 기록하고, `PbrPipeline::set_external_lighting`으로 디퍼드가 결과(조도·직접광 텍스처)를 읽습니다. 픽셀 단계는 반해상도 후 바이래터럴 업샘플. 셰이더 `shaders/rt/ddgi_*`, `restir_*`, `hc_*`, `rtl_*`. 설정은 `PostProcessVolume.probe_gi_*`/`many_lights_*`(03 문서).
  - **저비용 실사 마감 (항목 176, 기본 꺼짐)**: G-버퍼 셰이더의 표면 마감·인테리어 매핑(`GbufferDrawConstants` `interior0..2`, 288 B)과 지형 암벽 디테일(`TerrainConstants.detail1`, 608 B)은 패스를 늘리지 않습니다. 절차 데칼은 기존 `decals` 패스 상수(`proc`, `uv_rect`, 224 B)로, 필름 그레인은 `tonemap_agx` 상수(96 B)로 처리합니다. 새 패스는 갓레이 카드 `light_shafts` 하나입니다. `LightShaft` 엔티티가 있을 때만 `add_pass_before("taa")`로 `hdr_lit`에 가산하며(데칼 단위 상자 정점 버퍼 재사용, 앞면 컬링, 깊이 테스트 없음), 엔티티가 없으면 패스가 없습니다. 셰이더 `shaders/pbr/surface_detail.slang`, `interior_mapping.slang`, `light_shaft.slang`, `shaders/common/proc_noise.slang`.
- 재현 가능한 대형 씬 측정: `scripts/bench_sponza.ps1`.

## 7. 지형 (ECR-G01/G02 1부)
- **RHI**: `IRhiDevice::upload_texture_slice(tex, bytes, mip, slice)`로 `Texture2DArray`의 슬라이스·밉을 개별 업로드합니다(`upload_texture`는 슬라이스 0 위임). `array_size`가 1인 텍스처는 일반 2D 뷰가 되므로 셰이더가 `Texture2DArray`로 읽는 레이어 배열은 슬라이스를 2개 이상 둡니다.
- **자산**: `yr_asset::load_heightmap(path, w, h)`가 16비트 LE `.r16`을 0..1로 정규화해 읽습니다(크기 불일치·w,h < 2는 `InvalidArgument`).
- **Geometry Clipmap** (`terrain_clipmap.hpp`, `terrain_pass.cpp`): 레벨당 128셀(셀 `clipmap_cell_m·2^l`), 레벨 0은 32쿼드 패치 16개, 이후 레벨은 링 패치 12개(31~33쿼드, 별도 트림 스트립 없음)입니다. 34×34 공유 그리드 메시 하나를 `StructuredBuffer` 패치 데이터 + `SV_InstanceID`로 `draw_indexed` 1회 인스턴싱합니다. CDLOD식 지오모프(48→61셀 구간에서 홀수 정점을 짝수 이웃으로)는 레벨 경계에서 항상 완전히 거친 쪽에 도달해 T-junction 크랙이 없습니다. 높이는 Jolt와 같은 대각선 분할의 삼각형 보간(`Load()`, R32F 선형 필터 불필요), 노멀은 픽셀 셰이더의 쌍선형 중앙 차분입니다. CPU에서 클립 평면 AABB 컬링 후 앞→뒤 정렬합니다.
- **패스 통합**: 기존 `gbuffer`/`shadow_cascades` RDG 콜백 안에서 자체 `begin_render_pass`(클리어 없이 Load)로 그리므로 `default_pbr.yun.rdg.json`은 바뀌지 않습니다. 타이밍은 `terrain_gbuffer`, `terrain_shadow_<c>`로 보고되며 지형만 있는 씬도 CSM 그림자를 드리웁니다(CSM 범위(`shadow_max_distance`, 기본 120m) 밖 지형 그림자는 범위 외).
- **머티리얼** (`terrain_material.slang`): 스플랫맵 2장(최대 8레이어) 중 상위 4개 활성 레이어를 `SampleGrad`로 샘플하고, 가중치 0 레이어를 최댓값·합에서 제외한 Height-Blend(`saturate((h+w) - max(h+w) + blend_depth)`)로 정규화합니다. `|N.y| < cliff_slope_threshold`(±0.03 부드러운 전환)에서는 절벽 레이어를 3축 Triplanar(`pow(|N|,4)` 가중)로 투영하고 Whiteout 노멀로 블렌드합니다. `detail_fade_start_m→end_m`에서 매크로 알베도·하이트맵 노멀로 전환하고, 매크로가 있으면 원경 레이어 샘플을 생략합니다. 타일 무늬 하한(ECR-G01): 화면에서 타일 한 칸이 16 px → 4 px로 줄어드는 구간(log2 보간)에서는 샘플마다 화면 축별 그래디언트를 타일 1칸/px 쪽으로 늘려, 압축된 축부터 타일 평균으로 수렴시킵니다. 이 픽셀에 칠해진 레이어(절벽 레이어 포함) 중 가장 굵은 타일이 긴 화면 축에서 같은 구간에 들어오면 거리 페이드와 max로 합쳐 매크로로 넘깁니다. 기준이 화면 픽셀이라 해상도에 따라 달라집니다. 4K에서는 720p보다 약 3배 멀리, 작은 AOV 캡처에서는 더 가까이에서 페이드되며, 이는 의도한 동작입니다. ORM의 O는 G-Buffer 포맷을 바꾸지 않고 알베도에 `lerp(1, o, 0.5)`로 곱합니다.
- **근경 매크로 틴트** (`TerrainConstants.tint_holes.xy`): 켜면 AO를 곱한 레이어 알베도에 `min(macro_lf / max(avg, 1/64), 4)`를 `macro_tint_strength`만큼 곱합니다. `avg`는 같은 Height-Blend 가중치(절벽은 `cliff_w`)로 섞은 레이어별 타일 평균, 즉 레이어 알베도의 마지막(~1×1) 밉에 같은 밉의 AO 접기(`lerp(1, ao, 0.5)`)를 곱한 값입니다. 그래서 AO가 1보다 작은 레이어도 틴트 1에서 평균이 매크로 색에 맞습니다. 타일 무늬 하한이 레이어를 수렴시키는 색과 같으므로 무늬 페이드·거리 페이드 끝에서 틴트된 레이어는 매크로 색에 닿고, 근경→원경 사이에 색 점프가 없습니다. 이 평균은 샘플별 UV 변환(anti-tiling 회전·오프셋, 두 스케일 혼합)과 무관해 이후 `sample_layer` 확장과 충돌하지 않습니다. `macro_lf`는 `macro_tint_blur_m` 텍셀 하한(픽셀 풋프린트보다 곱지 않음)의 매크로이며, SVT에서는 `max(픽셀 밉, 하한 밉)` 페이지(미상주 시 상주 조상)를 읽습니다. 하한 밉은 CPU가 한 번 계산해 머티리얼(`tint_holes.w`)과 피드백(`VtFeedbackConstants.sample_offset.z`)에 같은 값으로 넣고, 피드백은 픽셀 밉이 하한보다 고우면 8×8 블록 체커보드(프레임마다 `sample_offset.w`로 교대)의 절반에서 하한 밉 페이지를 대신 요청합니다. 틴트가 꺼지면(강도 0 또는 blur 0) 하한 밉은 0이라 피드백이 바뀌지 않습니다. 강도 0이면 분기를 건너뛰어 출력이 비트 단위로 같습니다.
- **Anti-tiling** (`TerrainConstants.detail0.x`, `Terrain.anti_tiling`): 모든 레이어 샘플이 지나는 `sample_layer`에서, 타일 공간 값 노이즈(셀 = 타일 2개, 레이어마다 다른 위치)로 고른 8단계의 해시 UV 오프셋으로 샘플합니다. 두 단계 사이 전이 구간(단계 내 위치 0.35~0.65, 약 30% 픽셀)만 두 오프셋을 모두 샘플해 높이(알파) 차로 날카롭게 섞고, 나머지는 한 번만 샘플합니다. 평면 레이어와 트라이플래너 절벽 세 투영 모두에 적용됩니다. 회전 없이 오프셋만 쓰므로 탄젠트 법선을 돌릴 필요가 없고, 알베도·법선·ORM이 같은 오프셋을 씁니다. 그래디언트는 무늬 하한(`pattern_floor_grad`)을 거친 원래 값을 그대로 넘겨 밉 이음새가 없고, 타일 평균(`layer_tile_average`, 틴트·무늬 페이드 목표색)도 바뀌지 않습니다. 비용은 1080p 4레이어+절벽 최악 장면에서 `terrain_gbuffer` +0.35~0.5ms입니다. 꺼지면 단일 샘플 경로라 출력이 비트 단위로 같습니다. SVT는 매크로 알베도만 담으므로 영향이 없습니다.
- **매크로 노말·급경사 디테일** (`terrain_base_normal`, `TerrainConstants.detail0.yzw`, 바인딩 13 `g_macro_normal`): 레이어보다 먼저 셰이딩 기준 노말 `NB`를 만듭니다. `detail0.y`(매크로 노말 강도, 텍스처가 없으면 0)가 0보다 크면 스플랫 UV로 매크로 노말(탄젠트, R +X·G +Z·B 위)을 클램프 샘플러 암시적 미분(트라이리니어)으로 읽고 정규화한 뒤 xy에 강도를 곱하고 하이트맵 노말 `N` 위에 Y 투영 Whiteout으로 얹습니다. `detail0.z`(타일 m)·`detail0.w`(강도)가 0보다 크고 절벽 레이어가 유효하면 절벽 가중치(`N` 기준)가 0보다 큰 픽셀에서 절벽 레이어 노말 맵을 3축 `SampleGrad`(무늬 하한 `pattern_floor_grad` 적용, anti-tiling 없음, 정규화)로 읽어 `pow(|N|,4)` 가중 Whiteout으로 `NB` 위에 얹습니다. 이후 평면 레이어·절벽 트라이플래너 Whiteout과 거리·무늬 페이드의 목표 노말은 모두 `N` 대신 `NB`이고, 절벽 가중치·트라이플래너 가중치·레이어링 곡률은 `N`을 그대로 씁니다. 그래서 근경↔원경 전환에 노말 불연속이 없습니다. 매크로 노말은 SVT를 거치지 않아 직접/SVT 경로가 같은 노말을 냅니다. 둘 다 0이면 `NB = N`이라 출력이 비트 단위로 같습니다. 비용: 매크로 노말은 픽셀당 1회, 급경사 디테일은 절벽 픽셀당 3회 텍스처 샘플입니다(1080p, 2km 하이트맵, 거의 모든 경사를 절벽으로 둔 최악 장면에서 `terrain_gbuffer` +0.36~0.38ms, `test_runtime_terrain.cpp` 예산 테스트의 `cliffs` → `cliffs macro_normal steep` 차. 실제 게임 시점에서는 절벽 픽셀 비율만큼 줄어듭니다).
- **Hole** (`TerrainConstants.holes[8]`, `tint_holes.z` 개수; `VtFeedbackConstants.holes`, `vt_params.w`): hole이 있을 때만 hole 변형 PSO(`fs_main_holes`/`fs_main_legacy_holes`, 그림자 `vs_main_holes`/`fs_main_holes`)를 바인딩해 사각형 안 프래그먼트를 버립니다. G-Buffer는 셰이딩 뒤에 버려 hole 가장자리의 쿼드 미분이 유지됩니다. hole이 없으면 기존 PSO 그대로라 early-Z와 출력이 바뀌지 않습니다. SVT 피드백은 깊이로 복원한 위치가 hole 안이면 페이지를 요청하지 않습니다(그 자리를 덮는 메시 픽셀 포함). hole PSO는 프래그먼트 셰이더가 `discard`하므로 hole이 있는 지형 전체가 early-Z를 잃습니다. 지형 드로는 한 번이라 hole이 하나라도 있으면 모든 패치가 hole PSO로 그려집니다.
- **Detail Tiling 밀도**: 근거리 밀도 = 레이어 해상도 / `tiling_m`(`terrain::detail_texels_per_meter`). 1024px/m 미만이면 런타임이 경고합니다(예: 512px @ 0.5m, 2048px @ 2m).
- **성능**: 2049² 하이트맵·4레이어 512px(1024px/m)·1920×1080 기준 `terrain_gbuffer` 0.85~1.37ms, 지형 그림자 0.07~0.17ms(디스크리트 GPU, `test_runtime_terrain.cpp` 3시점).
- **32레이어 컨트롤 맵** (항목 213, `Terrain.control_map`, Terrain3D 방식 자체 구현): 하이트맵 정점마다 uint32 하나(기본 id 5비트 `v>>27`, 덧칠 id 5비트 `(v>>22)&31`, 블렌드 8비트 `(v>>14)&255`, 구멍 비트 2)를 R32_UINT 텍스처(바인딩 14)로 올리고, `terrain_gbuffer.slang`을 `YR_TERRAIN_CONTROL` define으로 다시 컴파일한 PSO 4종(full/legacy × 구멍 유무, 첫 사용 때 지연 생성)으로 그립니다. 픽셀마다 텍셀 4개 × (기본, 덧칠)의 쌍선형 가중치를 같은 id끼리 합쳐 상위 4개 레이어를 고르고, 그다음은 스플랫 경로와 같은 Height-Blend·절벽·무늬 하한·매크로 경로를 탑니다. 레이어별 타일 크기는 cbuffer(바인딩 15, `control_tiling[8]` = 32개)로 넘깁니다. 구멍 비트는 가장 가까운 텍셀 기준으로 G-버퍼에서만 버립니다(그림자·콜라이더는 무시). 컨트롤 맵이 없으면 기존 PSO 그대로라 출력이 비트 단위로 같습니다. 비용: 1080p `terrain_gbuffer` 스플랫 8 대비 +0.04~0.12 ms(`test_runtime_terrain_control.cpp` 3시점, ≤ 0.2 ms 단언), 레이어 배열 VRAM은 레이어 수에 비례합니다.

## 8. GPU 파티클 합성과 알려진 한계
- **합성 위치**: 활성 `ParticleEmitter`가 있는 프레임에만 `particle_emit → particle_simulate → particle_render`를 주 RDG의 `taa` 앞에 등록합니다(`RenderGraph::add_pass_before`). `particle_render`는 하늘·볼류메트릭 안개 뒤의 `hdr_lit`에 알파 블렌드(RGB만 쓰고 알파 보존)하며, 불투명 `depth`(Reversed-Z, D32)를 읽기 전용으로 테스트하고 깊이는 쓰지 않습니다. 그래서 TAA·DoF·모션 블러·블룸·톤맵이 모두 파티클을 받습니다.
- **비트 동일**: 활성 이미터가 0인 프레임은 파티클 패스·자원을 하나도 등록하지 않으므로 파티클이 없는 씬과 결과가 같습니다.
- **초기화·리셋**: `ParticleEmitter`가 하나라도 있는 씬(비활성 포함)은 씬 활성화 때 셰이더·버퍼를 미리 만들어 첫 점화 프레임이 끊기지 않습니다. 이미터가 없는 씬은 아무것도 만들지 않고, 실행 중 이미터가 추가되면 그 프레임에 만듭니다. 실패하면 경고 1회 후 파티클을 건너뜁니다. 씬이 바뀌거나 활성 이미터가 0이 되면 다음 점화 전에 입자 풀·배치·누적값을 비웁니다(`GpuParticles::reset`). 스폰 누적값은 엔티티 id로 이어지므로 이미터 목록이 바뀌어도 다른 이미터로 밀리지 않습니다.
- **위치**: 이미터 위치는 메시와 같은 `ecs::world_matrix`의 평행이동이므로 부모를 따라갑니다.
- **앵커 누락**: `add_pass_before`는 앵커 패스가 없으면 `NotFound`를 돌려주고 아무것도 추가하지 않습니다. 파티클은 이때 경고 1회 후 그래프 끝에 붙습니다(톤맵 뒤라면 화면에 보이지 않습니다).
- **알려진 한계**
  - **헤드리스 `--out` 모션 블러**: 플레이어 헤드리스 `--out`은 시뮬레이션 루프가 끝난 뒤 `capture_aov(frames = 1)`로 시뮬레이션 스텝 없이 한 프레임을 다시 렌더해 PNG를 씁니다. 카메라·물체가 직전 프레임과 같아 속도 버퍼가 0이므로 모션 블러가 보이지 않습니다(실창과 실행 중 프레임은 정상). 고치면 모든 헤드리스 기준 이미지와 MCP `render.capture_aov`의 의미가 바뀌므로 고치지 않기로 했습니다. `test_runtime_motion_blur_headless.cpp`가 이 동작을 고정합니다.
  - **DoF**: 파티클은 깊이를 쓰지 않으므로 DoF가 뒤 배경의 깊이로 흐림 반경을 정합니다. 가까운 불씨가 먼 배경처럼 흐려질 수 있습니다.
  - **안개 감쇠 없음**: 볼류메트릭 안개·대기 원근 뒤에 합성하므로 짙은 안개 속 먼 입자도 감쇠 없이 밝게 보입니다.
  - **TAA 번짐**: 파티클은 속도를 쓰지 않고 TAA 히스토리에 섞입니다. 빠르게 움직이는 입자는 약간 번지고, 끈 뒤 잔상은 이웃 클램프로 수렴합니다(1프레임 뒤 최대 차 약 12, 32프레임 뒤 1). 모션 블러도 카메라 이동만 반영합니다.

## 9. 날씨 GPU 입자 (항목 181)
- **고정 비용**: 비 32768 · 안개 티끌 8192 · 낙엽 1536개(입자당 32 B, 버퍼 1.3 MB)를 씬 활성화 때(장면에 `Weather`가 있을 때) 또는 `weather.set` 호출 때 한 번 만듭니다. 생성·소멸이 없습니다. 입자는 카메라 중심 상자(비: 카메라 + (0, 4, 0) 둘레 ±18 × ±12 × ±18 m, 티끌 ±12 × ±6 × ±12 m, 낙엽 카메라 + (0, 2, 0) 둘레 ±16 × ±8 × ±16 m)를 벗어나면 반대편으로 감아 들어옵니다. 그리는 수는 종류별 상한 × 가중치 × `particle_density`입니다.
- **패스**: 날씨가 활성(가중치가 0보다 큼, `particles: true`)인 프레임에만 `weather_particles_simulate`(Compute 1회, 64스레드 그룹) → `weather_particles_draw`(비인덱스 드로 1회, 입자당 정점 6개)를 `add_pass_before("taa")`로 등록합니다. 그리기는 `hdr_lit`(RGBA16F)에 사전 곱 블렌드(RGB만), `depth`(Reversed-Z, D32)를 `GreaterOrEqual`로 읽기 전용 테스트합니다. 맑음이거나 `Weather`가 없으면 패스·자원이 없어 이전과 비트 동일합니다.
- **모양·조명**: 비는 속도 방향 줄무늬(길이 = 속력 × 0.045 s, 폭은 최소 0.8 px, 서브픽셀 방울은 덮는 비율의 제곱근으로 흐려짐), 티끌은 HG(g 0.75) 전방 산란 점, 낙엽은 회전하는 4색 카드입니다. 조명은 IBL 조도 큐브맵 + 해(`DirectionalLight` 색 × 조도/30000, VFX와 같음)이고, 볼류메트릭 안개 밀도로 거리 감쇠를 해석적으로 적용합니다(§8의 일반 파티클과 달리 안개 속 먼 입자가 흐려짐).
- **상수**: UBO 링 64 × 256 B(`WeatherConstantsGpu`), 시뮬레이션 패스 콜백 안에서 올립니다. 바람 속도는 식생 바람 방향 × 3 × 세기(m/s), 시간 정지(`particles_frozen`) 중에는 dt = 0입니다.
- **FFT 바다 상수**: `WaterFftConstantsGpu`가 48 B로 늘었습니다(`float4 weather`, x = 날씨 진폭 배율, 날씨가 없으면 1.0이라 스펙트럼 출력이 비트 동일).
- 비용·전후 캡처: `docs/experiments/phase_b3/LOG.md`.

## 10. 다이제틱 단말기·케이블 그리기·시선 디버그 뷰 (항목 195)
- **다이제틱 화면 패스**(`render/diegetic_screen.hpp`): 장면에 활성 `DiegeticScreen`이 있을 때만 `diegetic_screens` Compute 패스 하나를 그림자·G-Buffer 앞에 등록합니다. 화면마다 RGBA8 텍스처(외부 import라 RDG 컬링 대상이 아님)에 `columns`×`rows` 셀을 MSDF 글리프(`asset::MsdfAtlas`, 3채널 중앙값 거리)로 그리고 스캔라인·비네트·커서를 더합니다. 내용(셀 코드·색)이 바뀐 화면만 다시 그립니다. 재질은 `rtt://<name>` 텍스처 경로로 이 텍스처를 발광 맵 등으로 샘플합니다. 화면이 없으면 패스·리소스가 없습니다(비트 동일).
- **MSDF 글꼴**(`asset/msdf_font.hpp`): TTF 윤곽을 stb_truetype로 읽어 글리프마다 가장자리 색칠 후 3채널 부호 거리를 계산합니다. 같은 셀 크기에서 SDF보다 모서리 오차가 작습니다(측정: `docs/experiments/phase_c2/LOG.md`).
- **케이블·추가 드로**: `Cable`은 런타임 `collect_extra_draws`가 세그먼트마다 반지름만큼 겹치는 원기둥(`procedural://cylinder`) 드로를 만들어(꺾임에 틈 없음) 일반 메시와 같은 배처에 넣습니다(새 패스 없음, 직전 행렬로 모션 벡터 유지). 1인칭 팔(`Interactor.show_hand`)도 같은 경로입니다.
- **시선 디버그 뷰**: `PostProcessVolume.debug_view`가 0이 아니면 AgX 톤맵 끝(`gaze_debug_view`, `TonemapConstants.debug_view`)에서 표시 색을 L* 흑백(1)·채도 히트맵(2)·L* 5단 존(3)으로 바꿉니다. 0이면 분기만 지나므로 출력이 비트 동일합니다.
- **렌즈 물방울 (Phase H-b, 기본 꺼짐)**: `PostProcessVolume.lens_droplets_enabled`이고 렌즈에 물·먼지가 있는 프레임에만 `tonemap_agx` 패스 안에서 반해상도 컴퓨트 1회(`PostFx_LensDroplets`, RGBA16F: xy 굴절 UV 오프셋, z 물 마스크, w 하이라이트(+)/먼지(−))를 돌리고, 톤맵은 `YR_LENS_DROPLETS` 변형으로 배경을 굴절·흐림·하이라이트합니다. 꺼져 있으면 파이프라인·텍스처를 만들지 않고 기존 톤맵 셰이더를 그대로 씁니다(0픽셀).

### 범용 셰이더 효과 (Phase I-4, 기본 꺼짐)

- **표면 효과** (`PbrMaterialData.fx` → `PbrSurfaceFx`, `pbr_surface_fx.cpp`): 값이 있는 드로우만 별도 파이프라인(`gbuffer_fx`·`shadow_fx`·`transparent_fx.slang`)을 씁니다. 첫 사용 때 만들고, 기존 셰이더 진입점의 토큰은 그대로입니다. 디졸브는 G-Buffer와 그림자에서 `discard`하고 테두리는 발광에 더합니다. 스텔스 망토와 가려진 실루엣은 같은 메시를 투명 패스에 한 번 더 그립니다.
- **화면 효과** (`ScreenFxPass`, `shaders/postfx/screen_fx.slang`): RDG 끝에서 `final_ldr`을 복사해 읽고 삼각형 하나로 다시 씁니다. 활성 효과가 없으면 패스 자체를 등록하지 않습니다. 순서는 굴절(링·아지랑이·물속·유리·홀드·전환 렌즈) → 유체 배경 → 리빌입니다.
- **UI 레이어**: `EngineRuntime::draw_ui_layer(target, has_ui, draw_ui)`가 UI를 그리기 전 화면을 복사해 두고, 그린 뒤 `reveal.layer = "ui"`와 `distortion.layer = "all"`을 적용합니다. 스왑체인 이미지는 읽지 못할 수 있어 창 모드 플레이어는 그 프레임만 중간 타깃을 거칩니다.
- **유체 텍스처** (`FluidTextureCache`): VFX 플립북과 같은 CPU Stable Fluids 해석기(`fluid_sim.hpp`)를 작업자 스레드에서 64프레임으로 한 번 굽습니다. RGBA8 배열(색 혼합, 밀도, 움직임 벡터)과 밉이라 GPU 비용은 샘플링뿐입니다. 최대 8장이고 오래 안 쓴 것부터 버립니다.
- Slang은 진입점 함수를 다른 진입점에서 부르면 컴파일러가 접근 위반으로 죽습니다. `transparent_forward.slang`의 `YR_TRANSPARENT_AS_FUNCTION` 분기가 그 우회입니다.

### 그림체 프리셋과 직교 카메라 (기본 `photoreal`·원근, 꺼짐)

- **스타일 패스** (`StylePass`, `shaders/postfx/style*.slang`): 톤맵·포렌식 뒤, 화면 효과(`screen_fx`)와 UI 앞에서 `final_ldr`을 다시 칠합니다. RDG 패스 `style`이 GPU 패스 `style_prep`(큰 픽셀 또는 반해상도 붓질)과 `style_final`을 기록합니다. `photoreal`이거나 `strength`가 0이면 패스·파이프라인·텍스처를 만들지 않습니다. TAA 뒤라 히스토리에 섞이지 않습니다.
- **와이어프레임** (`register_wireframe_lines` + `IRhiCommandList::set_wireframe_override`): 재지정이 켜진 동안 `set_pipeline`이 같은 파이프라인의 선 채움 쌍둥이(첫 사용 때 생성)를 묶습니다. 그래서 G-버퍼 패스 전체(메시·캐릭터·지형·식생·잔디)를 `wire_*` 임시 타깃에 한 번 더 그려 실제 삼각형 선을 얻고, 장면 깊이와 비교해 가려진 선을 뺍니다. `StylePass`와 독립이라 다른 뷰(분할 화면 등)에서도 `wire_depth`만 읽으면 됩니다.
- **클레이·와이어프레임 화면** (`EngineRuntime::set_debug_view`, AOV `clay`·`wireframe`): 별도 `StylePass`가 새 RGBA8 텍스처에 그립니다. `final_ldr`은 읽지도 쓰지도 않습니다. 클레이는 G-버퍼 노멀·깊이와 `gtao`를, 와이어프레임은 위의 선 패스를 씁니다. 꺼져 있으면 패스·파이프라인·텍스처를 만들지 않습니다. 에디터가 분할 비교의 왼쪽에 씁니다(`docs/experiments/split_view/LOG.md`).
- **직교 투영**: `PbrCameraData::near_plane`이 **음수**이면 직교 카메라이고 근평면 거리는 절댓값입니다. 부호가 그대로 셰이더에 갑니다. 새 코드는 `orthographic()`·`near_distance()`·`shading_eye()`를 쓰십시오.
- **직교 셰이더 변형**: 직교용 셰이더 코드는 전부 `#ifdef YR_ORTHOGRAPHIC` 안에 둡니다. 실행 시 분기는 타지 않아도 원근 영상의 픽셀 몇 개를 1/255만큼 바꿨기 때문입니다(측정: 장면당 6~21픽셀). 프레임이 직교 카메라이면 런타임이 `IRhiCommandList::set_orthographic(true)`를 켜고, RHI는 바인딩된 파이프라인의 변형을 **처음 쓸 때** 만들어 끼웁니다(`ShaderDesc::orthographic`, `asset::shader_variant`). 정의를 언급하지 않는 셰이더는 원래 파이프라인을 그대로 씁니다. 직교 카메라를 안 쓰면 아무것도 컴파일하지 않습니다. 셰이더에서 뷰 거리가 필요하면 `clip.w` 대신 `YR_CLIP_VIEW_DEPTH`, 근평면 거리는 `YR_NEAR`를 쓰십시오.
- **직교에서 달라지는 것**: CSM은 이때 4단을 균등 분할하고, 식생 Hi-Z 가림 컬링은 끕니다. 물·유리의 화면 공간 반사는 직교에서 하늘 반사로 대신합니다.

## 11. 캐릭터 GPU 스키닝·VAT·BLAS refit (항목 202)

- `yr_render_skin` `CharacterSkinning`: 컴퓨트 `shaders/skin/character_skin.slang`(`cs_skin`, 64 스레드)이 팔레트로 4본 LBS를 계산해 인스턴스별 `asset::Vertex` 배치 정점 버퍼(정점 + 스토리지 + 가속 구조 입력)에 위치·법선·탄젠트를 직접 쓰고, 덮어쓰기 전 위치를 직전 위치 버퍼에 남깁니다. 그래서 기존 CSM·G-버퍼가 그대로 읽고, G-버퍼 전용 VS(`gbuffer_deform.slang` `vs_skinned`)가 직전 위치로 변형 모션 벡터를 냅니다. 팔레트·상수는 에포크 링, 버퍼 해제는 9 에포크 뒤.
- RDG 패스 `character_skinning`은 `shadow_cascades` 앞(없으면 G-버퍼 앞)에 들어가고 토큰 리소스를 출력으로 표시합니다. 캐릭터가 없으면 등록하지 않습니다.
- VAT: `PbrDeformData::vat_frames`가 있으면 G-버퍼·CSM이 `vs_vat`(바인딩 20 프레임, 21 인스턴스별 시각)로 그립니다. 두 프레임 보간, 법선 oct 디코드(`vat_common.slang`). PSO는 처음 쓸 때 만듭니다.
- 메시 LOD: `asset::generate_mesh_lods`(meshoptimizer)로 같은 정점의 인덱스 범위 3개(26.7k/8.0k/2.7k 삼각형). URO 간격 1/2/4가 LOD 0/1/2이고, `PbrDeformData::shadow_range`로 CSM은 한 단계(군중은 가장) 낮은 LOD를 그립니다. RT는 LOD0.
- 얼굴 모프(항목 225): `set_face_vertices`/`set_face_frame`을 부른 인스턴스만 `cs_skin` 뒤, `cs_soft_embed` 앞에 `cs_face_morph`(`shaders/skin/face_morph.slang`)를 돌립니다(모프 → 스키닝 → 소프트 델타). 모프 노멀로 바꾸고 탄젠트를 재직교화하며 정점별 음영 기록(AO·러프니스·주름·섀도 오프셋)을 씁니다. 그 기록이 있는 드로만 `gbuffer_face.slang`·`shadow_face.slang` 파이프라인(첫 사용 때 생성)을 씁니다.
- 재봉 의복(Phase I-1b): `set_deformed_vertices`를 부른 인스턴스는 그 프레임만 `cs_skin`이 메시의 rest 버퍼 대신 링 버퍼로 올린 CPU 정점을 단위 팔레트로 읽습니다. 셰이더·패스 추가는 없고 모션 벡터·CSM·BLAS refit은 스킨 메시와 같습니다.
- 가닥 머리카락(Phase J-1, `render::HairStrands`, `shaders/hair/*.slang`): 불투명·하늘이 끝난 `hdr_lit` 위에 그립니다. 순서는 (1) 컴퓨트로 빛별 광학 두께 볼륨과 가닥 점의 색 계산, (2) 피부에 머리 가림 곱하기, (3) 굵은 가닥의 깊이와 앞면 깊이, (4) 가중 혼합 투명(WBOIT) 누적과 합성, (5) TAA용 깊이·속도 쓰기입니다. 산란은 Marschner 로브(R·TT·TRT)와 이중 산란 근사입니다. 해의 장면 그림자는 `PbrPipeline::last_sun_shadow()`의 CSM을 읽고, 머리카락의 그림자는 성긴 리본 대역 메시가 CSM에 드리웁니다. 화면에서 가늘어지면 가닥 수와 점 간격을 줄이고 폭을 넓힙니다. 머리카락이 없으면 패스·파이프라인·버퍼를 만들지 않아 비트 동일합니다. 안개·투명체 뒤 합성·RT 장면에는 들어가지 않습니다.
- 피부·눈(Phase J-3, `render::SkinShading`, `shaders/skin/{skin_common,skin_surface,eye_surface,skin_scatter}.slang`): 레시피가 있는 캐릭터의 화소만 G-버퍼 깊이 위에 다시 그립니다. `skin_shading`(MRT: 확산광, 스페큘러, 알베도 제곱근)은 GGX 두 로브, 얇은 부위 투과, 안구(굴절 홍채·각막·눈꺼풀 그림자)를 계산하고, `skin_scatter`는 확산광만 가로·세로 21탭으로 번지게 한 뒤 그 화소의 `hdr_lit`을 바꿉니다. 하늘·안개·머리카락보다 먼저 들어갑니다. 첫 피부가 생기기 전에는 파이프라인도 패스도 없습니다.
- 피부·머리카락 선택 경로(Phase J-3b, 모두 기본 꺼짐이며 첫 요청 때 파이프라인을 만듭니다): (1) 주름은 `skin_surface.slang`의 `SKIN_WRINKLES` 변형이 정점 RGBA 마스크(이마·미간·눈가·팔자), ARKit 가중치, 정점별 압축·늘어남 버퍼로 높이·가림·거칠기를 더합니다. (2) `scatter.half_res`는 번짐을 반해상도에서 계산하고 깊이를 비교해 올리며, 자기 화소 몫은 원래 해상도에서 더해 세부를 지킵니다. (3) `skin_lashes` 패스는 스킨드 정점 버퍼를 SRV로 읽어 눈꺼풀 가장자리에 속눈썹을 심습니다. 눈 너비가 화면에서 72 px 이상이면 리본 가닥, 15~48 px이면 3겹 카드, 9 px 이하이면 그린 선이고 사이는 섞습니다. RHI에 다중 샘플이 없어 카드는 디더와 TAA로 처리합니다. (4) 머리카락 `performance`: 최소 화소 폭(가닥 수는 절반까지만 줄임), 이중 산란 표(32×32), 빛별 128² 4겹 불투명도 맵, 화면 밖 점의 셰이딩 생략.
- 인물 룩(Phase J-4, 기본 꺼짐): `.skin.json`의 `portrait.enabled`일 때만 `SKIN_PORTRAIT` permutation을 만듭니다(혈색 존, 쌍꺼풀 음영, 입술 그라데이션, 각막의 소프트박스 반사, 눈물선). 눈꺼풀 가장자리는 16표본 곡선으로 넘깁니다. 눈썹 가닥은 속눈썹 리본 패스에서 함께 그립니다. 치아(Phase J-4b)는 눈과 같은 메시·셰이더의 분기로 그리고 아랫니만 턱 행렬로 드로우를 나눕니다. define이 없으면 기존 셰이더와 같습니다.
- 소프트 조직(항목 204): 임베딩이 있는 인스턴스만 같은 `character_skinning` 패스 안에서 `cs_skin` 뒤에 `cs_soft_embed`(`shaders/skin/soft_embed.slang`) 1디스패치가 CPU XPBD 노드 오프셋(모델 공간)을 Wendland C2 Shepard 16노드 가중치로 임베드 정점 위치에 더합니다(`CharacterSkinning::set_soft_embedding`·`set_soft_offsets`). 노멀은 LBS 그대로. 임베딩이 없으면 디스패치·리소스가 없습니다. `NedoSolver`(`nedo_solver.slang`)는 킬된 비교 실험으로 벤치 시험 전용입니다.
- RT: `BlasDesc::allow_update` + `ICommandList::update_bottom_level_as`(Vulkan `PerformUpdate`). `RtDrawItem::update`가 `Refit`이면 처음만 빌드하고 이후 refit, `Rebuild`는 매번 빌드(비교용), 스키닝을 건너뛴 URO 프레임은 `Static`. `RtGiStats::blas_builds`·`blas_refits`.

## 12. 포렌식 패스 (항목 205, `yr_forensics`)

- 합성 지점: PostFX 등록 뒤(`tonemap_agx` 다음) `final_ldr`(RGBA8)에 씁니다. `taa_output`은 TAA 히스토리 텍스처 자체라 거기에 합성하면 다음 프레임 히스토리가 오염되므로 톤매핑 뒤에 둡니다. 모든 포렌식 패스는 `ForensicRenderer::unjittered_view_proj`(TAA 지터를 뺀 투영)를 씁니다.
- `forensic_scan_mask`(그래픽): 스캔 대상 메시를 R16_FLOAT 객체 ID 마스크(+ID 보임, −ID 장면 깊이 뒤)와 자체 D32 깊이(역 Z, GreaterOrEqual)에 그립니다. `forensic_scan_composite`(컴퓨트 8×8): `outline_px` 반경 8방향 + 1픽셀 4방향(12탭) 이웃의 ID가 다르면 외곽선, 가려진 부분은 화면 공간 점선(X-레이), 원점에서 퍼지는 파동 링(장면 깊이 역투영 거리), 파동이 지난 대상의 채움 틴트를 `final_ldr`에 직접 씁니다. 비교 모드 `mask: "jittered"`는 지터 투영으로 마스크를 그립니다(스텐실식).
- `forensic_holo_depth` → `forensic_holo`: 깊이만 쓰는 사전 패스가 홀로그램 메시의 가장 가까운 면만 자체 D32에 남기고(장면 깊이 뒤 조각은 버림), 색 패스는 그 깊이에 GreaterOrEqual·쓰기 없음으로 프레넬 `pow(1−N·V, p)`·월드 Y 스캔라인·깜박임을 가산합니다. 같은 화소에 겹친 뒷면이 다시 더해지지 않습니다(비교 모드 `prepass: false`는 사전 패스 없는 단순 가산).
- `forensic_overlay`: CPU가 궤적 선분(근평면 클리핑, 화면 픽셀 두께, 끝점 1/z)·라벨 패널·지시선·MSDF 글리프를 64 B 사각형(최대 8,192개)으로 만들어 스토리지 버퍼 하나로 올립니다. VS는 정점 없이 사각형을 펼치고, 선분은 장면 깊이 뒤에서 점선이 됩니다. 글꼴은 시스템 고정폭 글꼴(`consola.ttf` 등)을 실행 때만 읽어 `asset::build_msdf_atlas`로 굽습니다(재배포 없음).
- 그릴 것이 없으면(대상 0·홀로그램 0·오버레이 0) 패스·리소스·PSO를 만들지 않습니다. 상수는 256 B 슬롯 링(프레임 4개).

## 13. 하드웨어 등급·비RT 폴백·동적 해상도 (Phase G4-c)

- 등급: `render::classify_hardware(caps)`가 전용 메모리·`VK_KHR_ray_query`·내장 GPU 여부로 Low/Medium/High를 정합니다. 창 모드에서 저장된 설정이 없을 때만 시작 프리셋이 되고, 헤드리스·MCP는 항상 High에서 시작합니다(캡처가 PC마다 달라지지 않게).
- 에뮬레이션 RT: GTX·TITAN X/V·Quadro P/GV처럼 RT 코어 없이 확장만 노출하는 NVIDIA 어댑터는 `rhi::is_emulated_ray_tracing`으로 걸러 비RT로 취급합니다(`--allow-emulated-rt`로 해제).
- 비RT 경로: `--force-no-rt`는 장치를 만들 때 레이 트레이싱 확장을 아예 요청하지 않습니다. 이때 `--rt-gi`나 `probe_gi_enabled`는 실패하지 않고 DDGI 프로브가 컴퓨트 BVH(`SoftRayScene`, `shaders/rt/soft_trace.slang`, 셰이더 define `YR_SW_TRACE`)를 추적합니다. 반사는 SSR·IBL, 그림자는 CSM, 점광원은 디퍼드 루프입니다.
- `SoftRayScene`: 메시별 BVH(binned SAH, 깊이 30 이하)를 워커에서 한 번만 만들고, 인스턴스 트리는 바뀐 프레임에만 다시 만듭니다. 메시당 32K·합계 1M 삼각형, 인스턴스 8,192개가 상한입니다.
- 프리셋의 RT-GI: High·Ultra 전체 해상도, Medium 반해상도, Low는 가속 구조만 만들고 프로브 GI로 대신합니다. `GraphicsStatus::gi`가 실제 경로(`ibl`·`probe_software`·`probe_rt`·`rt_half`·`rt`)를 보고합니다.
- 내부 해상도: 렌더 그래프 전체가 내부 크기로 돌고 `final_ldr` 뒤에 `SpatialUpscaler`(FSR 1 EASU+RCAS)가 출력 크기로 올립니다. 배율은 사다리 {0.5, 0.59, 0.67, 0.77, 0.85, 1}뿐이고 `DynamicResolution`이 GPU 시간으로 고릅니다. 배율 1이면 업스케일러를 만들지 않습니다. 크기가 바뀌면 TAA 히스토리를 옮겨 이어 씁니다.
- 셰이더 순열 상한: `(파일, 엔트리, define 집합)`을 세어 엔트리당·프로세스당 상한을 넘는 새 순열은 컴파일 오류로 거부합니다(`asset::shader_permutation_stats`).
