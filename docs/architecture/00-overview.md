# 00. YunReal Architecture Overview

## Mission
Build an **AI-Native, AAA-Quality Game Engine** where AI coding agents and human engineers share the exact same canonical text representations, schema checks, headless GPU inspection tools, and live runtime feedback loop.

## Six Design Axioms
1. **Canonical Text Source of Truth**: Scenes (`.yun.scene.json`), prefabs (`.yun.prefab.json`), materials (`.yun.mat.json`), and render graphs (`.yun.rdg.json`) live as schema-validated UTF-8 JSON edited minimally via RFC 6902 JSON Patch. Binary packs (`.yunpak`) are derived distribution artifacts only.
2. **AI Closed-Loop Runtime**: Headless offscreen Vulkan rendering, multi-AOV capture (`lit`, `albedo`, `normal`, `roughness_metallic`, `depth`, `wireframe`, `meshlet_id`, `overdraw`, `gi_irradiance`, `physics_colliders`), per-pass GPU timestamps, deterministic fixed-step simulation, and NVIDIA FLIP perceptual visual diff are first-class engine features exposed via CLI and MCP.
3. **Disciplined C++23**: No Unreal Header Tool (UHT), no macro-heavy inheritance trees, no hidden mutable global state. Use `yr::Result<T>` (`std::expected<T, Error>`), generational `yr::Handle<Tag>`, explicit dependency injection, and compact files (<400 lines target).
4. **Data-Oriented ECS (`Flecs`)**: Flat component arrays, native `ChildOf` hierarchies, `IsA` prefab inheritance, runtime reflection, and JSON round-tripping.
5. **Modern GPU-Driven Renderer (`yr_rhi` + `yr_render` + Slang)**: `yr_rhi` wraps NVIDIA `NVRHI` + `vk-bootstrap` (Vulkan 1.4 primary, DX12 compatible), compiling Slang shaders into SPIR-V/DXIL with automated parameter reflection and declarative Render Graph barrier/aliasing management.
6. **Sub-30ms Hot-Reload Scripting (`yr_script`)**: TypeScript compiled via `esbuild` and executed in sandboxed `QuickJS-NG`, backed by auto-generated `@yunreal/sdk` `.d.ts` definitions.

## Strict Unidirectional Module Layering (Layer 4 -> Layer 0)

No lower layer may ever include headers or link libraries from a higher layer.

- **Layer 0 — Foundation**: `yr_core` (Math/GLM, `Result<T>`, `Handle<T>`, `spdlog`, `Taskflow` job system, VFS)
- **Layer 1 — Core Infrastructure**:
  - `yr_platform` (SDL3 window/input, file watch, dynamic library loader)
  - `yr_rhi` (Thin RHI facade over NVRHI + `vk-bootstrap` Vulkan 1.4 headless/windowed)
  - `yr_ecs` (`Flecs` world facade, core components, Glaze C++23 reflection & JSON schema bridge)
  - `yr_coro` (항목 221: C++23 코루틴 — 게임 스레드 스케줄러, `co_await` 프레임·시간·조건·워커 비동기·`when_all`/`race`, 취소 토큰·소유자 수명으로 프레임 파괴(RAII); `yr_core`만 참조. 런타임 연결·MCP `coro.*`는 `yr_runtime`)
  - `yr_inspector` (항목 229: 실시간 서브시스템 인스펙터 — SubsystemBrowser MIT 패턴 참고, `ISubsystemAdapter` + `SubsystemInspector` 레지스트리, 타입·범위·열거형 검증, 조회 시점 스냅샷, 기본 꺼짐 시 0 비용; `yr_core`만 참조, glaze PRIVATE. 런타임 8종 서브시스템 어댑터·MCP `inspector.*`는 `yr_runtime`)
  - `yr_camera` (Phase K: 카메라 수식 — 프레임률 독립 감쇠·임계 감쇠 스프링, 5차 다항식 이너셜라이제이션, trauma³ 펄린 셰이크·방향 킥·헤드밥·들고 찍기 질감, 36×24 mm 렌즈·심도·포커스 풀, 스플라인 돌리·룩어헤드·데드/소프트 존, 멀미 방지 설정 `Comfort`; `yr_core`만 참조. 디렉터는 `yr_narrative`, 렌더 직전 오프셋 레이어와 MCP `camera.rig`·`camera.impulse`·`camera.optics`·`camera.comfort`는 `yr_runtime`)
- **Layer 2 — AAA Subsystems**:
  - `yr_asset` (Slang compiler + reflection, `fastgltf`, `meshoptimizer`, `libktx`, `tinyexr`)
  - `yr_render` (Declarative Render Graph `yr_rdg`, Deferred PBR, IBL, CSM/PCSS, GTAO, Sky, Volumetrics, TAA/AgX, Meshlets, RT/GI)
  - `yr_physics` (Jolt Physics deterministic world & character controller; 항목 194: 관절·충돌 임펄스·CCD·통계)
  - `yr_physics_interact` (항목 194: 1인칭 잡기 `GrabConstraint`, 문·서랍·밸브·케이블·소품 `Mechanism`, ECS 연결 `InteractionWorld`; `yr_core`·`yr_ecs`·`yr_physics`만 참조)
  - `yr_animation` (`ozz-animation` v0.17.0 SIMD skeletal sampling & blending; 항목 202: Character Conditioner(A-포즈·4본·트위스트 디폼 본·극단 포즈 검수), 디폼 레이어 `CharacterRig`, 이동 보정(보폭·오리엔테이션 워핑, 거리 매칭, 타임 워핑, 2본/FABRIK 발 IK), URO `AnimLod`, VAT 굽기, `CharacterAnimator`; 항목 204: 소프트 조직 `soft_tissue`(자체 내장 격자 사면체화, XPBD 사면체 솔버, 근육 활성화))
  - `yr_anim` (Phase G3-a: `ozz-animation v0.17.0` AnimGraph·노티파이 — 1D/2D Delaunay 무게중심 블렌드 스페이스·위상 동기화, Bollo 2017 5차 다항식·임계 감쇠 스프링 이너셜라이제이션 전환, 상·하체 본 마스크(`BlendingJob` SIMD 가중치) 및 가산 레이어(`AdditiveAnimationBuilder`), 모델 공간 Two-Bone IK(`IKTwoBoneJob` v0.17 NaN-안전 soften)·다관절 Aim IK(`IKAimJob`), `MotionExtractor`/`MotionBlendingJob` 루트 모션, `AnimationBuilder::iframe_interval` IFrame 키 탐색, `TrackTriggeringJob`+`FloatTrackSamplingJob` 상승/하강 에지 노티파이(발소리·VFX·히트 윈도우 0 누락), 기본 꺼짐 시 0비용·0픽셀; `yr_core`·`yr_ecs`·`yr_animation` 참조, `ozz`/`glaze` PRIVATE. 런타임 연결·MCP `anim_graph.*`는 `yr_runtime`)
  - `yr_audio` (`miniaudio` 3D spatial audio); 항목 196: `query_sound_attenuation` 청각 브리지 — 음향 BVH 차폐·회절로 AI가 듣는 크기); Phase G3-b: `IAudioBackend`(miniaudio 0.11.26·Null), 버스 믹서·SoundCue·다이내믹 음악, `YR_ENABLE_STEAM_AUDIO`(기본 꺼짐) Steam Audio HRTF·잔향)
  - `yr_audio_gen` (항목 215, CMake `YR_ENABLE_AUDIO_GEN` 기본 꺼짐: WAV 품질 게이트(BS.1770 라우드니스·4배 트루 피크·클리핑 평탄 구간·무음·DC·클릭·스펙트럼 평탄도), 절차적 SFX 레시피 15종, misaki 규칙 C++ 이식 영어 G2P, ONNX Runtime 동적 로드 Kokoro-82M TTS(영어만), 온디맨드 모델 캐시(SHA-256 고정)·생성 결과 캐시, 게이트 실패 시 재생성(최대 3회), 성도 포먼트 합성과 `formant:`·`sfx2:`·`modal:`·`sfxcore:` 클립(Phase G3-b); `yr_core`·`yr_audio`만 참조, glaze·ONNX Runtime 헤더 PRIVATE)
  - `yr_navigation` (항목 196: Recast/Detour 타일 NavMesh — 장애물·문이 바뀐 타일만 재빌드, 경로·표면 이동 질의, RVO2 ORCA 군중 회피(DetourCrowd·없음 비교 모드); `yr_core`만 참조, 서드파티는 PRIVATE)
  - `yr_forensics` (항목 205: 포렌식 — `final_ldr`(톤매핑·TAA 뒤) 스캔 외곽선(지터 없는 객체 ID 마스크 + 컴퓨트 에지·X-레이·파동), MSDF 분석 오버레이(궤적·라벨), 깊이 사전 패스 프레넬 홀로그램, 키프레임 포즈 캐시 `PoseCache`, manifold 보로노이 사전 분할 `fracture_voronoi`; `yr_core`·`yr_rhi`·`yr_asset`·`yr_ecs`·`yr_render` 헤더·`yr_rdg`만 참조, manifold PRIVATE. ECS·물리 연결은 `yr_runtime`)
  - `yr_ai` (항목 196: AI 디렉터(긴장도·단계·접근 거부·힌트)와 청각·시각 추적자 상태 기계, ECS 연결 `AiWorld`; `yr_core`·`yr_ecs`·`yr_audio`·`yr_navigation`만 참조, 시드 결정론)
  - `yr_voxel` (항목 213: 청크 SDF 복셀 — `yr::noise` 절차 SDF + 구 편집, Transvoxel 메싱(EricLengyel/Transvoxel MIT 표, CPM 커밋 고정), LOD 잎 청크·전이 셀 이음, 워커 메싱, meshoptimizer 콜라이더 단순화; `yr_core`·`yr_asset` 정점 형식만 참조, meshoptimizer PRIVATE. 렌더·물리·ECS 연결은 `yr_runtime`)
  - `yr_facial` (항목 221: ARKit 52 블렌드셰이프 — 희소 셰이프·LBS 모프 오프셋, `*.yfacial.json` 클립·레이어 재생기, 블렌드셰이프 없는 머리 메시의 절차적 ARKit 셰이프, 음소→비짐 립싱크 폴백; `yr_core`만 참조, glaze PRIVATE. 항목 225: 타겟별 노멀 델타, 소프트 조직 격자용 모프 기저, 눈꺼풀·탄성 마스크. 스키닝 연결(`CharacterSkinning`의 얼굴 모프 단계)·MCP `facial.*`는 `yr_runtime`)
  - `yr_level_gen` (항목 229: 모듈러 룸-도어 레벨 생성기 — ProceduralDungeon MIT 패턴 참고, 정수 그리드 방 청크·문 소켓 연결 정책·`splitmix64` 결정론 시드 조립·백트래킹·루프·겹침 0/BFS 도달 검증·중복 제거 벽/문틀/정적 콜라이더/`AiNavigation` `.yun.scene.json` 빌더; `yr_core`·`yr_ecs`·`yr_asset`만 참조, glaze PRIVATE. Phase H-d 트림 시트: 옵션 `trim_sheet`이면 상자 재질 5개 대신 시트 한 장의 띠에 고정 밀도로 맞춘 병합 메시 하나로 그림(시트 규격·UV 매핑은 `yr_asset`의 `trim_sheet.hpp`). 런타임 적용·NavMesh/Jolt 검증·MCP `level.generate_modular`는 `yr_runtime`)
  - `yr_world_stream` (항목 236: 씬 전환 — 전환 상태 기계 `TransitionTracker`(진행률·완료 이벤트·페이드/문 은폐), 레벨 밖에 남는 `PersistentWorld`(진행도·인벤토리·믹서·설정·GUID 참조), 레벨+장면 ID로 만드는 `EntityGuid`와 세대 핸들 `LevelRegistry`, 타임라인 세마포어 값으로 비우는 `DeferredDestroyQueue`; `yr_core`·`yr_rhi`만 참조, glaze PRIVATE. 레벨 교체·예열·MCP `world.*`는 `yr_runtime`)
  - `yr_ui` (항목 235: 프론트엔드 UI — `IUIBackend` 추상 인터페이스 분리, RmlUi 6.3(MIT, `RMLUI_FONT_ENGINE=none`, FreeType 미사용)·`yr::asset::build_msdf_atlas`+`stb_truetype`(MIT) 커스텀 MSDF 폰트 엔진·순수 `yr::rhi` MSDF 렌더러(`shaders/ui/rmlui_msdf.slang`)·RCSS `var()`/폴백/사이클 감지·트랜지션·데이터 바인딩·키보드/패드 공간 내비게이션·다국어(`ko`/`en`/`ja`/`de`+pseudo)·오버플로우 자동 QA·비주얼 디버거; 공개 API는 `yr_core`·`yr_rhi`만 참조, RmlUi 헤더 완전 PRIVATE)
  - `yr_sequencer` (항목 239: 공간 트리거와 컷신 — 캡슐·상자·구 겹침 차이로 Enter/Stay/Exit를 만드는 `TriggerWorld`, `*.yun.seq.json` 엄격 파서·검사, 시간만의 순수 함수 `evaluate(sequence, t)`와 상태 해시, 재생·탐색·건너뛰기를 맡는 `SequencePlayer`; `yr_core`만 참조, glaze PRIVATE. 엔티티·카메라·음성·얼굴·코루틴 연결과 MCP `sequence.*`·`trigger.*`는 `yr_runtime`)
- **Layer 3 — World & Gameplay**:
  - `yr_scene` (Prefab `IsA` resolution, RFC 6902 JSON Patch engine, live hot-watch)
  - `yr_flow` (항목 235: 게임 흐름 Push/Pop 화면 스택 — Title·Save/Load(기존 `yr::ecs` 델타 세이브 슬롯 + `UserStore` CRC-32)·Loading·Gameplay·Pause·Settings(해상도·화면모드·그래픽 프리셋·음량·자막·언어)·Ending; G1-a `InputActionSystem` 우선순위 컨텍스트 스택과 `AudioSnapshotController`를 `OnFocusLost`/`OnPop`에서 단일 2단계 트랜잭션으로 원자 복원/롤백; `yr_ui`(`IUIBackend`만)·`yr_platform`·`yr_ecs`·`yr_audio` 참조)
  - `yr_script` (`QuickJS-NG` VM, TypeScript/esbuild reloader, `@yunreal/sdk` `.d.ts` generator)
- **Layer 4 — Runtime, AI Bridge & Apps**:
  - `yr_ai_bridge` (MCP server, JSON-RPC 2.0, AOV capture, GPU profiler, FLIP/SSIM diff, deterministic stepping)
  - `yr_runtime` (Fixed/variable main loop connecting Layer 2/3/4; 항목 194: `yr::FixedStepClock`·`InputLatch`(`yr_core`) 60 Hz 고정 스텝 + 선택적 렌더 보간)
  - `yunreal_cli`, `yunreal_player`, `yunreal_editor` (Dear ImGui + ImGuizmo sharing `yr_ai_bridge`)

## Delivery Milestones

| Phase | Milestone | Verification Gate |
| :--- | :--- | :--- |
| **Phase 0** | Toolchain, ADR, Docs, Schemas, Layer 0/1/2/4 Contracts | Clean MSVC 2026 + Ninja build, `ctest` 100% pass, Git initialized |
| **Phase 1** | Foundation Slice (4 parallel Orca workers) | Headless + windowed PBR helmet render with multi-AOV capture, 0 Vulkan validation errors, MCP `scene.inspect` + `render.capture_aov` passing |
| **Phase 2** | AAA PBR + RDG + TypeScript Scripting | Sponza scene at 60+ FPS on RTX 3060 Ti (Deferred PBR, IBL, CSM, GTAO, Sky, Froxel Volumetrics, TAA, AgX), <30ms TS reload, FLIP/SSIM golden pass |
| **Phase 3** | Next-Gen UE5-Class Subsystems | Meshlet + Hi-Z + Mesh Shaders, `VK_KHR_ray_query` RT shadows/reflections/GI, Jolt physics + `ozz-animation` + `miniaudio` |
| **Phase 4** | Collaborative Editor + AI Vertical Slice | ImGui live-sync editor + AI-authored playable 3D demo (`samples/03_vertical_slice`) |
