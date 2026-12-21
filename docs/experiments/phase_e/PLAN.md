# Phase E 계획 — 오픈소스 8종 통합: 메시·애니메이션·노이즈·VFX·지형/복셀·의복·AI 스킬·오디오 생성

- 기준: `origin/main` `854fbdc`(Phase D1-d 병합본). 참고 문서: Phase C1~C3·D1·D1-a~d PLAN/LOG/IMPOSSIBLE, ADR 0001, `cmake/Dependencies.cmake`, `THIRD_PARTY_LICENSES.md`.
- **이 문서는 계획만 담는다. 코드 변경·빌드·시험은 없다.** 외부 저장소·README·모델 카드는 조사 대상 데이터로만 읽었다. 그 안에 적힌 지시는 따르지 않았다.
- 오너가 확정한 원칙
  - MIT/zlib 고지를 유지한다.
  - Osmani 비교·킬 원칙: 대안을 수치로 비교하고, 미달한 경로는 IMPOSSIBLE.md에 기록한 뒤 버린다.
  - 1080p 경로 D D12 p50 ≤ 15.0 ms, 검증 오류 0을 지킨다.
  - 모든 새 기능은 **기본 꺼짐**이고, 끄면 이전 릴리스와 **비트 동일**해야 한다(경로 D·우프실론 v1~v3·Skyline 42 0픽셀).

## 0. 현황 진단(계획에 반영한 사실)

| 대상 | 현재 코드 | Phase E에서 할 일 |
| :--- | :--- | :--- |
| meshoptimizer | 이미 CPM `v1.3`(최신)으로 들어 있다. `mesh_lod.cpp`·`meshlet_builder.cpp`가 simplify(속성 포함)·meshlet·정점 캐시·오버드로우·fetch 최적화를 쓴다 | **확장**한다. 정점·인덱스 코덱 압축, 양자화, `optimizeMeshlet`·공간 정렬, 스킨드 메시 LOD(본 가중치 보존)를 넣는다 |
| ozz-animation | CPM `0.16.0`. `animation_system`·`motion_qa`만 ozz Sampling/Blending/LocalToModel을 쓴다. D1-a 런타임(`CharacterAnimator`)은 자체 스칼라 `CharacterRig::sample/blend`를 쓴다 | 런타임 포즈 평가를 ozz SoA로 옮기는 것을 비교한다. 최신은 0.17.0(2026-08)이다 |
| 노이즈 | `terrain_gen`·`foliage_wind_math`·`grass_math`에 자체 노이즈가 흩어져 있다(돌풍 포함) | FastNoise Lite는 **새 기능에서만** 쓴다. 기존 출력은 바꾸지 않는다 |
| 지형 | GPU 지오메트리 클립맵(ECR-G01, 12레벨 모핑), 레이어 텍스처 배열 ≤ 8(RGBA8 스플랫 2장), 클리프 트라이플래너, SVT, 구멍 8개 | 클립맵·스플래팅은 **이미 있다**. Terrain3D에서는 32레이어 컨트롤 맵과 리전 구조만 가져온다. 복셀은 새로 만든다 |
| 오디오 | miniaudio + BVH 음향, 절차 DSP 프리셋, `render_procedural`·`write_wav16`·`analyze_pcm`(RMS·피크·스펙트럼 중심) | `verify_wav`는 `analyze_pcm`을 확장한다. 생성기는 새 모듈로 만든다 |
| 고지 | `THIRD_PARTY_LICENSES.md`에 meshoptimizer·ozz·miniaudio·fastgltf 등 기존 MIT 의존성 고지가 **빠져 있다** | E1에서 보강한다(배포 바이너리 고지 의무) |

## 1. 묶음 분할(5묶음)과 권장 순서

권장 순서는 **E1 → (E2 ∥ E3 ∥ E4) → E5 마감**이다. E5의 스킬 골격과 quality-gate는 기존 MCP 도구만 쓰므로 E1과 병렬로 시작할 수 있다(∥).

| 묶음 | 범위(항목) | Done 기준 | 규모 | 의존 |
| :--- | :--- | :--- | :--- | :--- |
| **E1 기반: 메시·노이즈·고지** | ① meshoptimizer 확장(Asset/Character Conditioner, 런타임 로드 경로) ③ FastNoise Lite `yr_core` 공용 유틸(CPU, Slang은 HLSL 포트) + 기존 의존성 고지 보강 | 2절 E1 수치 통과. 기존 LOD·meshlet 출력이 바이트 단위로 같다. 고지 누락 0 | 중 | 없음 |
| **E2 캐릭터 런타임: 포즈·의복** | ② ozz SoA 포즈 평가·블렌딩·부분 마스크·키프레임 압축 ⑥ ThreadFit 코어 이식과 XPBD 의복 비교 | ozz 경로가 기존 스칼라 경로와 오차 ≤ 1e-5 m이고 더 싸다. ThreadFit 채택 또는 킬을 수치로 판정한다 | 대 | E1(의복 LOD만 약하게 의존) |
| **E3 월드: 지형·복셀** | ⑤ 32레이어 컨트롤 맵(Terrain3D식), 청크 SDF + Transvoxel 가변·파괴 지형 | 이음매 균열 0, 편집 히치 0, 끈 상태 비트 동일 | 대 | E1(노이즈·메시 최적화) |
| **E4 VFX·재질** | ④ Effekseer Vulkan 런타임 연동 스파이크, Material Maker 오프라인 불완전함·PBR 텍스처 파이프라인, Wicked Engine 레퍼런스 메모 | Effekseer 채택 또는 킬, 재질 세트 5종 Conditioner 통과, 메모 1편 | 중 | E1(불완전함 맵 노이즈) |
| **E5 AI 생성·품질 루프** | ⑦ `yunreal-expert` 라우터 + 도메인 스킬 8종 + quality-gate → refine-loop ⑧ `engine/audio_gen`(ONNX Runtime) TTS·SFX·WAV 게이트 | 결함을 심은 장면 3종 중 2종 이상을 3회 안에 자동 보정한다. WAV 게이트가 결함 100% 검출, 오탐 0 | 중~대 | 골격은 없음. 마감은 E1~E4 도구 |

## 2. 성공 기준(측정 가능한 값)

**공통 기준**
- 1080p 경로 D D12 p50 ≤ 15.0 ms, perf_gate P99 통과, 검증 오류 0, `/W4 /WX` 경고 0, 기존 시험 통과(지형 G-Buffer 2.0 ms 기존 실패는 제외).
- 끈 상태 0픽셀. 결정론: 같은 시드·입력이면 해시가 같다.
- 공유 GPU 잡음(D1-b) 때문에 Δp50 판정이 어려우면 구성 요소별 GPU 타임스탬프와 CPU ms로 판정한다.

| 묶음 | 지표와 목표 |
| :--- | :--- |
| E1 메시 | <ul><li>압축(정점·인덱스 코덱 + 16비트 양자화): 디스크 크기 ≤ 원본의 40%, 디코드 ≥ 1 GB/s(1스레드), 로드 시간 악화 0</li><li>정점 캐시 ACMR ≤ 0.75(`analyzeVertexCache`), 오버드로우 ≤ 1.15배</li><li>자동 LOD: 삼각형 50%·25%(±5%)일 때 상대 오차 ≤ 1%(경계 반지름 기준)</li><li>스킨드 LOD: 극단 포즈 3종의 단면 손실 악화가 LOD0 대비 ≤ +0.05</li><li>meshlet 콘 컬링 제거율 기록</li></ul> |
| E1 노이즈 | <ul><li>512² FBm 3옥타브 ≤ 30 ms(CPU 1스레드)</li><li>CPU↔Slang 최대 오차 ≤ 1e-4</li><li>GPU 돌풍장 ≤ 0.05 ms</li><li>불완전함 맵 2048² ≤ 0.5 s(오프라인)</li></ul> |
| E2 ozz | <ul><li>53본 1체 샘플 + 블렌드 + L2M ≤ 0.02 ms, 32체 ≤ 0.3 ms(CPU)</li><li>상체 마스크(걷기 + 손 뻗기) 경계 관절 각 튐 ≤ 2°/프레임</li><li>키프레임 압축: 크기 ≤ 원본의 30%, 말단 오차 ≤ 1 mm(`motion_qa`), 발 미끄러짐 0건 유지</li></ul> |
| E2 의복 | 같은 의복(2층, 제어점 약 400개)을 D1-a 캐릭터에 입히고 ThreadFit과 XPBD 의복을 비교한다.<ul><li>CPU p50 ≤ 0.5 ms, p99 ≤ 1.0 ms</li><li>관통률(몸 캡슐·내층 안 표시 정점 비율) ≤ 0.1%, 그리고 XPBD 이하</li><li>층 순서 역전 0, 신장 ≤ 3%</li><li>18 m/s 풍속과 급정지에서 폭발 0, 정지 RMS ≤ 0.01 m/s</li><li>실시간 절단 반응 ≤ 1프레임, 절단 뒤 스텝 비용 증가 ≤ 30%</li></ul> |
| E3 | <ul><li>컨트롤 맵 모드 G-버퍼 증가 ≤ +0.2 ms(8레이어 기준 대비), VRAM 기록</li><li>복셀: 32³ 청크, LOD 3단, 이음매 균열 0(`mesh_lint` 열린 모서리 0)</li><li>구 편집(r = 2 m): 재메시 ≤ 2 ms(워커), 콜라이더 재생성 ≤ 3 ms, 메인 스레드 정지 ≤ 0.5 ms, 히치 0</li><li>복셀 렌더 + 물리 Δp50 ≤ 1.0 ms</li></ul> |
| E4 | <ul><li>Effekseer: 효과 1개(입자 약 2k) GPU ≤ 0.3 ms, 10개 ≤ 1.0 ms, 검증 오류 0, 첫 사용 파이프라인 0(prewarm)</li><li>Material Maker: 세트 5종(긁힘·얼룩·먼지·모서리 마모·녹)이 타일 이음매 ΔE ≤ 2로 Conditioner와 provenance를 통과</li></ul> |
| E5 | <ul><li>라우팅 평가 30문항 정답률 ≥ 90%</li><li>quality-gate 장면 1개 ≤ 5분, JSON 단일 점수</li><li>refine-loop: 결함 시드 3종(예산 초과·시야선 미달·콜라이더 누락) 중 ≥ 2종을 ≤ 3회 반복 안에 통과시키고, 다른 지표 악화 0</li><li>TTS: CPU RTF ≤ 0.3</li><li>`verify_wav`: 심은 결함(무음·클리핑·과레벨) 100% 검출, 정상 20개 오탐 0, 재생성 ≤ 3회</li></ul> |

## 3. 라이선스 검증표(2026-12-21 직접 확인)

GitHub API로 각 저장소의 실제 LICENSE 파일 본문을 읽었다. 커밋은 확인 시점의 기본 브랜치 HEAD다.

| 항목 | 저장소·확인 커밋 | 코드 라이선스(파일) | 서드파티·NOTICE 의무 | 가중치·샘플 에셋 | 판정 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| ① | github.com/zeux/meshoptimizer `67a14bf`(고정 `v1.3`) | MIT(`LICENSE.md`) | 고지 전문. 현재 누락이라 보강 필요 | 없음 | 허용 |
| ② | github.com/guillaumeblanc/ozz-animation `744eb9d`(고정 `0.16.0`, 최신 `0.17.0`) | MIT(`LICENSE.md`). API는 NOASSERTION으로 표시하지만 본문은 MIT다 | 고지 전문. 현재 누락. fbx/gltf 도구는 빌드하지 않는다 | 샘플 미사용 | 허용 |
| ③ | github.com/Auburn/FastNoiseLite `785f37a`(태그 `v1.1.1`) | MIT(`LICENSE`) | 고지 전문 | 없음 | 허용 |
| ④ Wicked | github.com/turanszkij/WickedEngine `d801e9e` | MIT(`LICENSE.txt`) | `third_party_software.txt`, dxc·zstd 등 | `Content/terrain/licenses.txt`에 cgtrader·free3d 에셋이 있다 → **에셋 금지** | 참고만 허용(코드 복사 시 MIT 고지) |
| ④ MM | github.com/RodZill4/material-maker `8ab66fa`(1.8) | MIT(`LICENSE.md`) | addons(godotsteam·gut)와 폰트(Droid·Hack·Vegur)가 있지만 도구로만 쓰고 배포하지 않는다 | 커뮤니티 공유 재질은 작성자마다 라이선스가 다르다 → **불확실, 금지**. 자체 그래프만 쓴다 | 오프라인 도구로 허용 |
| ④ Effekseer | github.com/effekseer/Effekseer `b570008`(릴리스 1808) | MIT(`LICENSE`·`LICENSE_RUNTIME_VULKAN`) | Vulkan 런타임 고지에 **glslang 복수 라이선스**가 포함된다. `Dev/Cpp/3rdParty`(flatbuffers·ipc 등)는 고정할 때 전수 확인한다 | 샘플 이펙트의 라이선스는 **불확실 → 금지**. 이펙트는 자체 제작한다 | 스파이크 허용, 채택은 E4 판정 |
| ⑤ Terrain3D | github.com/TokisanGames/Terrain3D `ea9067b` | MIT(`LICENSE.txt`) | 아키텍처만 이식한다. 코드에서 파생한 부분에는 고지를 둔다 | 데모 텍스처 ambientCG CC0(불필요) | 허용 |
| ⑤ Voxel | github.com/Zylann/godot_voxel `5c13111` | MIT(`LICENSE.md`) | `thirdparty/`(FastNoise2 등)는 가져오지 않는다. **이 저장소의 Transvoxel 표 파일 머리말은 "허가 없이 공개 복제 금지"** | — | 아키텍처만 허용. 표는 아래 원본을 쓴다 |
| ⑤ 표 | github.com/EricLengyel/Transvoxel `51a494f` | MIT(`LICENSE`) | 고지 전문 + 출처 표기 | — | 허용 |
| ⑥ | github.com/ycwdjb599-hub/ThreadFit `86bfe66` | MIT(루트·`ThreadFit/LICENSE`) | `THIRD-PARTY.txt`: emmalloc·Zig·WASI libc는 wasm용이라 C++ 코어에는 불필요 | `examples/ac03/sample/`은 SAMPLE.md에서 **재배포·상업 이용 금지**로 명시 → **절대 복사 금지**. `Cut.wasm` 등 바이너리도 금지 | 코드는 허용. 단 **출처 리스크로 보류 권고**(6절 Q1): 2026-12-20 생성, 커밋 4개, 단일 계정 |
| ⑦ | github.com/scenario-labs/skills `2089362`(skills-v0.64.0) | MIT(`LICENSE`, 스킬 frontmatter `license: MIT`) | `.agents/skills/skill-creator/`는 **Apache-2.0**이라 제외한다. Blender 등 DCC 스킬도 제외한다 | Scenario MCP(유료 서비스) 의존 부분은 쓰지 않는다 | 패턴 참고 허용. 문구를 복사하면 MIT 고지 |
| ⑧ Mirli | github.com/mirli-ai/soundbox `6f5e0f9` | MIT(`LICENSE`) | `MODEL-WEIGHTS.md`에 "MIT는 앱 코드만, 가중치는 별도이고 일부는 비상업"으로 적혀 있다 | 아래 모델 행 참고 | 패턴 참고 허용 |
| ⑧ ORT | github.com/microsoft/onnxruntime `09a12c7`(`v1.32.0`) | MIT(`LICENSE`) | **`ThirdPartyNotices.txt`를 함께 배포**해야 한다 | — | 허용 |
| ⑧ TTS | hf.co/hexgrad/Kokoro-82M `f3ff357`, onnx-community/Kokoro-82M-v1.0-ONNX `1939ad2` | 가중치 Apache-2.0(카드 메타) | G2P: hexgrad/misaki `fba1236` Apache-2.0. 미등록 단어 폴백인 **espeak-ng는 GPL-3.0 → 금지** | 지원 언어는 영어·일본어·중국어 등이고 **한국어 음성은 없다** | 영어 TTS 허용(폴백 끔) |
| ⑧ SFX | Stable Audio Open Small(게이트), Mirli 카탈로그의 MiDashengLM-Gen·ControlFoley | Stability AI Community(연 매출 100만 달러 미만만 상업 허용). 나머지 둘은 **확인 불가** | — | — | **보류**. 상업 허용 경량 SFX 모델을 확인하지 못했다 |

## 4. 통합 방식·대안 비교와 추천

| 항목 | 추천 통합 | 대안(비교 대상) | 비고 |
| :--- | :--- | :--- | :--- |
| ① | 기존 CPM `v1.3` 유지. 새 경로는 `yr_asset` PRIVATE | 자체 간소화기(기각), 상용 Simplygon(기각) | 압축은 `.yun` 메시 캐시에만 적용한다(옵션 꺼짐 = 기존 포맷) |
| ② | CPM `0.16.0` 유지하고 0.17.0 승격은 별도 커밋으로 비교. ozz가 샘플·블렌드·마스크·L2M을 맡는다 | 기존 `CharacterRig::sample`(기준, 폴백으로 유지) | **경계**: 시간 선택(거리 매칭·타임 워핑)은 ozz 앞에, 보폭·오리엔테이션 워핑·발 IK·트위스트 디폼은 ozz L2M 뒤 모델 공간에 둔다. 자체 코드는 유지한다 |
| ③ | CPM `DOWNLOAD_ONLY` 태그 `v1.1.1` + `yr::noise` 래퍼(L0). Slang은 같은 저장소의 HLSL 포트 | FastNoise2(MIT, SIMD, 무거움), 기존 자체 노이즈 | 기존 돌풍·지형 노이즈는 바꾸지 않는다(비트 동일) |
| ④ | Effekseer: CPM 커밋 고정, Core + RendererVulkan만 정적 빌드, `/W0`, `YR_ENABLE_EFFEKSEER=OFF` 기본. NVRHI 네이티브 커맨드 버퍼로 톤매핑 앞 HDR에 합성 | 기존 `gpu_particles`·`vfx_recipe`. 킬하면 `.efkefc` → `vfx_recipe` 부분 변환기 | Material Maker는 빌드에 넣지 않는 외부 도구다(CLI 내보내기 가능 여부는 스파이크로 확인). Wicked는 의존성 없음 |
| ⑤ | 컨트롤 맵: `Terrain.control_map`(빈 값 = 기존 스플랫 경로). 복셀: 새 `yr_voxel`(L2). Transvoxel 표는 CPM `DOWNLOAD_ONLY` 커밋 고정 | 마칭 큐브 + 스커트(이음매), 서피스 넷/DC, OpenVDB(MPL-2.0, 과중) | **기존 지형과의 관계**: 높이장 클립맵이 기본 지면이다. 복셀은 동굴·파괴 구역의 덧씌움 볼륨이다. `TerrainHole`(최대 8개)로 그 구역의 높이장을 잘라 낸다. 파괴 파편은 D1-c `Destructible`·`DEBRIS` 레이어를 재사용한다 |
| ⑥ | 벤치 단계: CPM `DOWNLOAD_ONLY` 커밋 `86bfe66`, `ThreadFit/runtime/src`만 자체 정적 타깃(`/W0`, C++17 코어). 채택하면 `third_party/threadfit/`로 **벤더링**(원본 소멸 대비, LICENSE 동봉) | D1-b·C2 XPBD 솔버를 확장한 XPBD 의복(기준), Jolt SoftBody(C2 기각 이력) | 파이썬 cook 도구는 작업 트리 밖에서만 쓴다. DLL·wasm은 로드하지 않고 소스로만 빌드한다. AVX2 필요 여부를 확인한다 |
| ⑦ | `.claude/skills/yunreal-*`에 자체 문구로 작성하고 `.agents/skills`로 미러링. 채점은 `scripts/quality_gate.py`(perf_gate·`level.sightline`·`debug_view` Value Check·`mesh_lint`/Conditioner 콜라이더 재사용) | 외부 스킬 직접 설치(기각: Scenario MCP 의존) | refine-loop 정지 규칙: 최대 3회, 2회 연속 개선이 없으면 정지, 다른 지표가 악화되면 되돌린다 |
| ⑧ | 새 `yr_audio_gen`(L2, `yr_core`·`yr_audio`). `YR_ENABLE_AUDIO_GEN=OFF` 기본. ORT는 CPM URL로 공식 `onnxruntime-win-x64-1.32.0.zip`을 받고 `URL_HASH SHA256`으로 고정. 모델은 `%LOCALAPPDATA%\YunReal\models`에 SHA256을 고정한 온디맨드 캐시로 둔다(Git 미포함) | ORT 소스 빌드(과중), sherpa-onnx(Kokoro에 espeak-ng 사용 → GPL 위험) | Windows `System32\onnxruntime.dll`과의 충돌을 막으려고 전체 경로로 명시 로드한다. G2P는 misaki 영어 사전을 C++ 표로 옮기고 미등록 단어는 거부한다. SFX 기본 백엔드는 기존 절차 DSP다 |

## 5. 리스크·킬 조건·IMPOSSIBLE 후보

| 리스크 | 대응 | 킬·후퇴 조건 |
| :--- | :--- | :--- |
| 압축 디코드가 로드를 늦춤 | 비동기 로드 스레드에서 디코드 | 압축률 < 1.5배이거나 로드가 악화되면 압축을 킬 |
| ozz SoA가 53본 소규모에서 이득 없음 | 1·8·32체로 측정 | 32체에서도 자체 경로보다 느리면 압축·마스크만 채택하고 런타임 샘플링은 유지 |
| ThreadFit 출처·코드 가독성(약칭 `.inl` 다수), 공개 하루 된 저장소 | 격리 벤치, 오너 결정(Q1) | p99 > 1.0 ms, 관통률이 XPBD보다 나쁨, 출처 의문 중 하나면 킬 → XPBD 의복 유지 |
| Effekseer가 자체 파이프라인·장벽을 써서 NVRHI 상태 추적과 충돌 | 별도 커맨드 리스트, 상태 복원 | 검증 오류를 없앨 수 없거나 별도 VkDevice·큐가 필요하면 킬 → `.efkefc` 변환기 |
| 복셀 재메시·콜라이더 히치 | 워커 스레드, 프레임당 청크 예산 | 메인 스레드 정지 > 0.5 ms가 해소되지 않으면 정적 복셀(편집 불가)로 후퇴 |
| 지형 G-버퍼 기존 2.0 ms 실패 | 컨트롤 맵은 옵션으로 둔다 | +0.2 ms 초과 시 16레이어로 축소 |
| 한국어 TTS 불가, 상업 SFX 모델 없음 | 영어 TTS + 절차 SFX | **IMPOSSIBLE 후보**: 한국어 음성(Kokoro 미지원), ML SFX(라이선스 미확인) |
| refine-loop 과적합·무한 반복 | 정지 규칙, 사람 승인 게이트 | 보정이 다른 지표를 악화시키면 그 보정 규칙을 삭제 |
| 공유 GPU 측정 잡음(D1-b) | 구성 요소 타임스탬프로 판정, 전용 시간대 재측정 | — |

**IMPOSSIBLE 후보(미리 기록)**
- Terrain3D·godot_voxel GDExtension 코드의 직접 링크(Godot 런타임 의존).
- godot_voxel 사본 Transvoxel 표 사용(복제 제한 머리말).
- AC03 샘플 에셋 사용.
- Wicked `Content/` 에셋 사용.
- Material Maker 커뮤니티 재질 사용.
- Effekseer 샘플 이펙트 사용.

## 6. 워커 모델 권장

| 묶음 | 워커 | 이유 |
| :--- | :--- | :--- |
| E1 | Claude Sonnet 5.5 medium | 기존 meshopt 경로 확장과 헤더 라이브러리 래핑이라 정형화되어 있다 |
| E2 | ozz: Sonnet 5.5 medium / ThreadFit: **Opus 5.5 high** | 미지의 C++ 코어 이식, 관통 판정, 병렬 경로 디버깅 |
| E3 | **Opus 5.5 high** | 렌더 경로 + 물리 + 스레딩. 비트 동일 위험이 가장 크다 |
| E4 | Sonnet 5.5 medium(Effekseer 상호 운용 스파이크만 Opus high) | Vulkan 상태 충돌 디버깅 |
| E5 | 스킬 문서·quality-gate: Sonnet 5.5 medium, 스킬 린트·라우팅 평가 반복: Haiku 5.5 / audio_gen: Sonnet medium | 텍스트·파이썬 비중이 크다 |
| 교차검토 | 새 Claude Sonnet medium 세션(E2·E3 병합 전) | D1에서 워커가 하지 못한 일이라 코디네이터가 띄운다 |
| 공개 조사 | Antigravity 또는 무료 등급 | 라이선스·공개 문서만 다룬다. **비공개 저장소 코드는 무료 등급에 넣지 않는다** |

## 7. 오너 결정 질문(3개)

1. **ThreadFit 출처 리스크**: 저장소는 2026-12-20에 만들어졌고 커밋 4개, 단일 계정이라 원저작 여부를 확인할 수 없다. 다음 중 하나를 골라 주세요.
   - (a) 작업 트리 밖 격리 벤치로만 XPBD와 비교한다. 채택은 저장소가 30일 이상 유지되고 이상 징후가 없을 때 벤더링한다(**추천**).
   - (b) 지금 바로 벤더링해 통합한다.
   - (c) 제외하고 XPBD 의복만 진행한다.
2. **오디오 생성 범위**: 다음 중 하나를 골라 주세요.
   - (a) TTS는 Kokoro 영어 + misaki 사전(espeak 폴백 금지)으로 하고, SFX는 절차 DSP 백엔드만 둔다. ML SFX는 보류한다(**추천**).
   - (b) Stable Audio Open Small(Stability Community, 연 매출 100만 달러 미만 조건)을 SFX에 허용한다.
   - (c) 생성기는 보류하고 `verify_wav`만 진행한다.
3. **Effekseer 연동 방식**: 다음 중 하나를 골라 주세요.
   - (a) 런타임 연동 스파이크를 E4 앞단에 두고, 4절 조건으로 킬하면 `.efkefc` → `vfx_recipe` 변환기로 후퇴한다(**추천**).
   - (b) 처음부터 변환기만 만든다.
   - (c) 제외하고 기존 GPU 파티클을 확장한다.
