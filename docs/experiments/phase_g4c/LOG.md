# Phase G4-c — 비RT GPU 폴백과 품질 프리셋 (2026-12-24)

RTX 3070 Laptop 8 GB, Windows 11, 1920×1080. **실제 비RT GPU에서는 돌려 보지 못했습니다.** 아래 "비RT" 결과는 모두
이 GPU에서 `--force-no-rt`로 레이 트레이싱 확장을 아예 요청하지 않고 만든 장치의 결과입니다.
한계는 [`IMPOSSIBLE.md`](IMPOSSIBLE.md), 원시 수치는 [`results/`](results), 도구는 [`tools/`](tools).

## 1. 결론

- `--force-no-rt`에서 `--rt-gi` 장면이 래스터 + 컴퓨트 BVH 프로브 GI로 그려집니다. 장면 38개(1280×720)와 비교 케이스 28개 모두
  검증 레이어 활성, 검증 오류 0.
- 비RT 폴백은 전체 RT-GI보다 쌉니다(High: lab 6.37 → 4.52 ms). 같은 프로브 GI끼리는 소프트웨어 추적이 하드웨어보다 조금 비쌉니다(1.11 대 0.87 ms).
- 기본 실행(High, 옵션 없음)은 수정 전과 0픽셀 차이입니다. perf_gate PASS(D12 p50 13.44·13.22 ms, 예산 15.0).

## 2. 써 보기

```powershell
. scripts/vulkan_env.ps1
$p = "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"
$s = "docs/experiments/lighting_2026/scenes/lighting_lab.yun.scene.json"
& $p --scene $s --rt-gi --force-no-rt                  # 비RT 경로를 창으로
& $p --scene $s --rt-gi --force-no-rt --frontend-ui    # 타이틀 → 환경 설정 → 그래픽 프리셋
& $p --scene $s --rt-gi --quality low --dynamic-res 8  # 프리셋과 GPU 시간 목표 지정
```

| 옵션 | 뜻 |
| :--- | :--- |
| `--force-no-rt` | RT 확장을 요청하지 않음(시험용) |
| `--allow-emulated-rt` | RT 코어 없는 NVIDIA의 드라이버 에뮬레이션 RT를 그대로 씀 |
| `--quality auto\|low\|medium\|high\|ultra` | 시작 프리셋. 창 모드 기본은 저장된 설정, 없으면 하드웨어 등급. 헤드리스·MCP 기본은 항상 High |
| `--render-scale 0.5~1` | 내부 해상도 고정 |
| `--dynamic-res <ms>\|0` | GPU 시간 목표 / 끔. 창 모드 Low·Medium은 15 ms로 기본 켜짐 |

## 3. 구현

| 위치 | 내용 |
| :--- | :--- |
| `engine/render/postfx/src/scalability.cpp` | 하드웨어 등급, 동적 해상도 제어기 |
| `engine/render/postfx/src/spatial_upscaler.cpp`, `shaders/postfx/fsr1.slang` | FSR 1 EASU + RCAS(MIT, Slang 이식) |
| `engine/render/rt_gi/src/soft_bvh.cpp`, `soft_ray_scene.cpp`, `shaders/rt/soft_trace.slang` | 2단 컴퓨트 BVH와 레이 쿼리 대체 추적 |
| `engine/runtime/src/runtime_scalability.cpp` | 프리셋별 배율, RT 장면 모드, 상태 보고 |
| `engine/rhi` | 에뮬레이션 RT 판별, 비RT 장치에서 가속 구조용 버퍼 플래그 무시 |
| `engine/asset/src/shader_compiler.cpp` | 셰이더 순열 상한 |
| `engine/flow`, `apps/yunreal_player` | 설정 화면의 프리셋 설명·어댑터 줄, 옵션 |

### 등급

| 등급 = 권장 프리셋 | 조건 |
| :--- | :--- |
| High | RT 지원, 전용 메모리 ≥ 7.5 GB |
| Medium | RT 지원 ≥ 3.5 GB, 또는 비RT 외장 ≥ 5.5 GB |
| Low | 그 밖, 내장 GPU 전부 |

### 프리셋

| | 내부 해상도(창 모드 동적 범위) | `--rt-gi`, RT 있음 | `--rt-gi`, 비RT | 그 밖 |
| :--- | :--- | :--- | :--- | :--- |
| Low | 0.67 (0.5~0.77) | 프로브 GI(하드웨어) | 프로브 GI(컴퓨트) | 그림자 절반, 접촉 그림자·GTAO·블룸·볼류메트릭 포그 끔, 프로브 레이 절반·4프레임 주기 |
| Medium | 0.85 (0.67~1) | RT-GI 반해상도 | 〃 | 그림자 절반, 접촉 그림자 끔, 프로브 레이 절반 |
| High | 1 | RT-GI | 〃 | 장면 그대로 |
| Ultra | 1 | RT-GI | 〃 | 그림자 4096 |

### 셰이더 순열

`(파일, 엔트리, define 집합)`을 세어 엔트리당 8개, 프로세스당 256개를 넘는 새 순열을 거부합니다. 한 프로세스에서 장면 38개를 차례로
불러온 누적이 최대 134개여서 약 1.9배로 정했습니다. 프로파일 보고서의 `shader_permutations`로 볼 수 있습니다.

## 4. 측정

### 4.1 프레임 시간

`tools/g4c_timing.py`, 케이스마다 90프레임 워밍업 뒤 120프레임, 3바퀴의 중앙값, 검증 레이어 끔, 다른 부하 없음.
전체 표와 최솟값·최댓값은 [`results/timing.csv`](results/timing.csv).
경로 D12 RT High는 첫 측정이 14.1~19.2 ms로 흔들려 [5바퀴로 다시 쟀습니다](results/timing_cabin_rerun.csv)(16.7~17.2).

| 장면(1080p 출력) | RT-GI GPU ms | 비RT GPU ms |
| :--- | ---: | ---: |
| lab High | 6.37 | 4.52 |
| arena High | 4.03 | 3.34 |
| skyline High | 5.40 | 3.10 |
| 경로 D12 High(5바퀴 재측정) | 16.85 | 13.30 |
| lab Medium / Low | 3.51 / 2.04 | 3.42 / 2.10 |
| arena Medium / Low | 2.41 / 1.37 | 2.35 / 1.41 |
| 경로 D12 Medium / Low | 11.05 / 8.27 | 10.73 / 8.33 |

Low의 두 열이 거의 같은 것은 둘 다 프로브 GI를 쓰기 때문입니다. 이 표는 RTX 3070 Laptop의 컴퓨트 성능이므로
하위 GPU의 절대 시간을 예측하지 않습니다.

![RT 대 폴백](shots/g4c_rt_vs_fallback.jpg)
![프리셋](shots/g4c_presets.jpg)

### 4.2 소프트웨어 추적의 정확도

- 단위 시험: BVH와 전수 검사의 최근접 거리가 레이 2,000개에서 비트까지 같음. 시험 장면의 프로브 조도 상대 오차 1% 미만.
- lab 장면, 하드웨어 프로브와의 평균 차이(0~255): 1프레임 0, 60프레임 2.05, 400프레임 0.43, 600프레임 0.40.
  하드웨어 자신의 400↔600프레임 차이가 0.71이므로 수렴한 뒤에는 잡음 안입니다. 켠 뒤 약 100프레임은 소프트웨어 쪽이 조금 어둡습니다.

![프로브 GI 비교](shots/g4c_probe_hw_vs_sw.jpg)

### 4.3 동적 해상도

- 경로 D12, High, `--dynamic-res 8`: GPU 14.0 → 8.0 ms, 1920 → 960 폭, 3번 바뀌고 멈춤. 첫 프레임부터 300프레임 중 최대 프레임 29.0 ms
  (끈 실행은 24.1 ms). 크기가 바뀔 때 렌더 타깃을 다시 만들기 때문에 끊김이 남습니다.
- 창 모드에서 가상 패드로 설정 화면을 조작해 프리셋 적용, 재시작 뒤 유지, 부하가 낮을 때 배율이 오르는 것을 로그로 확인했습니다(`tools/settings_ui.pad.txt`).

![설정 화면](shots/g4c_settings.jpg)

### 4.4 회귀

- 기본 장면 9개, 수정 전 실행 파일과 비교: 8개 0픽셀. `arena`는 최대 1/255로 6~27픽셀(리베이스 뒤 20픽셀) 다른데, 수정 전 실행 파일끼리도 1~24픽셀 다릅니다.
- [`results/perf_gate.txt`](results/perf_gate.txt): 리베이스한 트리에서 5개 케이스 PASS. MS1 세 장면은 생성 에셋 없이 잰 값입니다.
- 디버그 전체 시험: 리베이스한 트리에서 1,131개 중 통과 1,127, 건너뜀 3(Steam Audio 옵션 꺼짐), 실패 1.
  실패는 지형 G-Buffer GPU 시간 시험(제외 대상으로 알려진 시험)으로, 이번에는 절벽 증분 0.626 ms가 한도 0.6을 넘었습니다. 단독으로 두 번 돌리면 통과합니다.

## 5. 만들면서 고친 결함

- 기본 렌더 그래프 JSON이 `deferred_lighting`을 먼저 선언해 프로브 토큰을 읽지 않으므로 `rt_lighting` 패스가 컬링됐습니다.
  폴백이 오류 없이 IBL로만 보이던 원인입니다. 소프트웨어 경로도 코드 등록 그래프를 씁니다.
- 캐릭터 스키닝 버퍼가 비RT 장치에서도 가속 구조 플래그를 켜 검증 오류 5건을 냈습니다(VUID-VkBufferCreateInfo-None-09499). RHI에서 막았습니다.

## 6. 업스트림 확인

- NVIDIA는 GTX 1060 6 GB 이상에서도 Vulkan 레이 트레이싱을 드라이버로 노출한다고 [발표](https://developer.nvidia.com/blog/vulkan-ray-tracing-production-drivers-and-quake-ii-rtx-cross-vendor-extensions)했지만,
  포럼에는 GTX 1060에서 ray query가 [지원되지 않거나](https://forums.developer.nvidia.com/t/rayquerysupportedfeatures-rayquery-not-support-gtx-1060/280665) [충돌한다](https://forums.developer.nvidia.com/t/vulkan-1-2-crashes-with-ray-queries-on-1060/119162)는 보고가 있습니다. 그래서 이름으로 걸러 비RT로 취급합니다.
- FSR 1.0은 MIT(© 2021 AMD)로 확인하고 `THIRD_PARTY_LICENSES.md`에 고지했습니다. 새 라이브러리 의존성은 없습니다.
