# Phase B 묶음 2 (항목 180): 스터터링 제거 · 비동기 스트리밍 · P99/힙 자동 회귀 QA

- 기준 엔진: `origin/main` `7edee15`. 측정 장비: RTX 3070 Laptop GPU(8 GB), Windows 11, Vulkan SDK 1.4.
- 도구: [`tools/`](tools/), 수치: [`results/`](results/), 그래프: [`shots/`](shots/). 원시 실행 기록은 `out/`(git 제외)에 남는다.
- 비교 기준 실행 파일: 같은 기기에서 빌드한 `7edee15` 릴리스 플레이어(별도 워크트리).

## 상태 요약

| 요청 | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| 1. PSO 사전 컴파일 + 디스크 파이프라인 캐시 | **완료** | 영속 `VkPipelineCache`(`vk_<vendor>_<device>.yrpc`)로 경로 D 파이프라인 86개 생성 합계 **243~275 → 37~39 ms**, 최대 단건 **12.4~13.4 → 1.6~2.1 ms**, 첫 프레임 36개 **78 → 12~13 ms**(3회 중앙값). 첫 화면 프레임의 남은 생성은 로딩 화면 prewarm이 0개로 만든다 |
| 2. 비동기 스트리밍·프레임 페이싱 | **완료(일부 남음)** | 창 모드 첫 게임 프레임 **11.7 s → 24.7 ms**(prewarm + 식생 종 메시 비동기 프리로드 + 식생 메시 준비 병렬화). 프레임당 힙 할당 **11.5k → 6.3k**(RHI 기록 경로), 핫 리로드 감시 프레임당 **0.52 → 0.04 ms**. 지형·식생 지연 빌드의 남은 약 11.5 s는 로딩 화면 뒤 메인 스레드 블로킹으로 남았다(IMPOSSIBLE.md) |
| 3. 프로파일링 훅 + P99/힙 자동 회귀 | **완료** | 경량 구역 계측 `YR_PROFILE_SCOPE`(Chrome trace, 구역별 힙 수, 선택 Tracy 백엔드) + `render.profile_frame` P99·힙·파이프라인 항목 + `scripts/perf_gate.py`(예산 초과 시 종료 코드 1) + `yr_runtime_tests "[phase-b2]"`. 사용법은 `AGENTS.md` |
| 4. 1080p p50 ≤15.0 ms 재측정 | **완료(통과)** | 600프레임 예열 + 300프레임 × 번갈아 3회 중앙값. 경로 D D12 플레이어 **13.21 ms**, review_cam **13.48 ms**, MS1 해안·계곡·초원 플레이어 **8.58 / 10.57 / 8.61 ms**(review_cam 8.68 / 7.58 / 10.94 ms). 기준 `7edee15`와 차이는 잡음 범위 |

가드레일: 기준 `7edee15` 대비 픽셀 동일(경로 D 플레이어·review_cam 48프레임 캡처 차이 0픽셀: 파이프라인 캐시·RHI 기록 경로·식생 병렬 준비 포함), 검증 레이어 켠 실행 오류 0, 1080p p50 ≤ 15.0 ms(4절), 테스트 회귀 없음(아래). 새 동작은 끌 수 있다(`--no-prewarm`, `YR_PIPELINE_CACHE_DIR=off`). 끄면 기준과 비트 동일하다. 플레이어 prewarm(기본 켬)의 첫 화면은 시간 위상 차이만 남는다(2절, [`shots/capture_d12_player_base_new_prewarm.jpg`](shots/capture_d12_player_base_new_prewarm.jpg)).

## 1. 셰이더(파이프라인) 컴파일 스터터

### 원인
- 셰이더 SPIR-V는 이미 디스크에 캐시된다(`YR_SHADER_CACHE_DIR`). 하지만 NVRHI는 빈 `VkPipelineCache`를 만들고 저장하지 않는다. 그래서 실행할 때마다 드라이버가 파이프라인을 다시 만든다.
- 경로 D D12는 시작·로드·첫 프레임에 파이프라인 86개를 만든다. 그중 36개(지형·식생·임포스터·포스트 FX 변형)가 첫 렌더 프레임에서 지연 생성된다.

### 구현
- `engine/rhi/src/rhi_pipeline_cache_vk.cpp`: 장치 생성 전에 캐시 파일을 읽고, NVRHI가 `vkCreatePipelineCache`를 부르는 동안만 동적 디스패처 함수 포인터를 바꿔 초기 데이터를 넣는다(NVRHI 수정 없음). 실패하면 빈 캐시로 다시 만든다.
- 파일 머리말(매직·크기·FNV-1a 64)과 Vulkan 헤더(벤더·장치·`pipelineCacheUUID`)가 다르면 버린다. 드라이버를 바꾸면 자동으로 무효화된다. 저장은 임시 파일 + 이름 바꾸기다.
- 저장 시점: 장치 소멸, `prewarm_frames` 끝. 파이프라인 생성 시간은 `PipelineCreateTimer`로 재서 `RhiResourceStats`·`FrameReport`에 싣는다.

### 측정 (`tools/pso_cache_ab.ps1`, [`results/pso_cache_ab.json`](results/pso_cache_ab.json), [`shots/pso_cache_ab.png`](shots/pso_cache_ab.png))

경로 D D12, 1080p, 조건별 3회 중앙값.

| 조건 | 생성 합계(86개) | 최대 단건 | 첫 프레임(36개) |
| :--- | ---: | ---: | ---: |
| 앱 캐시 끔, 같은 실행 파일 경로(`drv_off`) | 242.8 ms | 12.40 ms | 78.5 ms |
| 앱 캐시 끔, 새 폴더로 복사한 실행 파일(`cold_off`) | 275.4 ms | 13.42 ms | 78.1 ms |
| 앱 캐시 켬(`warm`) | **38.9 ms** | **1.63 ms** | **12.4 ms** |
| 앱 캐시 켬, 새 폴더(`cold_app`) | **37.6 ms** | **2.05 ms** | **13.0 ms** |
| 참고: 이 기기의 첫 실행(드라이버 캐시도 빔) | 2030 ms | — | 1774.7 ms |

- 앱 캐시는 생성 합계를 약 6.5배 줄이고, 단건 최대를 한 프레임 예산(16.7 ms)에 걸리는 13 ms에서 2 ms로 낮췄다.
- 드라이버 자체 캐시는 실행 파일 경로를 바꿔도 맞았다. `__GL_SHADER_DISK_CACHE=0`은 Windows에서 효과가 없었다. 그래서 "진짜 콜드"는 첫 실행 1회 값만 있다(IMPOSSIBLE.md).

## 2. 첫 사용 프레임 스파이크 · 비동기 스트리밍 · 프레임 페이싱

### 첫 프레임 분해 (경로 D D12, MCP, 구역 trace)
수정 전 `scene.load` 직후 첫 프레임은 **26~33 s**였다. 그중 파이프라인 생성은 0.08 s(캐시 켬 0.013 s)뿐이었다. 나머지는 CPU 지연 빌드였다.
- 식생 종 메시 16.9 s: `upload_model_sync` 10.2 s(모델 42개 동기 파싱, 할당 274만 회) + 병합·피벗 굽기
- 지형 4.8 s: 맵 2.5 s, 레이어 업로드 1.3 s, 디코드 0.8 s
- MeshRenderer 모델 업로드 3.9 s, 식생 산포 1.8 s, 임포스터 굽기 0.7 s

창 모드 플레이어는 로딩 화면에서 MeshRenderer 모델만 미리 읽었다. 그래서 첫 게임 프레임이 그대로 멈췄다.

### 수정
1. **비동기 프리로드 확장**: `begin_preload`가 보이는 `FoliageField` 종의 `mesh`·`lod1_mesh`도 워커 스레드에서 파싱·텍스처 디코드한다.
2. **로딩 화면 prewarm**: 프리로드가 끝나면 `EngineRuntime::prewarm_frames(2)`가 화면 밖 프레임을 그린다. 지형·식생 산포·임포스터·파이프라인이 이때 만들어진다. 캡처 뷰처럼 그리고 TAA·노출 이력을 초기화한다. 프레임 번호(TAA 지터·노이즈 위상)는 되돌리고, 파티클·VFX는 멈춘 채 그린다. 처음 구현은 이 둘을 하지 않아 48프레임 캡처가 prewarm 없는 캡처와 평균 8.4/255 달랐다(픽셀 25%가 8단계 넘게 차이). 고친 뒤에는 평균 0.036/255, 2단계 넘게 다른 픽셀 0.24%(연기 VFX·구름 상단 일부)다. 눈으로는 구분되지 않는다. `--no-prewarm`으로 끈다. MCP는 `scene.prewarm`(`frames` 0 = 프리로드만).
3. **식생 메시 준비 병렬화**: 병합·정점 변환·피벗 굽기(순수 함수)를 메시 키마다 `std::async`로 돌린다. 업로드는 종 순서대로 메인 스레드에서 한다. 5.2 → 2.6 s, 화면 비트 동일.
4. **핫 리로드 감시 주기**: 플레이어가 매 프레임 장면·프리팹·스크립트 파일을 stat 하던 `poll_hot_reload`를 250 ms 주기로 바꿨다(프레임당 평균 0.52 → 0.037 ms).

### 측정
- 창 모드 플레이어, `YR_FRAME_LOG`(900프레임, [`results/first_frame_stutter.json`](results/first_frame_stutter.json), [`shots/first_gameplay_frame.png`](shots/first_gameplay_frame.png), [`shots/frame_time_windowed.png`](shots/frame_time_windowed.png)):

| | 첫 게임 프레임 | 첫 프레임 파이프라인 | 로딩(프리로드 + prewarm) | 400프레임 이후 p99 |
| :--- | ---: | ---: | ---: | ---: |
| `--no-prewarm` | **11,714 ms** | 36 | 7.6 s + 0 | 21.6 ms |
| 기본(prewarm) | **24.7 ms** | 0 | 7.75 s + 11.47 s | 20.2 ms |

- 창 모드 프레임은 수직 동기(60 Hz)에 묶여 p50이 약 17.3 ms다. 절대 p50은 4절의 헤드리스 값으로 판정한다.
- 프리로드만 한 뒤 첫 프레임(MCP, 남은 지연 빌드): 16.3 s → 13.6 s(식생 병렬화). 남은 큰 항목은 지형 맵 2.9 s, 식생 산포 2.0 s, 재질 텍스처 동기 로드가 든 `collect_draws` 1.8 s, 지형 레이어 업로드 1.5 s다. prewarm은 이 시간을 로딩 화면으로 옮길 뿐 없애지 않는다.

### 힙 할당 (프레임당, [`results/heap_allocs.json`](results/heap_allocs.json), [`shots/heap_allocs_per_frame.png`](shots/heap_allocs_per_frame.png))
- 전역 `operator new` 계수기(`yr::heap_tracking`)와 구역별 힙 수로 찾았다. 드로마다 `std::function`이 큰 `GraphicsState`를 잡아 힙에 올렸고, NVRHI `BindingSetDesc`의 `std::vector`가 바인딩 세트를 만들 때마다 다시 할당됐다. 이전 세트 목록·플래그 벡터도 호출마다 새로 만들었다.
- 수정: 상태는 리스트별 배열에 두고 람다는 색인만 잡는다. 휘발성 쓰기·재요구는 평면 배열의 범위로 바꿨다. 세트 설명·스크래치는 재사용한다.

| 구역 | origin/main | 항목 180 |
| :--- | ---: | ---: |
| 프레임 전체(`render_frame`) | 11,655 | **6,514** |
| `record_submit_graph` | 8,325 | 3,183 |
| `gbuffer` 패스 | 3,578 | 711 |
| `shadow_cascades` 패스 | 2,700 | 770 |

남은 큰 항목은 `collect_draws` 2,320(재질 조회 키 문자열 등)이다.

## 3. 프로파일링 훅과 자동 회귀 검사

- `yunreal/core/profile.hpp`: `YR_PROFILE_SCOPE("name")`. 캡처 중일 때만 스레드별 고정 크기 버퍼에 기록한다(기록 중 재할당 없음, 넘치면 `dropped`). 구역마다 시작·끝 시각, 깊이, 구역 동안의 힙 할당 수를 남기고 Chrome trace JSON으로 내보낸다. `-DYR_ENABLE_TRACY=ON`이면 같은 구역 정보(`Site`가 Tracy 소스 위치와 같은 배치)를 Tracy로도 보낸다(TRACY_ON_DEMAND, BSD-3 고지: `THIRD_PARTY_LICENSES.md`). Tracy 옵션 빌드(`-DYR_ENABLE_TRACY=ON`)는 컴파일·링크와 실행(샘플 arena 장면 MCP 프로파일 + Chrome trace)을 확인했다. Tracy 뷰어 연결은 이 기기에 뷰어가 없어 확인하지 않았다.
- 계측 위치: 프레임 단계(스트리밍·조명·드로 수집·패스 등록·그래프 컴파일·기록·대기), 지형·식생 지연 빌드 세부, RDG 패스별 기록, 플레이어 시뮬·핫 리로드·표시.
- `render.profile_frame`: `warmup_frames`, `include_samples`, `trace_path`와 `p99_ms`·힙·파이프라인 항목(문서 05).
- `scripts/perf_gate.py` + `scripts/perf_budgets/pathd_ms1.json`: 고정 카메라 회귀 검사, 예산 초과 시 종료 코드 1. 예시 실행 결과: 5케이스 1회 실행 모두 PASS(종료 코드 0, [`results/perf_gate/pass_stdout.txt`](results/perf_gate/pass_stdout.txt)). 예산을 일부러 조인 사본(p50 12.0 ms, 힙 p99 5,000)은 `over budget: p50_ms 13.212 > 12`, `heap_allocs_p99 6632 > 5000`으로 종료 코드 1([`results/perf_gate/fail_demo_stdout.txt`](results/perf_gate/fail_demo_stdout.txt)). prewarm 뒤 첫 사용 30프레임: 파이프라인 0개, 최대 28.3 ms
- `yr_runtime_tests "[phase-b2]"` 4건: 캐시 파일 저장·재적재·손상 파일 무시, prewarm 뒤 첫 프레임 파이프라인 0, P99·프레임당 힙 상한(작은 장면 20,000 미만)·trace, 구역 캡처 깊이·한도.
- 창 모드 `YR_FRAME_LOG=<csv>`: 단계별 프레임 시간 CSV.

## 4. 1080p p50 재측정 (조용한 상태)

- 방법: [`tools/p50_quiet.py`](tools/p50_quiet.py). 회차마다 `yunreal_player --mcp`를 새로 띄우고(검증 끔, 1920×1080 헤드리스), 장면 로드 뒤 600프레임을 그려 버린다(GPU 클럭 상승, [`shots/gpu_clock_ramp_frames.png`](shots/gpu_clock_ramp_frames.png)·[`shots/gpu_clock_ramp_smi.png`](shots/gpu_clock_ramp_smi.png)). 그다음 300프레임을 잰다. 항목 180 플레이어와 기준(`7edee15`) 플레이어를 번갈아 3회씩 돌려 중앙값을 쓴다. 측정: 2026-12-19 17:18:30 ~ 2026-12-19 17:48:23.
- 조용한 상태 확인: 다른 `yunreal_player`·빌드 없음. 회차 직전 `nvidia-smi` GPU 사용률과 CPU 상위 프로세스를 기록했다(`results/p50_quiet.json`의 `machine`). GPU 배경 사용률은 대부분 0%였고, 일부 회차(주로 기준 실행 파일 회차)가 10~21%였다. 사용자 앱(Chrome·Discord·KakaoTalk·Unity Hub·Orca)은 닫지 않았다. 사용자의 앱이라 작업자가 닫을 수 없었다.
- 결과([`results/p50_quiet.json`](results/p50_quiet.json), [`shots/p50_quiet_1080p.png`](shots/p50_quiet_1080p.png)):

| 장면·시점 | 항목 180 p50 ms (3회) | 기준 7edee15 p50 ms (3회) | p95 | p99(중앙) | max | 배경 GPU 최대 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| 경로 D D12 플레이어 시점 | **13.21** (13.21, 13.44, 13.20) | 13.27 (13.36, 13.24, 13.27) | 14.82 | 15.58 | 15.76 | 0% |
| 경로 D D12 review_cam | **13.48** (14.39, 13.36, 13.48) | 13.15 (13.13, 13.20, 13.15) | 15.43 | 15.71 | 15.95 | 0% |
| MS1 해안 플레이어 | **8.58** (8.55, 8.94, 8.58) | 9.35 (9.35, 8.46, 10.71) | 9.23 | 9.90 | 13.34 | 13% |
| MS1 계곡 플레이어 | **10.57** (10.62, 10.57, 10.57) | 10.80 (10.80, 10.81, 10.73) | 12.59 | 12.82 | 13.38 | 21% |
| MS1 초원 플레이어 | **8.61** (9.03, 8.61, 8.52) | 8.50 (8.50, 8.67, 8.39) | 9.08 | 9.68 | 10.28 | 16% |
| MS1 해안 review_cam | **8.68** (8.68, 8.67, 8.85) | 8.55 (8.66, 7.87, 8.55) | 9.17 | 9.74 | 10.53 | 13% |
| MS1 계곡 review_cam | **7.58** (7.61, 7.58, 7.27) | 7.85 (7.55, 7.85, 9.11) | 8.53 | 8.62 | 10.18 | 13% |
| MS1 초원 review_cam | **10.94** (10.83, 10.94, 10.95) | 10.96 (10.85, 10.96, 11.00) | 12.26 | 12.77 | 13.54 | 13% |

- **8개 장면·시점 모두 p50 ≤ 15.0 ms**다. 경로 D D12 플레이어 시점은 13.21 ms다. 항목 176은 같은 장면 기준 실행 파일이 15.45 ms로 나와 절대값 판정을 보류했다(`docs/experiments/detail_tricks_2026/LOG.md` 3절). 그 측정은 기본 예열 24프레임 뒤 300프레임을 쟀다. 이번에 확인한 GPU 클럭 상승 구간(로드 뒤 약 330프레임 동안 24 → 14 ms)이 측정 구간에 그대로 들어간다. 그래서 보류 원인은 기계보다 예열 부족이었을 가능성이 크다(추정: 당시 기기 상태는 재현할 수 없다). 같은 방법으로 24프레임 예열만 하면 이번에도 p50이 17~19 ms로 나왔다(`out/heap_after*_d12.json` 정상 상태 p50 18.7~19.5 ms).
- 항목 180과 기준의 차이는 회차 잡음 범위다(±0.3 ms, 해안 플레이어 기준 회차 10.71 ms는 배경 GPU 13% 회차). 이번 변경은 GPU 비용을 바꾸지 않는다.
- MS1 3장면은 MS1 기록(10.7~15.1 ms, "조용한 기기에서 다시 재야 한다")보다 낮게 나왔다(7.6~10.9 ms).

## 빌드·테스트

- 릴리스·디버그 빌드 모두 MSVC `/W4 /WX /utf-8` 경고 0. Tracy 옵션 빌드(`-DYR_ENABLE_TRACY=ON`)도 경고 0.
- `scripts/build.ps1 -Preset windows-msvc-debug -Test`: 812개 중 첫 실행 53개 실패. 52개는 이 작업 공간에 `sdk/ts/node_modules`(TypeScript·esbuild)가 없어서 실패한 스크립트 시험이었다(`REQUIRE(!sdk_dir.empty())`). `npm ci`로 설치한 뒤 실패분만 다시 돌리자 52개가 통과했다. **남은 1개는 기존 실패인 "Terrain G-Buffer pass fits the 1080p budget"(2.0 ms)**다. 결과: 811/812.
- 새 시험 `yr_runtime_tests "[phase-b2]"` 4건은 릴리스·디버그 모두 통과했다.

## 남은 문제

- **로딩 화면 블로킹**: 경로 D는 프리로드 7.7 s 뒤 prewarm 11.5 s 동안 메인 스레드가 멈춘다. 5 s를 넘으면 Windows가 창을 "응답 없음"으로 표시할 수 있다. 지형 맵·레이어 업로드·식생 산포를 프리로드처럼 준비/업로드로 나눠 워커로 옮기는 것이 다음 단계다.
- **MCP 경로**: `scene.load`만 하면 첫 프레임은 여전히 13.6 s다(도구·시험은 `scene.prewarm`을 부르면 됨).
- **재질 파일 감시**: `collect_draws`가 재질 파일마다 프레임당 mtime을 확인한다(의미 보존 때문에 보류).
- **기기**: 사용자 앱(Chrome·Discord·KakaoTalk·Unity Hub·Orca 등)은 닫지 않았다. 측정 직전 GPU 사용률은 매번 기록했다(4절).
