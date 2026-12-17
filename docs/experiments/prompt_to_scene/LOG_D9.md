# 경로 D 2.5단계 묶음1 (D9): GPU 베지어 풀 + 지면 색 상속 + 바람·인터랙션 RT

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D8.md`](LOG_D8.md)(14/14, MCP p50 11.20 ms). 비용 기록: [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md) 7절, 킬·보류한 접근: [`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md)("2.5단계 묶음1").

## 결론 (한 줄)

엔진에 GPU 풀 `GrassField`를 넣었다. 매 프레임 컴퓨트가 배치·컬링하고, 정점 셰이더가 3차 베지어 가닥을 만든다. 2단계 노이즈 Clumping, 지면 알베도·노멀 상속, 뿌리 AO, 월드 바람 물결, 탑다운 인터랙션 RT(밀림·복원)를 갖췄다. D8 장면의 고사리·관목 사이 맨땅을 가닥 약 9.5만 개로 채웠다.

- 풀 세 패스 합: **0.47~0.49 ms**(예산 +0.3~0.6 ms 충족)
- 1080p p50: **12.13 / 12.14 ms**(기준 ≤16.67, 권장 ≤14.5)
- 검증 오류 0, D8 회귀 FLIP 0, 실사도 14/14 유지, Debug 전체 시험 통과
- 같은 장면에 바람(`WindSettings`)을 켜면 기존 식생 정점 셰이더가 +0.45 ms를 더 쓴다. 그래서 프레임 전체 증가는 +0.95~0.97 ms다(아래 "프레임 시간"의 분해).
- Shell Texturing은 비교 후 킬했다.

## 목표와 가드레일 (요청 그대로)

| 가드레일 | 기준 | **D9** | 판정 |
| --- | --- | --- | --- |
| 묶음 예산 | +0.3~0.6 ms | 풀 3패스 합 **+0.486 / +0.468 ms**. 바람을 끄면 프레임 p50 +0.53 ms(아래 분해) | 충족 |
| 1080p 프레임 | p50 ≤16.67 ms(권장 ≤14.5) | **12.13 / 12.14 ms**(D8 같은 세션 11.16 / 11.19) | 충족(여유 4.5 ms) |
| 검증 오류 0 | | `validation_errors: 0`, 레이어 로드 확인(아래 (e)) | 충족 |
| 실사도 | 14/14 하락 금지 | **14/14** | 충족 |
| 기존 시험 | 통과 | Debug 전체 **766/766**, 경고 0(아래 "회귀 시험") | 충족 |
| 회귀 FLIP | 새 필드 없는 장면은 그대로 | 새 빌드로 찍은 D8과 기존 빌드(e8036eb) 캡처: **0 / 0 / 0**(평균, review_cam / 플레이어 / 호수) | 충족 |

(두 값은 플레이어 시점 / review_cam.)

## 진단: D8의 "잡초 듬성듬성"

| 증상 | 원인 | 이번 대응 |
| --- | --- | --- |
| 고사리·관목 사이로 검은 흙(진흙 레이어)이 그대로 보임(발밑·호숫가·오두막 앞) | `FoliageField`는 종마다 CPU 격자 산란 + 메시 인스턴스다. 짧은 풀을 m²당 수백 개 깔면 인스턴스 예산(`max_instances`)과 정점 비용이 감당되지 않는다. D8 식생은 이미 28.6만 인스턴스, `foliage_gbuffer` 4.3 ms다 | 메시 없는 GPU 풀: 칸마다 컴퓨트로 가닥을 만들고(카메라 반경 30 m), 가닥 하나를 정점 7~15개로 그린다 |
| 풀이 있어도 지면과 따로 노는 색 | 지형은 스플랫·매크로로 색이 변하는데 풀 메시는 종마다 같은 색 | 뿌리 자리의 지면색·노멀을 가닥에 담아 아래쪽을 지면색으로 섞음 |

## 엔진 변경

자세한 설명은 [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md) 4절 "GPU 풀"에 있다.

1. **`GrassField` 컴포넌트**(첫 `Terrain` 엔티티에 붙음): 밀도·반경·거리 솎기·키·폭·굽음, 색(뿌리·끝·변이·지면 섞기·뿌리 AO), 재질(러프니스·반투과), 덩어리·패치 노이즈, 스플랫 레이어별 밀도, 경사·높이 규칙, 바람 반응, 복원 시간, 상한, 시드. 스키마(`yun.scene.schema.json`), flecs 멤버(`world.cpp`), 장면 코덱·inspect 필터 `grassfield`, 스트리밍 셀 제외 목록에 반영했다.
2. **렌더 패스 3개**(`engine/render/pbr/src/grass_pass.cpp`, 셰이더 `shaders/pbr/grass_*.slang`)
   - `grass_interaction`: 256² RGBA16F 탑다운 RT 2장 핑퐁. 텍셀 0.125 m, 카메라를 따라 토로이달 주소다. 상호작용체가 바깥 방향 밀림을 쓰고, `exp(-dt / recover_time_s)`로 복원한다.
   - `grass_generate`: 8×8 컴퓨트. 월드 고정 지터 격자 → 거리 솎기 → 높이·경사·스플랫·패치 → 덩어리(Voronoi) → 절두체 컬링. 근경(`lod_distance_m` 안)·원경 두 목록에 쓴다. 이어서 `DrawIndexedIndirect` 인자를 쓴다.
   - `grass_gbuffer`: 근경 7마디 15정점, 원경 3마디 7정점의 불투명 가닥(알파 테스트 없음). 정점 셰이더가 3차 베지어를 평가하고 바람(물결 + 떨림)과 RT 밀림을 기울기 각도로 더한다. 곡선 길이를 키에 맞게 다시 맞춘다. 이전 프레임 바람으로 속도 버퍼도 쓴다.
3. **런타임**: 바람·상호작용체 계산을 식생과 공유하는 `update_wind_frame()`으로 뺐다(동작은 같음, D8 회귀 FLIP 0). `runtime_grass.cpp`가 `PbrGrassData`를 만든다.
4. **보고**: `render.profile_frame`에 `grass`(`near_blades`·`far_blades`·`dropped`·`grid_cells`, 3프레임 지연 판독)를 더했다.

## 장면 변경 (D8 → D9)

장면 [`forest_cabin_d9.yun.scene.json`](scene_d/forest_cabin_d9.yun.scene.json)은 [`scene_d/steps/scene_d9.json`](scene_d/steps/scene_d9.json)(MCP `scene.load` → `scene.patch` → `scene.save`)으로 D8에서 만들었다.

| 무엇 | D8 | D9 | 이유 |
| --- | --- | --- | --- |
| 지형 `GrassField` | 없음 | 밀도 220/m², 반경 30 m, 근경 10 m, 원경 남김 0.3, 키 0.15~0.45 m, 폭 2 cm, 굽음 0.5 | 고사리 사이 맨땅을 덮는 키. 폭 1.2 cm에서는 1080p 근경에서도 1픽셀 선이라 덮임이 모자랐다(튜닝 t1 → t2) |
| `GrassField` 색 | | 뿌리 (0.045, 0.085, 0.02), 끝 (0.2, 0.24, 0.07), 변이 0.4, 지면 섞기 0.25, 뿌리 AO 0.4 | 그늘진 숲 바닥의 어두운 풀 |
| `GrassField.layer_density` | | 진흙 1, 낙엽 1, 바위 0, 자갈 0.03 | 자갈길과 절벽은 비우고, 길 가장자리에 드문 잡초 |
| `GrassField` 규칙 | | `min_normal_y` 0.8, `min_altitude_m` −0.06(호수면 −0.12 위), 덩어리 0.5 m·0.6, 패치 8 m·덮임 0.8 | 물가까지, 급경사 제외 |
| 엔티티 `wind`(`WindSettings`) | 없음 | 방향 (0.8, 0.6), 세기 0.6, 돌풍 0.6, 난류 18 m, 흐름 3, 상호작용 반경 0.8 m·세기 1 | 풀 물결·밟힘. 식생도 같은 바람으로 흔들린다 |

튜닝은 고사리를 숨긴 풀 단독 시점과 내려본 시점에서 했다(임시 단계 파일, 커밋 안 함).

| 시도 | 밀도·폭 | 가닥 수 | 풀 3패스 합(검증 레이어 켠 1회) | 판단 |
| --- | --- | --- | --- | --- |
| 첫 값 | 56/m², 1.1 cm, `min_altitude_m` 0.15 | 1.8만 | 0.10 ms | 지면 높이가 0.06 m라 근경이 거의 비어 있었다 |
| t1 | 180/m², 1.2 cm | 7.4만 | 0.29 ms | 가닥이 1픽셀 선이라 아직 성기다 |
| **t2(채택)** | 220/m², 2 cm, 근경 10 m | 9.5만 | 0.41 ms | 맨땅이 덮인다. 자갈만 0.15 → 0.03으로 낮춤 |

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, D8과 번갈아 3회, 설정 [`../perf_budget/steps/bench_pathd_d9.json`](../perf_budget/steps/bench_pathd_d9.json), 배경 GPU 0%, 매 회 `validation_errors` 0):

| 앵글 | D8 회차별 p50 (ms) | D8 중앙값 | D9 회차별 p50 (ms) | **D9 중앙값** | GPU D8 → D9 |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 11.07 / 11.16 / 11.22 | 11.16 | 12.13 / 12.28 / 12.11 | **12.13** | 10.00 → 11.12 |
| review_cam | 11.19 / 11.35 / 11.19 | 11.19 | 12.12 / 12.23 / 12.14 | **12.14** | 10.11 → 11.04 |

패스별(3회 중앙값, ms, 플레이어 / review_cam):

| 패스 | D8 | D9 | 증가 |
| --- | --- | --- | --- |
| `grass_interaction` | 0 | 0.007 / 0.007 | +0.007 |
| `grass_generate` | 0 | 0.152 / 0.152 | +0.152 |
| `grass_gbuffer` | 0 | 0.327 / 0.310 | +0.327 / +0.310 |
| **풀 합** | | | **+0.486 / +0.468** |
| `foliage_gbuffer`(바람 켬) | 4.266 / 4.308 | 4.751 / 4.762 | +0.485 / +0.454 |
| `pbr_deferred_lighting`·`pbr_gtao`·`PostFx_TAA` | | | 각 ±0.01 |

**분해**([`../perf_budget/steps/bench_d9_split.json`](../perf_budget/steps/bench_d9_split.json), review_cam, D9 장면에서 바람·풀을 각각 끔, 번갈아 2회, p50 중앙값):

| 변형 | p50 | GPU | `foliage_gbuffer` | 풀 합 |
| --- | --- | --- | --- | --- |
| 바람·풀 모두 끔(= D8) | 11.20 | 10.11 | 4.333 | 0 |
| 풀만 켬(바람 끔) | 11.73 | 10.74 | 4.360 | 0.482 |
| 바람만 켬(풀 끔) | 11.79 | 10.71 | 4.864 | 0 |
| 둘 다 켬(D9) | 12.17 | 10.90 | 4.735 | 0.466 |

- 이 묶음(풀)의 몫은 p50 +0.53 ms, 패스 합 +0.47~0.49 ms다.
- 바람의 몫(+0.45~0.5 ms)은 `foliage_gbuffer`다. 기존 식생 정점 셰이더(`foliage_wind.slang`)는 바람 세기가 0이면 바로 돌아가지만, 0보다 크면 정점마다 돌풍 노이즈와 줄기·가지·잎 흔들림을 현재·이전 프레임 두 번 평가한다. D1~D8 장면에는 `WindSettings`가 없어 이 비용을 낸 적이 없다.
- 풀은 바람이 있어도 비용이 같다(`grass_gbuffer` 0.308 vs 0.324 ms).
- D9는 풀만 흔들리고 나무·고사리가 멈춘 장면이 부자연스러워 바람을 켠 채로 두었다. 바람을 빼면 프레임 증가는 +0.53 ms로 묶음 예산 안이다(오너 판단 대상, "남은 문제" 1).

## 화질 (FLIP)

- 캡처 조건은 D8과 같다. 바람을 끄고(`WindSettings.enabled false`), 시점마다 새 플레이어를 띄워 48프레임째를 찍었다. 플레이어는 `CharacterController` 상호작용체라 발밑 반경 0.8 m의 풀이 눌려 있다.
- **회귀**: 새 빌드로 찍은 D8과 기존 빌드(e8036eb, 임시 작업 트리 빌드) 캡처의 FLIP 평균은 review_cam·플레이어·호수 모두 0이다(최대 0 / 0.0045 / 0.0081, SSIM 1). 풀이 없는 장면은 바뀌지 않는다. 바람 계산 이동도 결과를 바꾸지 않았다.
- **D9 vs D8**(의도한 변화): review_cam 0.040, 플레이어 0.043, 호수 0.039, 오두막 0.034. 발밑(25° 내려봄) 0.121. 바뀐 곳은 화면 아래쪽 지면뿐이다.

## (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

비교 이미지(왼쪽 D8, 오른쪽 D9, 바람 끔):

- review_cam: [`d9_review_cam_compare.jpg`](shots/d9_review_cam_compare.jpg)
- 플레이어 시점: [`d9_player_compare.jpg`](shots/d9_player_compare.jpg)
- 호수: [`d9_lake_compare.jpg`](shots/d9_lake_compare.jpg)
- 오두막: [`d9_cabin_compare.jpg`](shots/d9_cabin_compare.jpg)
- 발밑(내려봄, 새 시점): [`d9_ground_compare.jpg`](shots/d9_ground_compare.jpg), 원본 [`d9_ground_1080p.jpg`](shots/d9_ground_1080p.jpg)
- 항목 시트(시안 | D8 | D9): [`d9_item3.jpg`](shots/d9_item3.jpg), [`d9_item6.jpg`](shots/d9_item6.jpg)
- D9 리뷰 앵글 원본: [`d9_final_close_1080p.jpg`](shots/d9_final_close_1080p.jpg)

| 항목 | D8 | **D9** | D9 근거 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | 같다 |
| 2. 재질 디테일 | 2 | 2 | 같다 |
| 3. 식생 | 2 | 2 | 고사리·관목 사이 검은 흙이 덩어리진 풀로 덮인다(플레이어·호수·오두막 시점 아래쪽). 시안의 풀 덮인 숲 바닥에 가까워졌다. 점수는 이미 2 |
| 4. 조명 | 2 | 2 | 같다. 풀은 나무·관목 그림자를 받는다 |
| 5. 대기 | 2 | 2 | 같다 |
| 6. 접지 | 2 | 2 | 고사리 밑동이 맨땅 위에 놓인 느낌이 줄었다. 풀 아래쪽이 지면색·노멀로 섞여 경계선이 없다 |
| 7. 무결함 | 2 | 2 | 자갈길·절벽에는 풀이 거의 서지 않는다(자갈 0.03, 바위 레이어 0). 1080p 캡처에서 가닥 끝 계단은 보이지 않는다. 시간 깜박임은 정지 캡처로는 확인하지 못했다 |
| **합계** | **14** | **14** | |

**"사진으로 착각할 만한가": 아니오.** 내려본 시점에서 가닥이 고르게 곧고 색 변화가 적다. 마른 잎·꽃·씨앗 머리가 없는 한 종류의 풀이라 실제 숲 바닥보다 단조롭다. 헌장 (d)는 여전히 미충족으로 적는다.

## 기준 충족 여부 (D8 → D9)

| 기준 | D8 | **D9** | D9 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건 |
| (b) 걸어 다님 | 충족(변경 없음) | **충족(변경 없음)** | 이동·충돌·지형은 그대로다. 풀은 충돌이 없는 시각 요소라 창 모드 WASD는 다시 돌리지 않았다. 밟힘은 GPU 시험(아래)과 플레이어 시점 캡처로 확인 |
| (c) 60 FPS 초과 | 충족(11.20 ms) | **충족(MCP p50 12.13 ms, 약 82 FPS)** | 위 "프레임 시간" |
| (d) 사실감 | 14/14 | **14/14, 사진 착각 아니오** | 위 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 D9 헤드리스 1080p 240 + 30프레임. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스), VUID 0줄, `validation_errors: 0`. 같은 실행의 `grass`: 근경 1.7~1.8만, 원경 7.8만, `dropped` 0 |

## 회귀 시험

- `tests/unit/pbr/test_pbr_grass.cpp`(새 파일)
  - CPU 거울: 격자 간격·크기·상한, 거리 솎기·키 페이드, 월드 고정 지터.
  - 덩어리·패치 노이즈: 결정적이고, 덮임 0.5면 빈 땅과 꽉 찬 패치가 모두 있다.
  - 베지어 가닥: 밀림 0~(3, 3), 굽음 0~1에서 길이 ±12%, 끝이 땅 위. 강한 밀림은 끝을 눕힌다.
  - 인터랙션 텍셀: 바깥 방향 밀림, 지수 복원, 토로이달 주소.
  - GPU(평지 128 m 지형):
    - 숨기면 지형만 그린 프레임과 비트 동일하다.
    - 근경 덮임이 있고, 두 번 그리면 같다.
    - 가닥 노멀이 서 있다.
    - 빨간 매크로 지면 위 풀이 파란 지면 위 풀보다 R−B가 20 이상 크다(지면 색 상속).
    - 탑다운 인터랙션: 누르면 덮임이 늘고, dt 0이면 그대로이며, 긴 dt 뒤 복원된다.
    - 통계 판독, 검증 오류 0.
- `tests/unit/core_ecs/test_foliage_component.cpp`: `GrassField` 장면 코덱 왕복, inspect 필터, flecs 스키마, `yun.scene.schema.json`이 모든 필드를 나열하는지.
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **766/766 통과**(D8 760 + 새 시험 6), 엔진 코드 경고 0(`/W4 /WX`). 새 작업 트리라 `sdk/ts`에서 `npm ci`를 먼저 돌렸다.

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 에셋 준비는 LOG_D4 "파이프라인"과 docs/experiments/cheap_fake_rendering/tools/prepare_path_d.ps1
. .\scripts\vulkan_env.ps1
$D = "docs/experiments/prompt_to_scene/scene_d"
# D8 장면 생성(LOG_D8 재현) 뒤 D9 장면 생성(MCP 단계: D8 로드 → scene.patch → 저장)
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_d9.json" --scene "$D/forest_cabin_d8.yun.scene.json" --log "$D/out/scene_d9_stderr.log"
# MCP 측정(D8과 번갈아 3회), 바람·풀 분해(2회)
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_pathd_d9.json --runs 3
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_d9_split.json --runs 2
# FLIP(캡처 폴더 docs/experiments/perf_budget/out/cap9 에 d8_/d9_/base_d8_ 시점별 lit.png)
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/perf_budget/steps/cmp_d9.json --scene "$D/forest_cabin_d8.yun.scene.json"
# 문서 이미지
python -P "$D/tools/make_shots_d9.py" docs/experiments/perf_budget/out/cap9
```

## 사람이 손댄 지점

- **0건**. 진단, 기능 설계·구현·시험, 장면 패치, 측정, 채점을 모두 에이전트가 했다.
- (d) 채점, 바람 비용을 묶음 밖으로 본 해석은 에이전트 판단이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. D9 장면은 MCP `scene.patch`로 만들었고, 풀은 에셋 없이 엔진이 만든다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 튜닝·비교 캡처 | 임시 스크립트(시점·패치별 MCP 단계 JSON 생성 → `mcp_run.py`, 커밋하지 않음) | 패치 변형을 여러 시점에서 찍는 엔진 편집 도구가 없음. 장면 데이터는 만들지 않음 | 측정 |
| 회귀 기준 빌드 | 임시 git 작업 트리(e8036eb) 릴리스 빌드, 공용 ccache | 기존 빌드로 같은 장면을 찍기 위함. 측정 후 삭제 | 측정 |
| 측정 | `cheap_fake_rendering/tools/mcp_bench.py`(기존) | 측정 전용 | 측정 |
| 문서용 이미지 | [`scene_d/tools/make_shots_d9.py`](scene_d/tools/make_shots_d9.py)(PIL, 캡처 나란히 붙이기·자르기) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |

## 남은 문제

1. **바람의 식생 비용 +0.45 ms.** D9가 처음으로 `WindSettings`를 켜서 기존 식생 정점 셰이더 바람이 `foliage_gbuffer`에 +0.45~0.5 ms를 더했다. 풀 묶음(+0.47 ms)과 합치면 프레임 +0.95 ms다. 후보:
   - 식생 바람을 원거리 LOD·임포스터에서 끄기.
   - 이전 프레임 바람 평가를 상수 버퍼 차분으로 대체.
   - 오너가 묶음 예산에 바람까지 넣어 본다면 D9에서 바람을 끄는 선택(+0.53 ms).
2. **풀이 그림자를 드리우지 않는다**(받기만 함). 뿌리 AO와 GTAO가 대신한다. [`IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md) "풀 가닥의 그림자 드리우기".
3. **단조로운 풀.** 한 종류의 곧은 가닥이다. 마른 잎·꽃·이삭 같은 변이와 가닥 휘어짐 편차를 늘리면 내려본 시점이 덜 인공적이다.
4. **Hi-Z 가림 컬링 없음.** 고사리 뒤에 가려진 가닥도 그린다. 절두체 컬링만 한다. `grass_gbuffer` 0.31 ms 중 가려진 몫은 측정하지 않았다.
5. **"사진 착각" 미충족**(D8부터 같은 항목: 안개 가닥 모양, 오두막 형태).
