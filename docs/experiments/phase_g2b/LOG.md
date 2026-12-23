# Phase G2-b 에셋 핫 리로드 (`engine/hot_reload`)

목표: AI가 만든 것을 사람이 실행 중에 고쳐 본다. 기준 `50be8e4`(G1.5). 캡처 원본: `%LOCALAPPDATA%\YunReal\phase_g2_shots\g2b_*.png`(오너 승인 전 삭제 금지).

## 써 보는 방법

```powershell
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples/skyline42/skyline42_d1d.yun.scene.json `
  --play samples/skyline42/scripts/play.luau --frontend-ui --hot-reload 100
```

`--hot-reload <ms>`는 저장 뒤 기다리는 시간(50~150)이다. 주지 않으면 꺼져 있다. 창 모드에서만 동작한다. 게임을 켠 채 아래 파일을 고쳐 저장하면 된다. 별도 조작 키는 없다.

| 고치는 것 | 파일 | 반영 |
| :--- | :--- | :--- |
| 셰이더(공용 헤더 포함) | `shaders/**/*.slang` | 그 파일을 include하는 진입점만 다시 컴파일해 파이프라인을 교체 |
| 텍스처 | 재질이 쓰는 이미지·DDS | 크기·형식이 같으면 같은 핸들에 올림 |
| 재질 | `*.yun.mat.json` | 다음 프레임에 반영(기존 캐시), 깨지면 마지막 정상본 유지 |
| Luau | `--play` 스크립트 | `state`를 유지한 채 교체 |
| UI 문구(RmlUi) | `<스크립트>.strings.json` | 열린 화면까지 다시 만듦 |
| 대사·단서 그래프 | `*.yun.narrative.json` | 밝힌 단서를 다시 적용해 교체 |

오류가 나면 화면 왼쪽 아래에 빨간 줄(`[hot reload] ...`, 파일·줄 번호)이 뜨고 로그에도 남는다. 실행 중인 것은 그대로다. 고치면 사라진다. 고친 내용 없이 다시 저장해도 다시 시도한다(빠진 include를 만든 경우).

## 구조

- `engine/hot_reload`(`yr_hot_reload`, core만 의존): 파일 감시 스레드(25 ms stat) → 디바운스 → FNV-1a 내용 해시 비교 → 역의존 DAG(파일 ← 노드 ← 노드) → 그룹 빌더를 워커에서 실행 → `pump()`가 프레임 경계에서 커밋. 그룹은 전부 성공해야 반영하고, 실패한 노드는 다음 변경 때 함께 다시 빌드한다.
- 셰이더 의존성은 `#include`를 따로 해석하지 않는다. Slang이 실제로 읽은 파일 목록(`CompiledShader::dependencies`)을 쓴다.
- `IRhiDevice::prepare_shader_swap()`: SPIR-V가 같은 모듈과 그 모듈을 쓰는 그래픽·컴퓨트·메시렛 파이프라인을 **워커에서** 새로 만들고, `commit()`은 GPU를 기다린 뒤 기존 핸들에 끼운다. 렌더 패스 코드는 바꾸지 않았다. 새 바인딩이 생긴 셰이더와 검증 오류가 난 파이프라인은 거부한다.
- 런타임 연결은 `engine/runtime/src/runtime_hot_reload.cpp`, 호스트 등록은 `EngineRuntime::hot_reloader()`.

## 측정 (RTX 3070 Laptop)

GPU 시험 `yr_runtime_tests "[hot_reload]"`(디버그, 640×360, 검증 레이어, 오류 0):

| 변경 | 다시 만든 것 | 워커 빌드 | 프레임 경계 교체 | 저장 → 반영 |
| :--- | :--- | ---: | ---: | ---: |
| 공용 헤더 `common/pbr.slang` | 진입점 6개(모듈 6, 파이프라인 3) | 2470 ms(첫 회, Slang 세션 생성 포함), 이후 1.5~1.6 s | 0.8~3.9 ms | 1.6~2.5 s |
| 텍스처 1장 | 1 | 0.3 ms | 2.4 ms | 83 ms(디바운스 60 ms) |

- 파이프라인 생성을 커밋에서 하던 첫 판은 교체가 **2114 ms** 걸렸다(드라이버 컴파일). 워커로 옮겨 3.9 ms가 됐다.
- 실제 플레이어(디버그, 1280×720): UI 문구 교체 109 ms(글리프 굽기·문서 다시 만들기), Luau 교체 9~13 ms.

## 가드레일

| 항목 | 결과 |
| :--- | :--- |
| 끈 상태 픽셀(1080p `lit`, 48프레임, 릴리스, 기준 `50be8e4`) | skyline42_d1d·upsilon_v2·elevator_deck_a·경로 D12 모두 **0픽셀** |
| 끈 상태 비용 | 감시 스레드·기록 없음(리로더를 만들지 않고 프레임당 null 검사 1회). 컴파일러가 include 목록을 모으는 일만 로드 때 추가된다 |
| `perf_gate pathd_ms1` 3회 | **5/5 PASS**. 경로 D p50 **8.82 / 8.83 ms**, p99 10.16 / 12.66 ms, 정상 상태 새 파이프라인 0([`results/perf_gate.txt`](results/perf_gate.txt)). 3회차 일부는 다른 작업의 CPU 부하(bg 45~94%)가 있었으나 중앙값 판정이다. MS1 3장면은 생성 에셋 없이 쟀다(G1.5와 같은 한계) |
| 디버그 전체 시험 | **1046/1046 통과**. 첫 실행은 `sdk/ts/node_modules`가 없어 스크립트 시험 38개가 실패했고, `npm ci` 뒤 38/38 통과. 2시간 제한에 걸려 973~1046번은 따로 실행 |
| Vulkan 검증 오류 | 핫 리로드 GPU 시험·perf_gate 0. 플레이어의 "vertex attribute not consumed" 경고는 기준에도 있음 |
| 빌드 | 디버그·릴리스 `/W4 /WX` 엔진 경고 0 |

G2-c(`8a6d265`) 위로 리베이스한 뒤: 디버그·릴리스 빌드 성공, 관련 시험(핫 리로드·Luau·시퀀서·트리거·스크립트·재질·파이프라인·셰이더) 122/122 통과. 위 표의 픽셀·perf_gate·전체 시험 수치는 리베이스 전 값이다. 리베이스 뒤 perf_gate도 PASS였지만 빌려 온 경로 D 에셋이 그사이 지워져 경로 D 값은 쓰지 않는다.

창 모드 릴리스 플레이(`YR_FRAME_LOG`, 4834프레임, 중앙값 9.8 ms): 플레이 중 셰이더를 고치는 동안(워커 빌드 2.5 s, 교체 2.0 ms) 24 ms를 넘는 프레임이 없었다. UI 문구 교체는 15.4 ms(그 프레임 27 ms), Luau 교체는 1.5~2.6 ms다. 200~490 ms 프레임은 캡처와 게임 진입 때다.

## 통합 검증 (2026-12-23, `164cae1` = G2-c + G2-a + G2-b)

| 항목 | 결과 |
| :--- | :--- |
| 빌드 | 디버그·릴리스 `/W4 /WX` 성공, 엔진 경고 0(릴리스 로그의 경고는 `_deps`·CPM의 서드파티 코드) |
| 디버그 전체 시험 | **1080/1080 통과**(1~700: 2791 s, 701~1080: 3295 s) |
| `perf_gate pathd_ms1` 3회(릴리스) | **5/5 PASS**, 검증 오류 0, 정상 상태 새 파이프라인 0([`results/perf_gate_integrated.txt`](results/perf_gate_integrated.txt)) |
| p50 / p99 (ms) | 경로 D player 13.19 / 14.01, review_cam 13.29 / 14.82, coast 4.38 / 5.30, canyon 1.96 / 3.04, meadow 2.57 / 3.74 |
| `--hot-reload 100` + `--edit-overlay`(릴리스 창 모드) | 셰이더 교체 642~783 ms 뒤 반영(교체 0.5~0.7 ms), 문법 오류 때 직전 버전 유지와 오류 줄 표시, 종료 코드 0 |

- 경로 D 에셋은 `fetch_assets.ps1`(3목록, md5 확인) + `gen_assets.py` + `prepare_path_d.ps1` + D7~D12 장면 체인으로 다시 만들어 쟀고, 체인이 다시 저장한 커밋 파일은 되돌렸다.
- **정정**: 위 표의 경로 D p50 8.82 / 8.83 ms는 다른 작업 트리에서 빌려 온 에셋으로 쟀으므로 기준값으로 쓰지 않는다. 이번 13.2~13.3 ms는 G2-c 로그의 `50be8e4` 13.32 ms와 같은 수준이다. 8.8 ms와 차이 나는 원인(빌려 온 에셋이 불완전했다는 추정)은 확인하지 않았다.
- 한계: 오버레이의 왼쪽 패널이 핫 리로드 오류 줄의 앞부분을 가린다(F1로 끄면 보인다). 가상 패드 `shot` 캡처에는 오버레이가 담기지 않아 창 영역을 직접 잡아 확인했다(`g2b_overlay_window_error.png`). 오버레이 자체 셰이더(`imgui.slang`, `debug_lines.slang`)의 핫 리로드는 확인하지 않았다.
