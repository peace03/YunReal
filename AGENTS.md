# YunReal Engine — 에이전트 규칙 및 프로젝트 가이드라인

이 문서는 `YunReal` 프로젝트에서 동작하는 모든 AI 에이전트(`Antigravity`, `Codex`, `Claude`, 서브에이전트 및 Orca Orchestration 워커)에게 적용됩니다.

## 1. 언어 정책 (필수 준수)

- **모든 출력 및 문서 = 한국어 (무조건 한글)**:
  - 모든 마크다운 파일(`.md`), 기술 문서, 아키텍처 문서, ADR, 아티팩트, 보고서, 작업 계획서, 태스크 명세서, git 커밋 메시지, 답변, 설명, 진행 상황 보고, 질문, 요약을 **한국어**로 작성합니다.
  - 정확한 파일 경로, 코드 식별자, CLI 명령어, 표준 기술 용어는 원형을 보존하되, 설명 문장은 자연스러운 한국어로 서술합니다.
- **소스 코드 및 식별자 = 영어**:
  - 모든 C++ 소스 코드, 타입명, 함수명, 변수명 및 스키마 식별자는 **영어**로 작성합니다.

## 2. 아키텍처 및 빌드 참조 문서

- 아키텍처 개요 및 레이어 구조: `docs/architecture/00-overview.md`
- 라이브러리 스택 ADR: `docs/adr/0001-library-stack.md`
- C++23 표준 및 코딩 규칙: `docs/architecture/01-cpp23-standards.md`
- RHI 및 렌더 그래프: `docs/architecture/02-rhi-and-render-graph.md`
- ECS 및 씬 스키마: `docs/architecture/03-ecs-and-scene-schema.md`
- 스크립팅 및 핫 리로드: `docs/architecture/04-scripting-and-hotreload.md`
- AI 브릿지 및 MCP: `docs/architecture/05-ai-bridge-and-mcp.md`
- 오케스트레이션 DAG: `docs/architecture/06-orchestration-dag.md`

### 표준 빌드 및 테스트 명령어

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
```

- 공용 CPM 소스 캐시 기본 경로: `%LOCALAPPDATA%\YunReal\cpm-cache`.
- **빌드 캐시(새 작업 공간도 처음부터 다시 컴파일하지 않음)**: `cmake/BuildCache.cmake`가 ccache를 찾으면 컴파일러 런처로 자동 사용합니다. 모든 작업 공간과 동시 빌드가 오브젝트 캐시 하나(`%LOCALAPPDATA%\YunReal\ccache`, 최대 20 GB)를 함께 씁니다. 캐시 키는 작업 공간 경로와 무관하므로, 다른 작업 공간이 이미 컴파일한 오브젝트를 그대로 가져옵니다. 처음 한 번만 관리자 권한 없이 ccache를 설치합니다: `gh release download v4.14.3 --repo ccache/ccache --pattern "ccache-4.14.3-windows-x86_64.zip"`로 받은 zip을 `%LOCALAPPDATA%\YunReal\tools\`에 풉니다(PATH에 있는 ccache도 찾습니다). 설정 출력에 `Build cache: ...ccache.exe`가 보이면 켜진 것입니다. 적중률은 `ccache -s`(환경 변수 `CCACHE_DIR=%LOCALAPPDATA%\YunReal\ccache`)로 확인하고, 끄려면 `-DYR_BUILD_CACHE=OFF`로 설정합니다. 캐시를 쓰는 동안 MSVC 디버그 정보는 `/Z7`(오브젝트에 내장)로 바뀝니다. 그래서 캐시에서 가져온 오브젝트의 디버거 소스 경로는 처음 컴파일한 작업 공간을 가리킬 수 있습니다. 캐시 적중 때 ccache는 처음 컴파일한 작업 공간의 `/showIncludes` 출력(절대 경로)을 그대로 재생하므로, Windows + Ninja에서는 설정 때 만드는 작은 런처(`cmake/tools/yr_ccache_launcher.cpp` → 빌드 폴더 `yr_ccache_launcher.exe`)가 ccache를 감싸 그 출력에서 다른 작업 공간 경로를 이 작업 공간 경로로 바꿉니다. 그래서 ninja 헤더 의존성이 이 작업 공간 헤더를 가리키고, 헤더를 고치면 증분 빌드가 제대로 다시 컴파일합니다(설정 출력 `Build cache: ... (launcher: ...yr_ccache_launcher.exe)`). 런처를 만들지 못하면 경고가 나오며, 그때는 헤더 구조체를 바꾼 뒤 `build.ps1 -Clean`으로 빌드하십시오. 확인: `ninja -C build/<preset> -t deps | findstr /i "<다른 작업 공간 이름>"`이 비어 있어야 합니다. 증분 링크(`.ilk`)와 C++ 모듈 스캔은 꺼져 있고, Slang DLL은 실행 파일 옆에 하드 링크로 놓입니다. 일이 끝난 작업 공간의 `build` 폴더는 지워도 됩니다. 다음 빌드가 캐시에서 빠르게 다시 만듭니다.
- HKLM Windows 레지스트리 키는 수정하지 마십시오. Vulkan Loader 레지스트리 조회가 필요할 경우 `scripts/build.ps1`이 프로세스 범위의 `VK_ICD_FILENAMES` 대체 경로를 제공합니다.

### 성능 회귀 QA: P99 프레임 시간·프레임당 힙 할당 (항목 180)

```powershell
. .\scripts\vulkan_env.ps1
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3   # 릴리스 빌드 필요
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_weather.json --runs 3  # 항목 181 날씨(맑음·비·안개·폭풍)
python -P scripts/perf_gate.py --self-test                                    # 판정 로직만, GPU 없이
```

- `scripts/perf_gate.py`는 예산 JSON의 장면마다 `yunreal_player --mcp`를 새로 띄워 고정 카메라로 `render.profile_frame`을 재고, `--runs`회 중앙값을 예산과 비교합니다. 종료 코드 0 = 통과, 1 = 예산 초과(초과 항목을 출력), 2 = 실행 불가(장면 없음·플레이어 비정상 종료). 요약은 `build/perf_gate/perf_gate_summary.json`에 남고, `--trace`면 회차마다 Chrome trace를 씁니다.
- 예산 키: `p50_ms`·`p95_ms`·`p99_ms`·`max_ms`·`p99_over_p50`·`hitch_pct`·`heap_allocs_p50/p99/max`·`heap_bytes_p99`·`pipelines_steady`·`validation_errors`, 그리고 로드 직후 첫 사용 프레임(`first_use`: `max_ms`·`p99_ms`·`pipelines`·`pipeline_create_ms`). 시간은 기기 등급별로 두고(현재 값은 RTX 3070 Laptop), 힙·파이프라인 개수는 기기와 무관합니다. 노트북 GPU 클럭 상승 때문에 `warmup_frames`는 600을 씁니다.
- `scripts/perf_budgets/pathd_ms1.json`은 생성 에셋(경로 D·MS1 장면)이 있어야 돕니다. 에셋 없이 도는 회귀는 `yr_runtime_tests "[phase-b2]"`(파이프라인 캐시 왕복, prewarm 뒤 첫 프레임 파이프라인 0, 프레임당 힙 할당 상한, P99·trace)입니다.
- 경로 D 에셋 공용본은 `%LOCALAPPDATA%\YunReal\shared_assets\path_d`에 있습니다. **지우거나 고치지 마세요.** 쓰는 법과 복원은 [SHARED_ASSETS.md](docs/experiments/prompt_to_scene/scene_d/SHARED_ASSETS.md)를 보세요.
- `scripts/perf_budgets/pathd_weather.json`(항목 181)은 경로 D D12에 `weather.set`(전환 0 s)을 건 뒤 같은 예산을 잽니다. 첫 사용 검사 `pipelines: 0`은 날씨 입자 파이프라인을 `weather.set` 호출 때 미리 만드는지 확인합니다. 에셋 없이 도는 날씨 회귀는 `yr_core_ecs_tests "[weather]"`·`yr_runtime_tests "[phase-b3]"`입니다.
- 계측 훅: `YR_PROFILE_SCOPE("name")`(`yunreal/core/profile.hpp`)는 캡처 중에만 구역을 기록합니다(스레드별 고정 버퍼, 구역별 힙 할당 수). 힙 수는 `yr::heap_tracking` 오브젝트 라이브러리를 링크한 실행 파일(플레이어·에디터·런타임 시험)에서만 셉니다. `-DYR_ENABLE_TRACY=ON`이면 같은 구역이 Tracy(BSD-3, `THIRD_PARTY_LICENSES.md`)로도 갑니다.
- 창 모드 프레임 로그: `YR_FRAME_LOG=<csv>`(선택 `YR_FRAME_LOG_FRAMES=<n>`이면 n프레임 뒤 종료)로 플레이어를 띄우면 프레임별 입력·시뮬·핫 리로드·렌더·표시 시간과 힙 할당·파이프라인 생성을 CSV로 남깁니다.
- 스터터 대책: 플레이어 로딩 화면은 프리로드(식생 종 메시 포함) 뒤 `EngineRuntime::prewarm_frames(2)`로 지연 빌드와 파이프라인을 미리 만듭니다(`--no-prewarm`으로 끔, MCP는 `scene.prewarm`). 파이프라인은 디스크 캐시(`YR_PIPELINE_CACHE_DIR`, 문서 02 5절)에 남습니다.

### 워커 자가검증·회귀 차단 (`tools/nanolize_guard/`)

- 제출 전 정적 점검: `python -P tools/nanolize_guard/author_selfcheck.py <변경 경로>`(구문·비전달 경로·긴 줄·로컬 경로/비밀키 패턴 검사).
- 기준선 회귀 차단: `python -P tools/nanolize_guard/baseline_guard.py check --baseline <기준.json> --current <현재.json>`(`perf_gate`·`quality_gate` 출력 JSON 연계, 기준선보다 나빠지면 종료 코드 1).
- 실패 로그 압축: 긴 테스트 로그는 `python -P tools/nanolize_guard/assertion_feedback.py <로그> --format text`로 최대 5건 비교 단언만 추출합니다.

## 3. 핵심 엔지니어링 제약 사항

- **단방향 의존성 규칙 (Layer 4 -> Layer 0)**: 하위 레이어는 상위 레이어의 헤더를 포함하거나 링크 타깃으로 참조해서는 안 됩니다 (`yr_core`: Layer 0; `yr_platform`, `yr_rhi`, `yr_ecs`, `yr_camera`: Layer 1; `yr_asset`, `yr_render`, `yr_physics`, `yr_physics_interact`, `yr_animation`, `yr_audio`, `yr_audio_gen`, `yr_world_stream`, `yr_sequencer`: Layer 2; `yr_scene`, `yr_script`: Layer 3; `yr_ai_bridge`, `yr_runtime`, `apps/*`: Layer 4).
- **C++23 코딩 표준 준수**:
  - MSVC `/W4 /WX` 및 `/utf-8` 옵션에서 경고 없이(Zero Warnings) 깔끔하게 컴파일되어야 합니다.
  - 실패 가능한 `yr_*` 엔진 API는 YunReal 경계를 넘어 예외를 던지지 않고 `yr::Result<T>` (`std::expected<T, yr::Error>`)를 반환합니다.
  - `Flecs` / `Glaze`로 리플렉션되는 컴포넌트와 보고서 구조체는 C++23 애그리게이트 구조체(공개 멤버, 기본 멤버 초기화자 사용, 사용자 정의 생성자 없음)로 유지하여 JSON 직렬화 및 `glz::write_json_schema<T>()`가 자동 유지되도록 합니다.
  - GPU 및 애셋 핸들에는 원시 소유 포인터 대신 세대 기반(Generational) `yr::Handle<Tag>`를 사용합니다. 각 파일은 간결하고 모듈화된 상태를 유지합니다(목표: 400줄 미만).
- **Orca 오케스트레이션 작업 소유권**:
  - 하위 워크트리의 워커는 작업 명세(Task Spec)에 명시적으로 할당된 파일 및 디렉터리만 수정해야 합니다.
  - 공개 계약 헤더(`engine/*/include/yunreal/...`)와 루트 CMake 파일은 명시적으로 잠금 해제되지 않는 한 코디네이터(Coordinator) 전용 소유로 유지됩니다.
