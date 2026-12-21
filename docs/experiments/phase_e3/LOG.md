# Phase E3(항목 213) — 월드: 32레이어 컨트롤 맵 지형 · 청크 SDF 복셀 + Transvoxel LOD 측정 기록

- 계획: [`PLAN.md`](PLAN.md). 기준: `origin/main` `aa64146`(E1 병합본).
- 도구: [`tools/e3_scenes.py`](tools/e3_scenes.py)(측정 장면·하이트맵·레이어 32장·컨트롤 맵 생성), [`tools/e3_measure.py`](tools/e3_measure.py)(지형·복셀·덧씌움 측정과 캡처), [`tools/bit_identity.py`](tools/bit_identity.py), [`tools/mcp_session.py`](tools/mcp_session.py), `scripts/perf_gate.py`, `scripts/check_third_party_licenses.py`.
- 원자료: [`results/`](results/) — `e3_measure.json`(2차 전체 측정, 표의 기준), `e3_measure_run1.json`(1차 전체), `e3_measure_voxel.json`·`e3_measure_overlay_voxel.json`(구현 중 부분 측정, 업로드 페이지·콜라이더 단순화 전 코드), `bit_identity.json`, `perf_gate_{new,base,rebased}.txt`. 캡처: [`shots/`](shots/).
- 측정 환경: RTX 3070 Laptop급 GPU, 릴리스(RelWithDebInfo), 1920×1080. 타이밍 세션은 검증 레이어를 끄고(검증 레이어가 `record_submit` CPU를 2.5 → 6.0 ms로 늘려 프레임 시간을 가린다), 같은 장면의 캡처 세션은 검증 레이어를 켜고 오류 수를 센다. 측정 내내 다른 워커의 GPU 시험(ctest)이 함께 돌았다. 그래서 GPU 패스 시간은 3회 최솟값·3라운드 중앙값으로 보고, 켬/끔 비교는 같은 세션 안에서 교대로 쟀다.

## 1. 결론

컨트롤 맵과 복셀 둘 다 구현해 기본 꺼짐으로 병합한다. 컨트롤 맵은 32레이어에서 `terrain_gbuffer` +0.04~0.12 ms로 기준(≤ +0.2 ms)을 충족했다. 복셀은 이음매 균열 0, 편집 히치 0, 청크 재메시 ≤ 1 ms, 콜라이더 ≤ 3 ms를 충족했다. 기준 미달은 셋이다: 복셀을 단독 지면으로 쓸 때의 Δp50(+1.35 ms, 덧씌움 용도는 +0.05 ms), 복셀 메인 스레드 최댓값(7회 중 2회 1프레임 0.68·1.03 ms), 첫 스트리밍 세트 업로드(1프레임 6.2 ms). 근거는 [`IMPOSSIBLE.md`](IMPOSSIBLE.md)에 적었다. 끈 상태는 기준 대비 32쌍 모두 0픽셀이고, perf_gate는 통과했다.

| 지표(PLAN 3절) | 목표 | 결과 | 판정 |
| :--- | :--- | :--- | :--- |
| 컨트롤 맵 G-버퍼 증가 | ≤ +0.2 ms | 시험 3시점 +0.042 / +0.049 / +0.117 ms, 플레이어 2시점 +0.068 / +0.081 ms | 충족 |
| 컨트롤 맵 VRAM | 기록 | 장치 VRAM 462.7 → 549.6 MiB(+86.9). 레이어 배열 8 → 32장(512², RGBA8 3종 + 밉: 32 → 128 MiB 계산), 스플랫 2장 대신 R32_UINT 1025² 4.0 MiB | 기록 |
| 복셀 청크·LOD | 32³, LOD 3단 | 32³ 셀, LOD0/1/2 = 20/44/38청크(복셀 0.5/1/2 m) | 충족 |
| 이음매 균열 | 0 | 스트리밍 지형 24.3만 삼각형(편집 10회 뒤): 열린 모서리 0, 비다양체 0, 방향 불일치 0. 시험의 닫힌 블롭 LOD 경계: 0(전이 셀 없으면 > 0) | 충족 |
| 구 편집 r = 2 m 재메시 | ≤ 2 ms(워커) | 청크당 메싱 p50 0.61 / 최대 0.93 ms, 편집 적용 p50 0.06 ms. 편집당 1~4청크 | 충족 |
| 콜라이더 재생성 | ≤ 3 ms | 청크당 p50 1.68 / p95 2.32 / 최대 2.53 ms(1차 최대 3.40 ms 1회) | 충족(1차 1회 초과) |
| 메인 스레드 정지 | ≤ 0.5 ms, 히치 0 | 프레임 히치 0(편집 10회 × 30프레임, p99 4.0~4.6 ms). 복셀 메인 p95 0.16 ms, 최대 1.03 ms(1프레임) | 히치 충족, 최댓값 **미달**(IMPOSSIBLE 2) |
| 복셀 렌더 + 물리 Δp50 | ≤ 1.0 ms | 단독 지면 대 하늘 +1.35 ms, 클립맵 지형 + 복셀 바위 덧씌움 +0.05 ms | 단독 **미달**, 덧씌움 충족(IMPOSSIBLE 1) |
| 기존 경로 비교 | 기록 | 같은 지면: 복셀 p50 3.91 / GPU 3.45 ms 대 클립맵 4.70 / 4.20 ms(아래 3.3) | 기록 |

| 가드레일 | 목표 | 결과 |
| :--- | :--- | :--- |
| 경로 D D12 1080p p50 | ≤ 15.0 ms | 새 player 13.45 / review_cam 13.39 ms(기준 13.31 / 13.28), perf_gate **PASS**. E2 병합본에 rebase한 최종 빌드 13.44 / 13.32 ms(p99 14.07 / 14.39), PASS |
| 검증 오류 | 0 | 측정·캡처·비트 동일·perf_gate 모두 **0** |
| 끈 상태 비트 동일 | 0픽셀 | 기준 `aa64146` 대 새 릴리스 16장 + 새 재실행 16장 = **32쌍 모두 0픽셀** |
| 기존 시험 | 통과(지형 G-Buffer 2.0 ms 제외) | 디버그 958건 모두 통과(rebase 전 840건 + rebase 뒤 나머지·E2 추가·`[voxel]` 128건, 5절). 경고 0 |

## 2. 구현 요약

### 2.1 32레이어 컨트롤 맵(`Terrain.control_map`)

- Terrain3D(MIT, `ea9067b`)의 **방식만** 자체 코드로 옮겼다. 하이트맵 정점마다 uint32 하나: 기본 id `v>>27`, 덧칠 id `(v>>22)&31`, 블렌드 `(v>>14)&255`, 구멍 비트 2. 원시 `.r32` 파일을 `runtime_terrain_control.cpp`가 읽어 R32_UINT 텍스처로 올린다.
- 셰이더는 기존 `terrain_gbuffer.slang`을 `YR_TERRAIN_CONTROL` define으로 한 번 더 컴파일한다(`terrain_control_pass.cpp`, 첫 사용 때 PSO 4종 지연 생성: full/legacy × 구멍 유무). define이 없으면 소스가 그대로라 기존 PSO 출력이 같다.
- `terrain_control_top4`: 텍셀 4개 × (기본, 덧칠)의 쌍선형 가중치를 같은 id끼리 합친 뒤 상위 4개 레이어만 기존 Height-Blend·절벽 트라이플래너·무늬 하한·매크로 페이드에 넘긴다. 레이어 샘플 수는 스플랫 경로와 같은 상한이다. 레이어별 타일 크기 32개는 전용 cbuffer(바인딩 15)로 넘겨 `TerrainConstants`(608 B)는 바꾸지 않았다.
- 구멍 비트: 가장 가까운 텍셀 기준으로 G-버퍼에서만 버린다(구멍이 하나라도 있으면 구멍 PSO, 없으면 early-Z 유지).

### 2.2 청크 SDF 복셀(`yr_voxel` L2 + `VoxelVolume` + MCP `voxel.*`)

- SDF: `yr::noise`(E1) fBm 높이장 − 3D 노이즈 동굴(`shape: terrain`) 또는 노이즈 구(`blob`), 구 편집(추가/삭제). 같은 월드 정수 좌표는 어느 청크·LOD에서 재도 비트가 같다.
- 메싱: Transvoxel 정규 셀 + LOD 경계 면의 전이 셀. 표는 **EricLengyel/Transvoxel(MIT, `51a494f`)** 의 `Transvoxel.cpp`를 CPM `DOWNLOAD_ONLY`로 받아 `#include`한다(저장소에 사본 없음, godot_voxel 표 미사용). 정점은 작은 좌표 → 큰 좌표 방향으로 보간해 이웃 청크 정점이 비트 단위로 같다.
- 전이 폭: 기본 0(전이 셀을 청크 면 안에 둠). 논문식 0.5셀 폭도 구현했고 시험의 세 LOD 배치 3개에서 열린 모서리 0이었다(11.8만 삼각형씩). 0.5는 같은 LOD 이웃과 공유하는 면 정점을 한쪽만 옮기므로 기본으로 두지 않았다.
- 스트리밍: 카메라 주변 상자 안을 LOD 잎 청크로 고르고(이웃 LOD 차 ≤ 1), 워커 2개가 생성·편집·메싱·콜라이더 조리를 한다. 새 세트는 모든 청크가 준비되고 업로드가 끝난 뒤 한 번에 바꾼다. GPU는 공유 VB/IB 페이지(12 + 6 MiB) 범위 할당, 보이는 청크 먼저·나머지는 프레임당 0.25 ms 예산, 반환 범위는 4프레임 뒤 재사용.
- 충돌: LOD0 청크만 정적 메시 바디. 워커에서 meshoptimizer로 단순화(오차 voxel/6, 경계 잠금, 3779 → 255 삼각형)한 뒤 `PhysicsWorld::prepare_mesh_shape`, 메인에서 바디 생성. 교체된 셰이프는 새 `release_mesh_shape`로 비운다.
- MCP: `voxel.status`(통계·가장 느린 프레임 내역·이음매 검사), `voxel.edit`(구 추가/삭제, 표면 스냅, 커밋 대기).

## 3. 측정

### 3.1 컨트롤 맵 대 8레이어 스플랫(같은 1025² 하이트맵·시점)

시험 `test_runtime_terrain_control.cpp`(1080p, `terrain_gbuffer` GPU 타임스탬프 3회 최솟값, 단언 Δ ≤ 0.2 ms):

| 시점 | 스플랫 8레이어 | 컨트롤 맵 32레이어 | Δ |
| :--- | :--- | :--- | :--- |
| horizon | 1.091 ms | 1.134 ms | +0.042 ms |
| oblique | 0.999 ms | 1.048 ms | +0.049 ms |
| top_down | 0.794 ms | 0.911 ms | +0.117 ms |

플레이어(`e3_measure.py` 지형, 검증 끔, 120프레임, 패스는 3회 최솟값의 3라운드 중앙값):

| 시점 | `terrain_gbuffer` 스플랫 → 컨트롤 | 그림자 | 프레임 p50 | 장치 VRAM |
| :--- | :--- | :--- | :--- | :--- |
| Cam(원경) | 1.158 → 1.226 ms(+0.068) | 0.127 → 0.129 ms | 4.47 → 4.57 ms | 462.7 → 549.6 MiB |
| CamNear(근경) | 1.334 → 1.415 ms(+0.081) | 0.177 → 0.175 ms | 5.02 → 5.26 ms | 같음 |

- 1차 측정(GPU 경합이 더 컸음)은 Cam +0.081, CamNear +0.185 ms였다(`e3_measure_run1.json`).
- 렌더 시험(`test_runtime_terrain_control.cpp`)은 32레이어 장면에서 화면 전체가 덮이고 서로 다른 레이어 색이 24종 이상 나오며, 모든 텍셀에 구멍 비트를 켜면 덮인 픽셀이 0임을 단언한다.

### 3.2 복셀 스트리밍·편집(`voxel` 장면, 볼륨 320 × 128 × 320 m)

| 항목 | 값 |
| :--- | :--- |
| 표시 청크(LOD0/1/2) | 20 / 44 / 38 = 102청크, 24.2만 삼각형, 13.0만 정점 |
| 메모리 | GPU 메시 9.1 MB(예약 페이지 18.9 MB), SDF 표본 37.4 MB(CPU) |
| 생성(워커, 청크당) | p50 1.23 / p95 6.19 ms(218청크) |
| 메싱(청크당) | 스트리밍 최대 1.04 ms, 편집 p50 0.61 / 최대 0.93 ms |
| 콜라이더 | 20바디, 4.6만 → 3.9천 삼각형(단순화), 조리 p50 1.30 / 최대 2.43 ms |
| 편집 10회(삭제 8, 추가 2, r = 2 m, 표면 스냅) | 편집당 1~4청크, 청크당(편집+메싱+콜라이더) p50 2.16 / 최대 3.58 ms, 커밋까지 벽시계 p50 6.75 ms |
| 편집 중 프레임 | 히치 0(10회 모두), 프레임 p50 3.86~3.96 ms, p99 3.97~4.56 ms |
| 복셀 메인 스레드(310프레임) | p50 0.11, p95 0.16, 최대 1.03 ms(IMPOSSIBLE 2). 업로드 p95 0.10, 바디 p95 0.11 ms |
| 편집 뒤 이음매 검사 | 열린 0, 비다양체 0, 방향 불일치 0(퇴화 삼각형 762·영역 외곽 1,030 모서리 제외) |
| 검증 켬 세션 | 검증 오류 0, 편집 프레임 히치 0 |

### 3.3 기존 지형 경로와 비교(같은 Cam 시점, 3라운드 교대 중앙값)

| 상태 | 프레임 p50 | GPU 합 | G-버퍼(삼각형) | 그림자 | 장치 VRAM |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 없음(하늘) | 2.57 ms | 2.11 ms | 0.02 ms | 0.03 ms | 462.7 MiB |
| 복셀 지면 | 3.91 ms | 3.45 ms | 0.34 ms(11.0만) | 0.31 ms | 478.7 MiB |
| 클립맵 높이장(1025², 같은 하이트맵) | 4.70 ms | 4.20 ms | 1.16 ms(8.3만) | 0.15 ms | 462.7 MiB |

- 복셀은 컬링 뒤 삼각형이 더 많아도 G-버퍼가 0.82 ms 싸다. 클립맵 G-버퍼 비용의 대부분은 레이어 재질(스플랫·트라이플래너·무늬 하한)이고, 복셀 재질은 단색 + 선택적 3축 투영 알베도다. 같은 품질로 비교한 것은 아니다.
- 덧씌움(`terrain_overlay`: 스플랫 8레이어 클립맵 + 복셀 바위 r 14 m, 12청크 2.5만 삼각형): 바위 켬 5.15 / 끔 5.11 ms, Δp50 +0.05 ms(1차 0.0 ms).

## 4. 캡처(사본 `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\`, 저장소 [`shots/`](shots/))

| 파일(절대 경로) | 내용 |
| :--- | :--- |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_terrain_splat8_cam_lit.jpg`(`_albedo`, `camnear_*`) | 전: 8레이어 스플랫 2장 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_terrain_control32_cam_lit.jpg`(`_albedo`, `camnear_*`) | 후: 32레이어 컨트롤 맵(8계열 × 4변형, 덧칠 블렌드) |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_voxel_cam_lit.jpg` | 복셀 지면(동굴 입구 포함) |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_voxel_cam_lod_colors.jpg` | LOD 색(LOD0 빨강, 1 초록, 2 파랑) — 경계에 균열 없음 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_voxel_cam_clipmap.jpg` | 같은 시점, 기존 클립맵 높이장 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_voxel_camnear_lit_before.jpg` / `_after.jpg` | 편집 전/후(구 삭제 8, 추가 2, r = 2 m) |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e3_shots\e3_overlay_camnear_lit.jpg` | 클립맵 지형 + 복셀 바위 덧씌움 |

## 5. 비트 동일·perf_gate·시험

- 비트 동일([`results/bit_identity.json`](results/bit_identity.json), 1080p `lit`, 48프레임): 기준 `aa64146` 릴리스(그 커밋의 `shaders/`·`sdk/`를 둔 폴더를 cwd로 실행) 대 새 릴리스 — 경로 D D12(player, review_cam), 우프실론 core·v2·v3, Skyline 42 D1-a·D1-c·D1-d, E3 스플랫 8레이어 지형(Cam, CamNear) 각 2시점 16장 + 새 재실행 16장 = **32쌍 모두 0픽셀**, 검증 오류 0.
- perf_gate `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회): 새 player p50 13.45 / p99 18.41, review_cam 13.39 / 15.54 ms, **PASS**, 검증 오류 0, 정상 상태 새 파이프라인 0. 같은 시각 기준 13.31 / 14.77, 13.28 / 18.46 ms, PASS. 렌더가 비트 동일하므로 p99 차이는 다른 워커 GPU 작업에 따른 흔들림이다(새 review_cam 2회차 p50 38 ms, 기준 player 2회차 17 ms가 같은 원인). [`results/perf_gate_new.txt`](results/perf_gate_new.txt), [`results/perf_gate_base.txt`](results/perf_gate_base.txt). rebase 뒤 최종 릴리스(경합이 적던 때): player 13.44 / p99 14.07, review_cam 13.32 / 14.39 ms, PASS, 검증 오류 0([`results/perf_gate_rebased.txt`](results/perf_gate_rebased.txt)).
- 경로 D 에셋은 `fetch_assets.ps1`(3목록) + `gen_assets.py` + `prepare_path_d.ps1` + D7~D12 장면 체인으로 git 제외 폴더에 다시 만들어 쟀고 지웠다. 체인이 다시 저장한 장면 파일 8개는 되돌렸다.
- 새 시험: `[voxel]` 9사례(7,642 단언: SDF 비트 일치, 닫힌 블롭, LOD 경계 이음, 세 LOD 배치, 메싱 시간, 콜라이더 단순화, 세트 교체, 편집 재메시·이음, 늦게 들어온 청크의 편집 재생), runtime `[voxel]` 1사례(스트리밍·레이캐스트 `user_data`·비동기 편집 메인 스레드·대기 편집 1.5 m 이상 파임·이음매 0·끄면 해제), runtime 컨트롤 맵 2사례(32레이어 렌더·구멍, 1080p 비용).
- 디버그 전체(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 2시간 실행 제한에 걸려 952건 중 840건까지 돌았고 **840건 모두 통과**했다(제외 대상 지형 G-Buffer 2.0 ms 시험 #752도 이번에는 통과). 그 뒤 `origin/main`(E2 병합본 `4afb7f9`)에 rebase하고 디버그를 다시 빌드해, 남은 시험과 E2가 추가한 시험 전부(앞선 840건과 이름이 겹치지 않는 118건)와 `[voxel]` 10건 = **128건을 모두 통과**했다(rebase 뒤 전체 958건). 디버그에서 세 LOD 이음 시험이 765 s 걸린 원인(11.8만 삼각형 `mesh_lint`)은 독립 다양체 검사를 한 단계 이음 시험에만 두어 32 s로 줄였다.
- 경고 없는 빌드(`/W4 /WX`): 릴리스·디버그 모두 프로젝트 코드 경고 0.
- 라이선스: `THIRD_PARTY_LICENSES.md`에 EricLengyel/Transvoxel MIT 전문(출처 transvoxel.org), Terrain3D·godot_voxel 설계 참고(코드 미포함)를 넣었다. `python scripts/check_third_party_licenses.py` OK(CPM 27 + 추가 2, 고지 32).

## 6. 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
. .\scripts\vulkan_env.ps1
python -P docs/experiments/phase_e3/tools/e3_scenes.py          # out/scenes(하이트맵·레이어 32장·컨트롤 맵·장면 4개)
python -P docs/experiments/phase_e3/tools/e3_measure.py --rounds 3
# 끈 상태 비트 동일(기준 aa64146 릴리스 player와 그 커밋의 shaders/·sdk/를 둔 폴더, 경로 D 에셋 준비 뒤)
python -P docs/experiments/phase_e3/tools/bit_identity.py --base <base>\yunreal_player\yunreal_player.exe --base-cwd <base>
python scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam
python scripts/check_third_party_licenses.py
```

## 7. 남은 문제

1. 복셀 지면에는 레이어 재질·식생·SVT·발소리 재질이 없다(단색 또는 3축 투영 알베도 1장). 지금 쓰임새는 클립맵 위 덧씌움 볼륨이다.
2. 카메라가 빠르게 움직여 많은 청크가 한꺼번에 바뀌는 경우의 업로드 히치는 따로 재지 않았다. 첫 세트는 1프레임 6.2 ms(IMPOSSIBLE 3). 보이는 청크도 예산으로 나누려면 세트 교체 시점의 빈 청크 처리가 필요하다.
3. 콜라이더는 LOD0 청크(카메라 가까운 20청크)에만 있다. 그 밖의 복셀 표면은 레이캐스트·`snap_to_surface`가 맞지 않는다.
4. 편집은 저장되지 않는다(장면 파일에는 생성 매개변수만).
5. 컨트롤 맵 구멍 비트는 G-버퍼만 자르고 그림자·콜라이더는 자르지 않는다. 식생 배치·발소리는 여전히 `splatmaps`/`placement_masks`를 본다.
6. 복셀 메인 스레드 최댓값(IMPOSSIBLE 2): 병렬 부하에서 1프레임 0.5 ms 초과가 남는다.
