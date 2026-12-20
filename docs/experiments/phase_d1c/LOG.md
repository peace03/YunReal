# Phase D1-c(항목 205) 로그 — 포렌식(`yr_forensics`)

- 기준: `origin/main` `9da5166`(Phase D1-a 병합본). 세부 계획: [`PLAN.md`](PLAN.md). 불가·후퇴 근거: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 빌드: `windows-msvc-release`(측정·캡처), `windows-msvc-debug -Test`(전체 시험). 기준 실행 파일은 `9da5166` 릴리스 빌드를 작업 트리 밖에 복사해 썼다.
- 측정 장면: 오리지널 슬라이스 `Skyline 42` 4207호(42층 거실·서재·유리 칸막이, [`samples/skyline42/tools/gen_skyline42_d1c.py`](../../../samples/skyline42/tools/gen_skyline42_d1c.py)). `skyline42_d1c`(포렌식 켬), `_off`(같은 컴포넌트 전부 꺼짐), `_base`(포렌식 컴포넌트 없음). 1920×1080, `yunreal_player --mcp`.
- 도구: [`tools/forensics_bench.py`](tools/forensics_bench.py)(비용·비교, `render.profile_frame` 300프레임·예열 120), [`tools/capture_shots.py`](tools/capture_shots.py), [`tools/bit_identity.py`](tools/bit_identity.py), `scripts/perf_gate.py`. 원자료: [`results/`](results/).
- 측정 환경 메모: 같은 GPU에서 다른 묶음 워커(D1-b 등)의 플레이어·시험이 번갈아 돌아, 몇몇 perf_gate 실행에 배경 GPU 사용률(perf_gate의 `bg`) 37~97% 구간과 p50이 통째로 30 ms대로 뛰는 실행이 섞였다(기준 실행 파일도 같은 현상, 7절).

## 1. 결론

| 항목 | 목표 | 측정 | 판정 |
| :--- | ---: | ---: | :---: |
| 스캔(마스크 + 합성 GPU) | ≤ 0.2 ms | **0.130~0.148 ms**(대상 5, 1080p) | 통과 |
| 타임라인 스크러버(CPU, 캐릭터 1 + 강체 1 + 파편 64) | ≤ 0.1 ms | **21~25 µs/프레임**(첫 스크럽 프레임 최대 0.77 ms 1회) | 통과(첫 프레임 메모) |
| 홀로그램(사전 패스 + 색 GPU) | ≤ 0.3 ms | **0.027~0.031 ms**(26.7k 삼각형 메시 1) | 통과 |
| 파괴 평균(파편 64, 깨진 뒤 2 s) | ≤ 0.2 ms | **0.184 ms**(물리 스텝 증가 0.147 + 파편 드로 0.037) | 통과 |
| 스크럽 앞뒤 반복 포즈 해시 | 동일 | **동일**(0.5 s 세 번·3.0 s 두 번 같은 해시) | 통과 |
| 경로 D 1080p p50 | ≤ 15.0 ms | **13.38~13.78 ms**(새 5회의 조용한 실행) | 통과 |
| perf_gate P99 | 통과 | 새 2·5회차 두 항목 모두 통과, 1·3·4회차는 다른 워커 GPU 사용 구간에서 한 건씩 실패(기준도 같은 흔들림) | 통과(7절) |
| 끈 상태 비트 동일 | 0픽셀 | **22장 모두 0픽셀**(기준 vs 새 12장, 새 재실행 8장, 꺼짐 vs 없음 2장) | 통과 |
| 검증 오류 | 0 | 모든 벤치·캡처·perf_gate·시험 **0** | 통과 |

- 채택: (A) 지터 없는 객체 ID 마스크 스캔, (A) CPU 팔레트 포즈 캐시, (A) TAA 뒤 깊이 사전 패스 홀로그램, (A) 로드 시 보로노이 사전 분할. 비교안 수치는 3~6절.
- 모든 새 기능은 기본 꺼짐. 포렌식 컴포넌트가 없는 장면은 `begin_forensics_frame`의 첫 검사(`count<>` 6개)에서 돌아가 상태·패스·리소스를 만들지 않는다.

## 2. 구현

| 위치 | 내용 |
| :--- | :--- |
| `engine/forensics`(L2, `yr_forensics`) | `ForensicRenderer`(스캔 마스크·합성, 홀로그램 사전 패스·색, 오버레이 5패스), `build_overlay_quads`(근평면 클리핑·라벨 배치), `PoseCache`(링 버퍼, nlerp, FNV 상태 해시), `fracture_voronoi`(manifold `TrimByPlane` 보로노이 + 원본 교집합, 결정론 시드). manifold는 PRIVATE |
| `shaders/forensics/*.slang` | `forensic_scan`(VS/FS 마스크, CS 합성), `forensic_hologram`(VS, FS 깊이·색), `forensic_overlay`(정점 없는 사각형, MSDF) |
| `engine/runtime/src/runtime_forensics*.cpp` | 프레임 앞 타임라인 키/스크럽 포즈(렌더 동안만 변환 덮기 → 프레임 끝 복원), 캐릭터 팔레트 녹화·재생 훅, 파편(분할·업로드·볼록 껍질·`debris` 바디·드로), 패스 등록(`final_ldr`, PostFX 뒤), MCP 4종 |
| `runtime_sim.cpp` | 스크럽 중에는 시뮬 스텝을 일시정지 스텝으로 바꾼다(물리·AI·캐릭터 경로 정지, 역방향 물리 없음) |
| ECS·스키마·d.ts | `ForensicScan`·`ForensicScannable`·`ForensicOverlay`·`ForensicHologram`·`ForensicTimeline`·`Destructible` |
| 시험 | `tests/unit/forensics`(포즈 캐시 결정론·링 버퍼·비용, 분할 부피 보존·결정론·충격점 편향·비상자 원본, 오버레이 클리핑), `tests/unit/runtime/test_runtime_forensics.cpp`(모두 꺼짐 0바이트 차이·패스 존재·검증 0, 파괴 64조각·스크럽 해시·스크럽 중 녹화 정지) |

## 3. 스캔 외곽선: ID 마스크(A) vs 스텐실식 지터 마스크(B)

- (B)는 진짜 스텐실 대신 같은 패스를 TAA 지터 투영으로 그린 마스크다(스텐실 포맷 교체 불가 근거는 IMPOSSIBLE 1).
- 비용: 마스크 + 합성 GPU (A) 0.130 ms, (B) 0.129 ms(같은 일, 투영만 다름). 포렌식 전체(스캔 + 홀로그램 + 오버레이) 0.182 ms.
- 깜박임(정지 카메라, TAA 수렴 뒤 연속 프레임 사이 채널 차 > 24인 화소 수, 2~4번째 쌍 평균. 첫 쌍은 캡처 모드 전환이라 뺐다): 스캔 끔 **227**, (A) **91**, (B) **1,515**. (B)는 지터가 바뀔 때마다 얇은 팔다리·유리 가장자리 외곽선이 1픽셀씩 흔들린다. (A)는 끈 상태와 같은 수준이다. [`results/forensics_bench.json`](results/forensics_bench.json) `scan`
- 얇은 물체 끊김 비율은 따로 재지 않았다(같은 마스크 해상도라 (A)·(B) 차이는 위 깜박임으로 드러남).
- 캡처: `shots/d1c_scan_jittered_vs_id_crop.jpg`(정지 화면에서는 비슷하고 차이는 시간 방향).

## 4. 타임라인: CPU 팔레트 포즈 캐시(A) vs 전부 VAT(B)

- 녹화: 파괴 직후부터 4 s(240 렌더 프레임, 30 Hz 키 121개), 트랙 66(캐릭터 1 = 관절 59, 의자 1, 파편 64). 키 녹화 CPU 평균 0.27 µs, 최대 0.9 µs.
- 스크럽 CPU(렌더 프레임당, 모든 트랙 샘플): **21~25 µs**(4개 시점으로 옮겨 가며 10프레임씩). 첫 스크럽 프레임은 최대 0.77 ms 한 번(캐시 메모리 첫 접근·의자 변환 덮기 첫 실행). 스크럽 중 프레임 p50 3.00 ms, 검증 0.
- 결정론: `hash_times` [0.5, 3.0, 1.2, 0.5, 3.0, 2.2, 0.5]의 해시가 같은 시각끼리 모두 같다(0.5 s 3회 `4fe9ffc3c12f3d9b`). 2.2 s와 3.0 s가 같은 것은 파편이 모두 잠들고 idle 클립이 끝 포즈에 멈춘 상태라서다.
- 메모리(20 s 용량 601키 기준): (A) **2.41 MB**, (B) 녹화 대상 정점(안드로이드 13,380 + 파편 3,564)을 키마다 16 B로 구우면 **163 MB**(67.7배). (B)는 녹화가 끝난 뒤 굽기 시간도 든다(D1-a VAT 굽기 참고). 단위 시험에서 같은 비교(8k 정점 캐릭터)도 확인.
- 실행 메모: 키는 **렌더 프레임마다** 찍힌다(보이는 포즈를 남긴다). MCP `sim.step`만 여러 번 돌리고 렌더하지 않으면 그 사이는 기록되지 않는다.
- 캡처: `shots/d1c_timeline_live_vs_scrub.jpg`(왼쪽: 깨진 뒤 2 s 실시간, 오른쪽: 같은 장면을 깨진 직후로 스크럽 — 파편이 공중에 있음).

## 5. 홀로그램: 깊이 사전 패스(A) vs 단순 가산(B) vs G-버퍼 디더(C)

- 비용(ViewPane, 26.7k 삼각형 안드로이드 1체): (A) 0.031 ms(사전 0.014 + 색 0.012~0.017), (B) 0.016 ms.
- 겹침 과다 가산: (B)−(A) 휘도가 8 이상 밝은 화소 **116,212**(홀로그램이 덮은 131,766화소의 88%), 최대 +139. 몸 뒤쪽 면·겹친 팔이 한 번 더 더해져 얼굴·팔 안쪽이 번진다. (A)는 가장 가까운 면만 더한다. `shots/d1c_holo_additive_vs_prepass.jpg`(왼쪽 (B), 오른쪽 (A)).
- TAA 고스팅: (A)·(B)는 `final_ldr`(TAA 뒤)에 합성해 히스토리에 들어가지 않는다(원리상 0). (C)는 IMPOSSIBLE 2.

## 6. 파괴: 로드 시 사전 분할(A) vs 깨지는 순간 분할(B)

| | (A) prefracture | (B) runtime |
| :--- | ---: | ---: |
| 장면 로드 때 분할(64조각, 1,188삼각형, 평면 자르기 1,203회) | 87.5~116 ms(1회) | 0 |
| 깨지는 CPU(`forensics.break`, 분할 + 업로드 + 바디 64) | **0.15~0.20 ms** | **108~128 ms** |
| 깨지는 프레임(다음 렌더 프레임 안에서 깸, 60프레임) | **4.06 ms**(p50 2.87, 최대 4.41) | **113.3 ms 히치**(p99 = 최대) |
| 깨진 뒤 2 s 물리 스텝(평균 / p99) | 0.152 / 0.332 ms(깨기 전 0.005) | 0.157 / 0.347 ms |
| 파편 드로 CPU(평균 / 최대) | 0.037 / 0.075 ms | 0.043 / 0.114 ms |
| 파괴 평균(물리 증가 + 파편 드로) | **0.184 ms** | 0.194 ms |

- 부피 보존: 원본 0.0384 m³ = 조각 합 0.0384 m³(단위 시험 오차 1e-3 이내, 팔면체 원본 포함). 같은 시드는 비트 동일.
- 2 s 뒤 깨어 있는 바디 0(섬 잠재우기). 파편은 `debris` 레이어라 정적 지오메트리와만 부딪친다(계획과 다른 점 9절).
- 캡처: `shots/d1c_pane_whole_vs_broken.jpg`, `shots/d1c_pane_break_0p2s_ViewPane.jpg`(충격점 쪽으로 잘게 모인 방사형 조각).

## 7. 가드레일

- **비트 동일**([`results/bit_identity.json`](results/bit_identity.json), 1080p lit 48프레임): 기준 `9da5166` vs 새 릴리스 — 경로 D D12 player·review_cam, 우프실론 그레이박스·v2·v3 각 2시점, Skyline 42 D1-a Camera·ViewDoor **12장 모두 0픽셀**, 새 재실행끼리 8장 0픽셀(D1-a 때 D12에서 보이던 1 LSB 흔들림도 이번엔 없음). 새 실행 파일에서 4207호 포렌식 전부 꺼짐 vs 컴포넌트 없음 2장 **0픽셀**. 런타임 시험도 같은 조건(160×96) 0바이트 차이를 확인한다.
- **perf_gate**(`scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam`, 3회 중앙값, 검증 레이어 켬). 경로 D 에셋은 다른 워커 작업 트리의 준비본을 작업 트리 밖으로 복사해 정션으로 연결했고 측정 뒤 지웠다.

  | 실행 | player p50 / p99 | review_cam p50 / p99 | 판정 | 실행 중 배경 |
  | :--- | ---: | ---: | :--- | :--- |
  | 새 1 | 13.49 / 27.11 | 13.84 / 17.83 | player P99 실패 | bg 97%·47%, 한 실행 p50 22.2 |
  | 기준 1 | 13.64 / 18.04 | 13.50 / 18.57 | 통과 | 한 실행 p50 17.96 |
  | 새 2 | **13.47 / 18.29** | **13.46 / 20.47** | **통과** | 조용함(bg 0~1%) |
  | 기준 2 | 13.89 / 22.46 | 13.44 / 17.78 | 통과 | 한 실행 p50 26.55, bg 83% |
  | 새 3 | 13.38 / 18.03 | 13.53 / 30.71 | review_cam P99 실패 | 실행 p50 33.3·31.0, bg 85% |
  | 새 4 | 13.74 / 22.51 | 30.20 / 33.02 | review_cam 실패 | 실행 p50 30.8·30.6, bg 97% |
  | 새 5 | **13.40 / 18.33** | **13.42 / 20.85** | **통과** | bg 0~27% |

  실패한 세 번은 모두 다른 프로세스(같은 GPU의 D1-b 워커 플레이어·시험)가 돌던 구간이다. 한 실행 전체가 p50 30 ms대로 뛰는 현상이 기준 실행 파일(기준 2, 26.55 ms)에도 나타났고, D12에는 포렌식 컴포넌트가 없어 새 코드는 첫 검사에서 돌아간다(비트 동일 0픽셀). 조용한 실행의 p50은 새 13.38~13.78 ms, 기준 13.44~13.89 ms로 같은 범위다. 정상 상태 새 파이프라인 0, 검증 오류 0. [`results/perf_gate/`](results/perf_gate/)
- **검증 오류 0**: 벤치·캡처·perf_gate 모든 세션, 런타임 시험(검증 레이어 켬).
- **시험**: `windows-msvc-debug -Test` 결과는 8절.

## 8. 시험

- 릴리스: `yr_forensics_tests` 6건 431단언 통과, `yr_runtime_tests "[forensics]"` 2건 225단언 통과(검증 레이어 켬).
- 디버그 전체(`scripts/build.ps1 -Preset windows-msvc-debug -Test`, 889건): 첫 실행은 2시간 도구 제한으로 843번까지 돌았고, 실패 33건은 모두 `sdk/ts/node_modules`가 없어 SDK 폴더를 못 찾은 스크립트 시험(`REQUIRE(!sdk_dir.empty())`, 0.05 s)이었다. `npm ci`(sdk/ts) 뒤 그 33건과 남은 844~889번 46건을 `ctest -I`로 다시 돌려 **79건 모두 통과** → 889건 전부 통과. 이번 변경과 관련된 `D1: generated SDK d.ts matches sdk/ts/yunreal.d.ts`·`tsc --noEmit` 검증도 통과. 지형 G-Buffer 2.0 ms 기존 실패는 이번 디버그 실행에서 나타나지 않았다.

## 9. 계획과 달라진 점

- 홀로그램 색 패스는 RHI에 `CompareOp::Equal`이 없어 사전 패스 깊이에 `GreaterOrEqual`(쓰기 없음)로 시험한다. 역 Z에서 사전 패스가 가장 가까운 면만 남기므로 결과는 EQUAL과 같다.
- 파편끼리 충돌: 계획은 "파편끼리 충돌 유지"였으나 기존 `debris` 오브젝트 레이어(항목 195)는 정적과만 충돌한다. 그 상태로 평균 0.184 ms라 목표 안이고, 파편끼리 충돌 켬 비교는 하지 않았다(IMPOSSIBLE 4).
- 메시 원본(`source: "mesh"`) 분할이 실패하면 계획의 "AABB 상자로 대체" 대신 경고 후 그 Destructible을 끈다(`enabled = false`). 4207호 유리·시험은 상자 원본이다.
- MSDF 아틀라스(`consola.ttf`, 터미널 문자 집합)를 처음 오버레이를 그리는 프레임에 굽는다: **1.83 s 1회**(장면 로드 직후 첫 프레임). 다이제틱 단말기와 같은 굽기라 캐시·공유는 다음 묶음으로 남긴다(11절).
- `scene.patch`는 엔티티를 새 id로 다시 만들어 사전 분할이 다시 돈다(87~116 ms). 깨지는 프레임 측정은 그래서 `forensics.break`의 `defer`(다음 렌더 프레임 안에서 깸)로 했다.

## 10. 캡처(전/후, 절대 경로)

저장소 사본은 `shots/`, 같은 파일의 사본은 `C:\Users\yph20\AppData\Local\YunReal\phase_d1c_shots\`(승인 전 삭제 금지).

| 결정 | 전 | 후 / 비교 |
| :--- | :--- | :--- |
| 포렌식 층 전체(거실) | `...\phase_d1c_shots\d1c_base_Camera.jpg` | `...\phase_d1c_shots\d1c_forensics_Camera.jpg`, 나란히 `d1c_Camera_before_vs_after.jpg` |
| 포렌식 층 전체(서재) | `d1c_base_ViewStudy.jpg` | `d1c_forensics_ViewStudy.jpg`, 나란히 `d1c_ViewStudy_before_vs_after.jpg` |
| 스캔 마스크 | `d1c_scan_jittered_Camera.jpg` | `d1c_scan_id_Camera.jpg`, 2배 확대 `d1c_scan_jittered_vs_id_crop.jpg` |
| 홀로그램 | `d1c_holo_additive_ViewPane.jpg` | `d1c_holo_prepass_ViewPane.jpg`, 나란히 `d1c_holo_additive_vs_prepass.jpg` |
| 파괴 | `d1c_pane_whole_ViewPane.jpg` | `d1c_pane_break_0p2s_ViewPane.jpg`, `d1c_pane_break_2s_ViewPane.jpg`, 나란히 `d1c_pane_whole_vs_broken.jpg` |
| 타임라인 | `d1c_pane_break_2s_ViewPane.jpg` | `d1c_timeline_scrub_ViewPane.jpg`, 나란히 `d1c_timeline_live_vs_scrub.jpg` |
| 위에서 본 전경 | — | `d1c_forensics_ViewTop.jpg` |

## 11. 남은 문제

- 타임라인은 `Destructible.broken`·숨긴 유리 메시를 기록하지 않는다. 깨지기 전 시각으로 스크럽하면 파편은 첫 기록 포즈(깨진 직후)에 있고 유리판은 숨겨진 채다.
- 첫 스크럽 프레임 CPU 0.77 ms 1회(이후 21~25 µs). 캐시 미리 만지기로 줄일 수 있다.
- MSDF 아틀라스 첫 굽기 1.83 s(오버레이가 처음 보이는 프레임). 단말기 글꼴과 아틀라스 캐시 공유 필요.
- 파편끼리 충돌 비교, 얇은 물체 외곽선 끊김 비율 정량화는 하지 않았다.
- perf_gate는 공유 GPU 때문에 5회 중 2회(새 2·5)만 두 항목 동시 통과다. 실패 3회는 모두 다른 워커의 GPU 사용 구간이며 기준 실행 파일도 같은 구간에서 26.55 ms 실행이 나왔다.

## 12. 재현

```bash
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
python samples/skyline42/tools/gen_skyline42_d1c.py                 # 4207호 장면 3종·재질
build/windows-msvc-release/tests/unit/forensics/yr_forensics_tests.exe
build/windows-msvc-release/tests/unit/runtime/yr_runtime_tests.exe "[forensics]"
python -P docs/experiments/phase_d1c/tools/forensics_bench.py         # frame,scan,holo,timeline,break
python -P docs/experiments/phase_d1c/tools/capture_shots.py
python -P docs/experiments/phase_d1c/tools/bit_identity.py --base <9da5166 yunreal_player.exe>
# 경로 D 에셋(LOG_D4 "파이프라인" + D7~D12) 준비 뒤
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam [--exe <기준>]
```
