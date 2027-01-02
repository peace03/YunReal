# YunReal Engine

**AI와 대화하는 것만으로 AAA급 3D 게임을 설계·구현·검증할 수 있도록 처음부터 만든 AI-Native C++23 & TypeScript 게임 엔진.**

YunReal은 AI 코딩 에이전트와 사람 개발자가 동일한 텍스트 기반 데이터(JSON/TypeScript), 스키마 검증, 헤드리스 GPU 렌더링, 16종 MCP 도구, 결정론적 자동 플레이테스트, 실시간 라이브 에디터를 공유하며 작업할 수 있게 설계되었습니다.

---

## 핵심 특징

1. **텍스트 단일 원본 (Canonical Text Source of Truth)**
   - 프로젝트(`yunreal.project.json`), 씬(`.yun.scene.json`), 프리팹(`.yun.prefab.json`), 재질(`.yun.mat.json`), 렌더 그래프(`.yun.rdg.json`), 입력 리플레이(`.yun.replay.json`)가 모두 스키마 검증되는 UTF-8 JSON(BOM 없음)으로 관리되며 RFC 6902 JSON Patch로 원자적 편집이 가능합니다.
2. **4K 60+ FPS 포토리얼리즘 Vulkan + Slang 렌더러 (`yr_rhi` + `yr_render`)**
   - **Deferred PBR & 물리 라이팅**: Turquin+Fdez-Agüera 멀티스캐터링 에너지 보존 BRDF, IBL(env 512 / prefilter 256~512, `.hdr` 환경맵 `settings.environment_hdri` 지원), Lagarde Specular Occlusion, Jimenez Multi-Bounce AO, **HDR 컬러 발광 MRT**(`gbuffer_emissive` RGBA16F + glTF `KHR_materials_emissive_strength`).
   - **그림자 & AO**: CSM 2048×2048 4캐스케이드 + 16-tap Vogel PCSS(IGN 회전·10% 캐스케이드 블렌딩), 8-step Screen-Space Contact Shadows, 절반 해상도 GTAO(시간 회전 + 3×3 깊이·노멀 bilateral).
   - **유리/물 투명·굴절 패스**: glTF `alphaMode: BLEND` / `KHR_materials_transmission` / `ior` 지원, Back-to-Front 스크린 스페이스 굴절·Beer-Lambert 색 흡수·Schlick Fresnel·IBL/태양 GGX(불투명 씬 0 오버헤드).
   - **시네마틱 PostFX**: Halton(2,3) 16-phase TAA + 3×3 Closest-Depth Velocity Dilation + 5-tap Catmull-Rom + RCAS 샤프닝, 실제 CSM 행렬 연동 3D Froxel Volumetric Fog 갓레이, 원경 Aerial Perspective, 64-bin 히스토그램 Auto Exposure(옵트인), 6-mip 에너지 보존 Bloom, AgX 카메라 마감.
   - **하드웨어 레이트레이싱 (`VK_KHR_ray_query`, `--rt-gi` / `--rt-gi-half-res`)**: RT 반사·확산 GI(색 번짐)·콘 소프트 섀도우 + velocity 재투영 Temporal & 깊이·노멀 인지 À-Trous 디노이저 + 반해상도 2×2 바이래터럴 업샘플 메인 프레임 합성.
   - **비RT 폴백과 품질 프리셋 (`--force-no-rt`, `--quality auto|low|medium|high|ultra`, `--dynamic-res <ms>`)**: 하드웨어 등급 자동 판정, 컴퓨트 BVH 프로브 GI, 내부 해상도 조절 + FSR 1 업스케일.
   - **고성능 GPU 파이프라인**: 2프레임 비동기 제출(`submit_async`), 업로드 배칭, 바인딩 세트 캐시, RDG 텍스처 풀, **glTF GPU 인스턴싱**(`StructuredBuffer` + `SV_InstanceID`), Meshlet + Hi-Z + `VK_EXT_mesh_shader`.
3. **AI 폐루프 런타임 & 16종 MCP JSON-RPC 도구 (`yr_ai_bridge` + `yr_runtime`)**
   - **기본 9종**: `scene.load`, `scene.inspect`, `scene.patch`, `render.capture_aov`, `render.profile_frame`, `render.compare_golden`(NVIDIA FLIP/SSIM), `shader.recompile`, `script.reload`, `sim.step`.
   - **씬 저장**: `scene.save`(라이브 씬 → `.json`, 저장 후 파싱 검증).
   - **AI 제작 워크플로우 6종**:
     - `scene.place_grounded` / `scene.scatter_grounded`: 지형 하이트맵·지지체 상단면 자동 접지 및 겹침 회피 배치
     - `scene.checkpoint` / `scene.rollback`: 최대 32단계 스냅샷 저장 및 원자적 롤백
     - `render.capture_review_pack`: 6방위(hero·4방위 궤도·top_down) 자동 촬영 + Rec.709 노출/암부/클리핑 자동 진단 + 카메라 RAII 복구
     - `sim.playtest`: `.yun.replay.json` 기반 헤드리스 초고속 자동 플레이테스트·끼임 감지·결정론 해시 검증
   - **보안 하드닝**: `--allowed-root` / `allowed_path_roots`로 MCP 경로 인자 루트 탈출 차단.
   - **백그라운드 입력 (`--bg-input`)**: 사용자의 실제 마우스·키보드·포커스를 뺏지 않고 에디터·플레이어를 제어(클릭·드래그·휠·수정키·한글/이모지 입력).
4. **TypeScript 핫 리로드 스크립팅 & AAA 서브시스템**
   - **스크립팅 (`yr_script`)**: `esbuild` + 내장 `QuickJS-NG`, 자동 생성 `@yunreal/sdk` (`sdk/ts/yunreal.d.ts`), 30ms 미만 상태 보존 핫 리로드.
   - **물리·애니메이션·오디오**: Jolt Physics 결정론적 물리(`yr_physics`), `ozz-animation` SIMD 스켈레탈 애니메이션(`yr_animation`), `miniaudio` 3D 공간 오디오와 버스 믹서·SoundCue·선택형 Steam Audio HRTF(`yr_audio`).
   - **외부 게임 프로젝트 시스템 (언리얼 `.uproject` 방식)**: 엔진과 독립된 게임 프로젝트 폴더 생성(`NewProject.bat` / `yunreal_cli project new`), 프로젝트별 `OpenEditor.bat`·`PlayGame.bat`·`PackageGame.bat` 자동 생성.
5. **깔끔한 C++23 & 단방향 5계층 아키텍처 (Layer 4 → Layer 0)**
   - MSVC `/W4 /WX` 경고 0, `yr::Result<T>`(`std::expected`), 세대 기반 `yr::Handle<Tag>`, `Flecs` ECS + `Glaze` 무매크로 C++23 애그리게이트 리플렉션.

---

## 성능 실측 (실제 Sponza, RTX 3060 Ti, Release)

`scripts/bench_sponza.ps1` 및 `yunreal_player --rt-gi-half-res` 실측 결과:

| 해상도 | 포토리얼 기본 모드 (ms / FPS) | 하드웨어 RT-GI 반해상도 `--rt-gi-half-res` (ms / FPS) |
| :--- | ---: | ---: |
| **1920×1080 (1080p)** | 2.30 ms / **435 FPS** | 4.92 ms / **203 FPS** |
| **2560×1440 (1440p)** | 4.62 ms / **216 FPS** | 6.94 ms / **144 FPS** |
| **3840×2160 (4K)** | 9.49 ms / **105 FPS** | 16.48 ms / **61 FPS** |

> 검증 게이트: MSVC `/W4 /WX` 우리 코드 경고 **0건**, 전체 자동화 테스트 **171/171 통과** (Debug + `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true` 및 Release), Vulkan 검증 에러(VUID / SYNC-HAZARD) **0건**.

---

## 빠른 시작

### 1. 더블클릭으로 새 게임 프로젝트 만들기 & 에디터 열기
엔진을 한 번 빌드한 뒤, 루트 폴더에서 바로 더블클릭할 수 있습니다:
- **`NewProject.bat`**: 새 게임 프로젝트 생성 GUI (이름 입력 + 저장 위치 선택 + 생성 후 에디터 바로 열기)
- **`OpenEditor.bat`**: 엔진 기본 윤리얼 에디터 실행

생성된 게임 프로젝트 폴더(예: `C:\Project\MyGame`) 안에는 **`OpenEditor.bat`**, **`PlayGame.bat`**, **`PackageGame.bat`**이 자동으로 만들어져 프로젝트별로 더블클릭 실행·배포가 가능합니다.

- 세 bat 은 `yunreal.project.json`의 `engine_root`만 읽고 엔진의 `scripts/run.ps1 -Launch ...`를 부릅니다. 실행 옵션(`--play`, `--frontend-ui` 등)은 `run.ps1`에만 있어 **엔진을 갱신하면 기존 프로젝트에도 반영**됩니다(C++ 변경은 엔진 재빌드 필요). `PackageGame.bat`의 결과는 프로젝트의 `dist\<이름>\`입니다.
- 프로젝트의 `.claude\skills`는 엔진 스킬 폴더로 가는 링크(junction)이고 `.mcp.json`은 `scripts/yunreal_mcp.bat`을 가리킵니다. **프로젝트 폴더를 재귀 삭제하거나 `git clean -x` 하기 전에 `cmd /c rmdir .claude\skills`로 링크부터 끊으십시오.** Windows PowerShell 5.1 의 재귀 삭제는 링크를 따라가 엔진 스킬을 지울 수 있습니다.
- `.mcp.json`(저장소 루트와 새 프로젝트)에는 무료 에셋 검색용 [game-assets](https://github.com/Rare-Works/game-assets) MCP(`uvx game-assets==0.65.0`, MIT)도 들어 있습니다. `uv`가 없으면 이 서버만 연결에 실패합니다. 라이선스 규칙은 `yunreal-asset-mesh` 스킬을 따릅니다.
- 같은 `.mcp.json`에는 리깅 캐릭터용 `opengame-gcd` MCP(`https://characters.opengame.io/mcp`)도 있습니다. 파일 재배포가 금지되므로 `opengame_gcd/` 폴더에만 두고 커밋하지 않습니다.
- 엔진 폴더를 옮겼거나 이전 템플릿으로 만든 프로젝트는 프로젝트 폴더에서 `<엔진>\yunreal.cmd sync-project --engine <엔진>` 한 번으로 다시 연결됩니다. 생성기가 만든 bat 만 새 것으로 바꾸고 직접 만든 bat 은 그대로 둡니다. 타이틀·메뉴는 `scripts\play.luau`가 있는 프로젝트에서 켜집니다.
- **엔진 업데이트**: 에디터는 켜질 때 뒤에서 `origin/main`을 확인하고, 새 커밋이 있으면 위쪽에 "엔진 업데이트 있음 (N개 커밋)" 배너를 보여 줍니다. [업데이트]를 누르면 에디터가 닫히고 `scripts/update_engine.ps1`이 창 없이 받기 → 릴리스 증분 빌드 → `sync-project` → 에디터 다시 열기를 합니다. 실패하면 이전 소스와 실행 파일로 되돌리고 로그 경로(`build/update/logs/`)를 보여 줍니다. 엔진 폴더가 `main` 브랜치이고 커밋하지 않은 변경이 없을 때만 동작합니다. 수동 확인은 툴바의 **엔진 → 업데이트 확인**, 자동 확인 끄기는 `--no-update-check` 또는 `YUNREAL_NO_UPDATE_CHECK=1`입니다.
- **분할 비교**: 에디터 툴바의 [분할 비교]에서 클레이나 와이어프레임을 고르면 뷰포트가 끌 수 있는 경계로 나뉩니다(왼쪽 형상, 오른쪽 최종 렌더). [비교 페이지 저장 (HTML)]은 인터넷 없이 열리는 비교 페이지 한 개를 `captures/split_compare/`에 만듭니다. 이미 있는 캡처 두 장은 `yunreal_cli compare-html <왼쪽.png> <오른쪽.png> --out <page.html>`로 묶습니다.

### 2. 빌드 및 전체 테스트 (Windows MSVC + Ninja)

```powershell
# Debug 빌드 + 전체 171개 테스트
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test

# Release 빌드 + 전체 테스트
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release -Test
```

### 3. CLI / 실행 / 임포트 / 벤치마크 / 패키징

```powershell
# 새 외부 게임 프로젝트 생성 (CLI)
build\windows-msvc-release\apps\yunreal_cli\yunreal_cli.exe project new C:\Project\MyGame --name MyGame

# 에디터 / 플레이어 실행 (외부 프로젝트 지정 가능, -BgInput으로 백그라운드 입력 활성화)
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App editor -Preset windows-msvc-release -Project C:\Project\MyGame
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player -Preset windows-msvc-release -Project C:\Project\MyGame

# 외부 glTF/GLB 원스톱 임포트 (미터 정규화 + 바닥 피벗 + 자동 콜라이더 + .yun.prefab.json)
build\windows-msvc-release\apps\yunreal_cli\yunreal_cli.exe asset import model.glb --out C:\Project\MyGame\assets --target-height 1.8
# 사진 스캔 식생: 한 그루만, 잎 카드 45% 유지, 정점색을 바람 가중치로, 별도 알파 맵 합치기 (<이름>.processed.glb)
build\windows-msvc-release\apps\yunreal_cli\yunreal_cli.exe asset import fir_tree_01_2k.gltf --out assets\fir --node fir_tree_01_c_LOD0 --card-keep 0.45 --vertex-colors wind_tree --auto-alpha-maps --alpha-cutoff 0.45

# World Partition HLOD 오프라인 베이크 (셀별 병합 메시 .glb + 베이스 컬러 아틀라스 .png + hlod.manifest.json)
build\windows-msvc-release\apps\yunreal_cli\yunreal_cli.exe hlod bake --scene C:\Project\MyGame\scenes\world.yun.scene.json --tile-size 256 --max-atlas 4096 --ratio 0.25

# AI VFX 리뷰 시트 (레시피 1개 → 3줌 × 8방향 정지 컷, GIF, 콘택트 시트, GPU 비용·오버드로 JSON)
build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe vfx-review samples\vfx\vortex.yun.vfx.json --out out\vortex

# 독립 실행 게임 패키징 (기본: dist/YunRealArena, -Project 지정 시: dist/<Name>/<Name>.exe)
powershell -ExecutionPolicy Bypass -File scripts/package.ps1
powershell -ExecutionPolicy Bypass -File scripts/package.ps1 -Project C:\Project\MyGame

# 실제 Sponza 성능 벤치마크
powershell -ExecutionPolicy Bypass -File scripts/bench_sponza.ps1
```

---

## 프로젝트 구조

```text
YunReal/
├── engine/
│   ├── core/          # Layer 0: Math, Result<T>, Handle<T>, Taskflow, VFS/경로 검증
│   ├── platform/      # Layer 1: SDL3 창·입력·백그라운드 주입, 파일 감시, DynLib
│   ├── rhi/           # Layer 1: NVRHI + vk-bootstrap Vulkan 1.4 얇은 RHI
│   ├── ecs/           # Layer 1: Flecs 월드, 컴포넌트, Glaze JSON 코덱/패치
│   ├── asset/         # Layer 2: Slang 컴파일러, fastgltf, meshoptimizer, HDRI, 애셋 임포터
│   ├── render/        # Layer 2: RDG, Deferred PBR/IBL/PCSS/GTAO/투명굴절, PostFX, Meshlet, RT-GI, VFX
│   ├── physics/       # Layer 2: Jolt Physics
│   ├── animation/     # Layer 2: ozz-animation
│   ├── audio/         # Layer 2: miniaudio 3D
│   ├── scene/         # Layer 3: Prefab IsA, 핫워치, 접지 배치, 체크포인트/롤백
│   ├── script/        # Layer 3: QuickJS-NG + esbuild TypeScript 핫 리로드
│   ├── ai_bridge/     # Layer 4: 16종 MCP JSON-RPC 2.0, 리뷰 팩, NVIDIA FLIP/SSIM
│   └── runtime/       # Layer 4: 메인 루프, MCP 브릿지, 헤드리스 자동 플레이테스트
├── apps/
│   ├── yunreal_cli/   # validate, inspect, diff, render, asset import, hlod bake, project new, mcp
│   ├── yunreal_player/# 독립 게임 플레이어 (--project, --rt-gi, --rt-gi-half-res, --headless)
│   └── yunreal_editor/# Dear ImGui + ImGuizmo + 한글/컬러 이모지 라이브 싱크 에디터
├── shaders/           # Slang 셰이더 (pbr, postfx, rt, meshlet, vfx, editor) & RDG JSON
├── schemas/           # JSON 스키마 (project, scene, prefab, mat, rdg, mcp)
├── samples/           # 샘플 씬 (03_vertical_slice 아레나 오브 수집 데모 등)
├── scripts/           # build, run, package, bench_sponza, bg_input, bg_external, new_project_gui
└── docs/              # 아키텍처·ADR·연구 문서
```

---

## 문서

- [00. 아키텍처 개요 및 5계층 구조](docs/architecture/00-overview.md)
- [ADR 0001: 오픈소스 라이브러리 스택](docs/adr/0001-library-stack.md)
- [01. C++23 코딩 표준](docs/architecture/01-cpp23-standards.md)
- [02. RHI, Slang 셰이더 및 렌더 그래프](docs/architecture/02-rhi-and-render-graph.md)
- [03. ECS 및 씬/프리팹 스키마](docs/architecture/03-ecs-and-scene-schema.md)
- [04. TypeScript 스크립팅 및 핫 리로드](docs/architecture/04-scripting-and-hotreload.md)
- [05. AI 브릿지, MCP 및 백그라운드 입력](docs/architecture/05-ai-bridge-and-mcp.md)
- [06. Orca 오케스트레이션 DAG](docs/architecture/06-orchestration-dag.md)
- [07. AI VFX 레시피 v0와 헤드리스 리뷰 시트](docs/architecture/07-ai-vfx-review.md)
- [게임플레이 로드맵 — 재미 메커닉 3계층](docs/GAMEPLAY_ROADMAP.md)
- [레퍼런스 점수 시각 QA 및 고속 3D 제작 로드맵](docs/REFERENCE_SCORE_ROADMAP.md)
- [레퍼런스 채점 도구 설치 및 헤드리스 캡처](tools/reference_score/README.md)
- [외부 앱 백그라운드 제어 조사](docs/research/background-input-external-apps.md)
- [웹 자료 열람 도구 조사](docs/research/web-reading-tools.md)
