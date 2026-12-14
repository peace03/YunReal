# 경로 D 재시험 로그 (D4): 대안 ② CC0 스캔 에셋 보강

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D3.md`](LOG_D3.md)(12/14). 장면 데이터·도구: [`scene_d/`](scene_d/). 에셋 고지: [`scene_d/ASSETS.md`](scene_d/ASSETS.md).

## 결론 (한 줄)

D3의 에셋 쪽 감점을 겨냥했다: CSG 상자 오두막, 관목 아틀라스의 흰 점, 나무 없는 원경 산 사면, 부족한 침엽수·활엽 관목. Poly Haven CC0 에셋 16종(모델 12, 텍스처 4)을 엔진 `yunreal_cli asset import`로만 가져왔고, 원경 산 나무는 `terrain.generate`의 식생 배치 마스크로 임포스터 산포와 엮었다. 엔진 소스 변경은 0건이다.
같은 시안·같은 앵글·같은 체크리스트로 재채점한 결과 사실감은 **13/14**(D3 12/14에서 +1: 무결함 1 → 2)다. "사진으로 착각할 만한가"는 여전히 **아니오**라 헌장 (d)는 미충족이다. 남은 감점은 대기 1점(물안개·연기 기둥, 후속 ③)이고, 사진 착각을 막는 나머지는 오두막 지붕 윗면의 흰 반사, 밝게 뜬 바닥, 원경 76° 넘는 절벽의 매끈한 면이다.
(a)(b)(c)(e)는 충족이다. 1080p 프레임은 중앙값 16.22 ms(62 FPS)다. 같은 세션 D3는 15.45 ms였다.

## D3에서 바꾼 것 (장면 [`forest_cabin_d4.yun.scene.json`](scene_d/forest_cabin_d4.yun.scene.json))

### 1. 오두막: CC0 스캔 재질 + 디테일 레시피

공개 CC0 원천에서 오두막·통나무집 통짜 모델을 찾지 못했다. Poly Haven 모델 522종의 이름에 cabin·hut·shed·house·barn에 해당하는 건물은 없었고(가구 `cabinet`류뿐), ambientCG 3D 검색 "cabin"·"hut"는 0건이었다. 그래서 형태는 엔진 `mesh.generate` 레시피로 다시 만들고, 겉면은 CC0 스캔 텍스처로 바꿨다.

- 레시피 3개를 새로 만들었다([`recipes/cabin_*_d4.recipe.json`](scene_d/recipes/)). 벽·박공은 D의 `cabin_wood` 그대로다.
  - `cabin_trim_d4`(12부품): 처마 판(fascia), 박공 판(barge), 모서리 판 4개, 창틀·창살·창턱(창 2개), 문틀·문, 바닥 테두리 판, 데크 판자 8장·장선·기둥, 계단 2단과 옆판
  - `cabin_misc_d4`: 유리, 돌 기초 6개, 연통(밑 칼라·빗물 갓), 문손잡이
  - `cabin_roof_d4`: 지붕 판 두께 6 cm
- 재질(`material.write`):
  - 벽: `planks_brown_10`(겹판 그림자 줄), 색조 `[0.32, 0.27, 0.27]`로 노을빛 아래 주황 포화를 눌렀다
  - 지붕: `box_profile_metal_sheet`(골강판), 색조 `[0.22, 0.3, 0.33]`로 빨강을 회갈색으로, 금속성 0.3, 거칠기 ×1.6
  - 테두리·문·데크: `old_planks_02`
  - 길: 자갈 기본색 0.34 → 0.22(시안의 어두운 자갈길)
- 데크 위에 CC0 소품 2개(`wooden_crate_01`, `wooden_bucket_01`)를 놓았다.
- 결과 비교: [`shots/d4_cabin_detail.jpg`](shots/d4_cabin_detail.jpg)(D3 | D4), [`shots/d4_final_cabin_1080p.jpg`](shots/d4_final_cabin_1080p.jpg)

### 2. 식생: CC0 스캔 침엽수·활엽 관목, 흰 점 제거

- **흰 점의 원인**: `shrub_01` 아틀라스 오른쪽 위에 흰 꽃송이 두 조각이 있다. 관목 종과, 그 아틀라스를 `uv_transform`으로 빌려 쓴 오리나무 잎(`alder_leaf_scan`)이 모두 꽃 조각을 찍었다.
  - 관목 종 `shrub_01` → `shrub_02`(가는 피침형 잎, 꽃 없음)
  - 쐐기풀 소형 → `shrub_03`(낮은 하트형 잎 관목)
  - 오리나무 잎 → `shrub_03` 아틀라스(꽃 없는 왼쪽 68 %×90 % 영역, `alder_leaf_d4`)
- **침엽수**:
  - `pine_tree_01`(1,720만 삼각형): 노드 b만 카드 20,000장 LOD0(41만), 4,000장 + 단순화 0.1 LOD1(7.5만)으로 가져와 근경 B 가문비 카드 나무를 대체했다
  - `fir_sapling_medium`: 카드 16,000장 LOD0, 3,500장 LOD1. 숲 하층의 어린 전나무(밀도 0.008/m², 그림자 끔)
- **바닥**:
  - `tree_stump_02`, `dead_tree_trunk_02`, `rock_moss_set_02`(2종), `dry_branches_medium_01`, `root_cluster_01`(단순화 0.3)
  - 그 둘레 `moss_01` 6자리
  - 지형 빈터 층 `forrest_ground_01` → `forest_leaves_04`(바늘잎·낙엽)
- 가져오기는 [`tools/import_assets_d4.ps1`](scene_d/tools/import_assets_d4.ps1) 하나(16건, 약 2분)다. 옵션은 D와 같은 엔진 옵션만 썼다: `--node`, `--card-count`, `--simplify`, `--exclude-material`, `--auto-alpha-maps`, `--vertex-colors`.

### 3. 원경 산 사면 나무: 임포스터 산포 × 지형 스플랫 규칙

식생 배치 마스크를 `terrain.generate`로 만들었다([`steps/terrain_d4_place.json`](scene_d/steps/terrain_d4_place.json)). 높이 연산은 D3 레시피와 같고(결정적이라 같은 높이장), 규칙만 식생용으로 바꿔 `terrain/d4_place.png` 한 장을 `FoliageField.placement_masks`에 넣었다. 렌더 스플랫·매크로 색은 D3 그대로다.

| 채널 | 규칙 | 쓰는 종 |
| --- | --- | --- |
| 0 근경 숲 | D3 숲 규칙(경사 55° 이하, 빈터·길 다각형 밖) ∧ 중심 205 m 안 | 근경 나무 5종 + 어린 전나무 |
| 1 근경 하층 | 중심 205 m 안 전부 | 고사리·쐐기풀·관목 7종 |
| 2 원경 숲 | 중심 215 m 밖 ∧ 높이 1~840 m ∧ 경사 78° 이하 ∧ 노이즈(80 m) | 원경 솔송·가문비(B 카드, 임포스터) |
| 3 나머지 | 가중 0.25(가장자리 정규화용) | — |

- `FoliageField.area`를 지형 전체(4 km 사방)로 넓혔다. 근경 종은 문턱 0.35로 채널 0·1을, 원경 종은 0.5로 채널 2를 읽는다.
- 원경 종 2개(솔송 0.009/m², 가문비 0.007/m²)의 설정은 다음과 같다: 크기 1.0~1.9, LOD1 40 m, 임포스터 90 m, 컬링 4 km, 그림자 끔, `min_normal_y` 0.2. 원경 나무는 모두 215 m 밖이라 사실상 임포스터로만 그려진다.
- 결과: 시안 방향 봉우리가 매끈한 회색 원뿔에서 숲 덮인 짙은 초록 산이 됐고, 능선에 나무 실루엣이 선다. 비교: [`shots/d4_far_forest.jpg`](shots/d4_far_forest.jpg)(호숫가, D3 | D4), [`shots/d4_item7.jpg`](shots/d4_item7.jpg)
- 엔진 수정 없이 됐다. 다만 지형 전체 산포가 근경 밀도를 깎는 함정이 있었다(아래 "막힌 곳" 1).

## 기준 충족 여부 (D3 → D4)

| 기준 | D3 | **D4** | D4 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건. 시작 06:17 → 06:25 받기(1.13 GB, md5 확인) → 06:30 엔진 가져오기 16건 → 06:31~07:00 반복 it01~it05와 성능 조정 → 07:00~07:50 디버그 전체 시험 → 07:50~07:55 최종 측정 |
| (b) 걸어 다님 | 충족(창 모드 WASD) | **충족(창 모드 WASD)** | 아래 "(b) 창 모드 WASD" |
| (c) 60 FPS 초과 | 충족(15.30 ms) | **충족(중앙값 16.22 ms, 62 FPS)** | 1080p, 릴리스, `--no-validation`, 60/960프레임 벽시계 차 ÷ 900(`scene_d/tools/bench.ps1`). D3·D4를 번갈아 3회씩. 측정 전 배경 GPU 부하 0 %(`nvidia-smi`, 398 MiB, 다른 GPU 프로세스는 입력 장치 에이전트 하나). D3: 15.17 / 15.45 / 15.46 ms(중앙값 15.45). D4: 16.20 / 16.30 / 16.22 ms(중앙값 16.22, GPU 평균 15.37~15.45 ms). 로딩은 60프레임 벽시계 기준 19.1 → 25.7 s(+6.6 s) |
| (d) 사실감 | 12/14 | **13/14, 사진 착각 아니오** | 아래 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 헤드리스 240프레임을 돌렸다. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 1줄, Validation/VUID 0줄, 플레이어 보고 `validation_errors: 0`, `validation_layer_active: true`(GPU 평균 14.78 ms). 창 모드 WASD 실행도 Validation/VUID 0줄 |

### (c) 성능 조정 기록

| 단계 | 1080p 프레임(중앙값) | GPU(MCP 프로파일, 플레이어 시점) | 조치 |
| --- | --- | --- | --- |
| it04 그대로 | **17.72 ms(기준 초과)**, 같은 세션 D3 15.35 ms | 16.82 ms. 식생 G-Buffer 5.61, 식생 그림자 4단 6.84 ms(D3: 4.9 / 5.2) | — |
| 조정 1 | — | 15.44 ms | 어린 전나무 그림자 끔·밀도 0.012 → 0.008·LOD1 10 m, 소나무 LOD1 14 → 8 m, 원경 밀도 0.012/0.010 → 0.009/0.007 |
| 조정 2 | 16.29 ms(같은 세션 D3 15.51 ms) | 14.63 ms | 소나무 다시 가져오기: LOD0 카드 42,000 → 20,000(78만 → 41만 삼각형), LOD1 7,500 → 4,000(13만 → 7.5만) |
| 최종(it05: 원경 78°·840 m, `max_instances` 100만) | **16.22 ms**(같은 세션 D3 15.45 ms) | 14.0 ms(검증 켬) | 근경 하층 밀도 복원(막힌 곳 1) |

### (b) 창 모드 WASD

[`scene_d/tools/window_walk_test.ps1`](scene_d/tools/window_walk_test.ps1) `-Scene walktest_window_d4.yun.scene.json -OutName window_walk_d4 -MinWaitSec 28`로 확인했다. 조건은 D3와 같다: 창 모드 1280×720, 검증 레이어 켬, `--bg-input`, 사용자 입력 장치 미사용.
- `-MinWaitSec`을 새로 뺐다. 지형 전체 산포로 로딩이 약 6초 길어져, 키를 보내기 전 최소 대기를 늘리기 위해서다.
- 6컷: [`shots/d4_window_wasd.jpg`](shots/d4_window_wasd.jpg).

| 키 | 위치 x, z(m) | 바닥 |
| --- | --- | --- |
| 시작 | (−1.00, −1.90) | — |
| W | → (5.61, −1.32) | `grounded=true` |
| D | → (5.32, 2.04) | `grounded=true` |
| S | → (1.92, 1.74) | `grounded=true` |
| A | → (2.22, −1.66) | `grounded=true` |
| E(회전) 후 W | → (1.44, 3.86) | `grounded=true` |

- 눈높이 y는 1.60 m로 일정하다.
- 로그: Validation/VUID 0줄, 경고는 지형 디테일 밀도 1줄(D3와 같음). Esc로 정상 종료(강제 종료 없음).

### (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

항목마다 시안 | D3 | D4를 같은 앵글(`review_cam`, 시안 구도)로 잘라 나란히 놓은 시트 1장씩.

| 항목 | D3 | **D4** | 캡처 | D4 근거 (1~2줄) | D3 대비 기여 |
| --- | --- | --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | [`d4_item1.jpg`](shots/d4_item1.jpg) | 배치는 D3와 같다. 오두막 실루엣에 처마·박공 판과 데크가 생겼고, 봉우리 능선에 나무 톱니 실루엣이 선다(시안의 숲 덮인 봉우리) | 오두막 레시피, 원경 임포스터 산포(점수 유지) |
| 2. 재질 디테일 | 2 | 2 | [`d4_item2.jpg`](shots/d4_item2.jpg) | 겹판 그림자 줄, 처마 밑 골강판 골, 판재 테두리·문 판자가 읽힌다. 지붕 윗면은 비스듬한 하늘 반사로 희게 뜬다 | CC0 텍스처 3종(점수 유지) |
| 3. 식생 | 2 | 2 | [`d4_item3.jpg`](shots/d4_item3.jpg) | 하층 밀도는 D3 수준을 유지했다. 꽃 없는 관목 2종, 하트형 오리나무 잎, 어린 전나무가 더해져 종 구성이 시안(활엽 덤불 + 어린 침엽수)에 가까워졌다 | shrub_02/03, fir_sapling_medium, pine_tree_01(점수 유지) |
| 4. 조명 | 2 | 2 | [`d4_item4.jpg`](shots/d4_item4.jpg) | D3와 같은 동적 하늘·시각. 숲 덮인 봉우리가 하늘 그라데이션 앞에서 더 어둡게 서서 대비가 시안에 가까워졌다 | — |
| 5. 대기 | 1 | 1 | [`d4_item5.jpg`](shots/d4_item5.jpg) | 숲 덮인 산에 공기 원근이 걸려 시안의 푸른 회색 층이 생겼다. 그러나 물안개·연기 기둥이 없다(후속 ③) | — |
| 6. 접지 | 2 | 2 | [`d4_item6.jpg`](shots/d4_item6.jpg) | 오두막이 돌 기초·데크·계단으로 땅에 놓이고, 데크 위 상자·양동이, 통나무·그루터기 둘레 이끼·뿌리가 바닥에 붙어 있다 | 오두막 기초·데크, CC0 바닥 소품(점수 유지) |
| 7. 무결함 | 1 | **2** | [`d4_item7.jpg`](shots/d4_item7.jpg) | D3 감점 다섯 가지 중 넷을 고쳤다. 원경 산의 매끈한 면·세로 침식 줄은 시안 앵글에서 숲으로 덮였고, 산에 나무 실루엣이 생겼다. 관목 흰 점은 없어졌고, 오두막은 창틀·처마·데크가 있는 형태가 됐다. 위에서 본 카드 수관의 솔 같은 모양은 남았지만 전경 시점에서만 보이고 시안 앵글에는 없다([`d4_final_overview_1080p.jpg`](shots/d4_final_overview_1080p.jpg)) | 원경 임포스터 산포(+), 꽃 없는 관목(+), 오두막 레시피 |
| **합계** | **12** | **13** | | 점수 +1. "사진으로 착각할 만한가" **아니오**: 물안개·연기 없음, 지붕 윗면의 흰 반사, 밝게 뜬 자갈·빈터 바닥, 노을빛에 주황으로 기운 벽 → (d) **미충족** | |

### (d) 정량 지표 (`scene_c/tools/compare_metrics.py`, 수정 없이 측정에만 사용)

| 이미지 | flat_frac | hf_energy | grad_kl ↓ | color_emd ↓ | lum_emd ↓ |
| --- | --- | --- | --- | --- | --- |
| 시안 | 0.035 | 0.521 | 0 | 0 | 0 |
| D3 근경(`d3_final_close_1080p.jpg`) | 0.018 | 0.126 | 0.356 | **0.038** | **0.136** |
| **D4 근경** | 0.015 | **0.131** | **0.336** | 0.040 | 0.155 |
| D3 플레이어 시점 | 0.015 | 0.125 | 0.357 | **0.037** | **0.142** |
| **D4 플레이어 시점** | 0.011 | **0.130** | **0.335** | 0.041 | 0.158 |

- 기울기 분포 거리는 −6 %, 세부 에너지는 +4 %로 시안 쪽으로 움직였다(스캔 수관, 숲 덮인 산의 잔 무늬).
- 색 분포 거리는 +6~11 %, 밝기 분포 거리는 +11~14 % 나빠졌다. 근경 시점에서 밝게 뜬 자갈·빈터 바닥(막힌 곳 4)과 숲으로 어두워진 산이 시안보다 대비를 넓힌 탓으로 본다.
- 이 지표들은 대리값일 뿐이라 체크리스트 점수와 함께 읽는다.

## 스크린샷

- 항목별 비교 7장: [`shots/d4_item1.jpg`](shots/d4_item1.jpg) ~ [`shots/d4_item7.jpg`](shots/d4_item7.jpg)
- 추가 비교: 원경 산 사면 나무 [`shots/d4_far_forest.jpg`](shots/d4_far_forest.jpg), 오두막 디테일 [`shots/d4_cabin_detail.jpg`](shots/d4_cabin_detail.jpg)
- 최종(1920×1080):
  - 시안 구도 [`d4_final_close_1080p.jpg`](shots/d4_final_close_1080p.jpg)
  - 플레이어 시작 [`d4_final_player_1080p.jpg`](shots/d4_final_player_1080p.jpg)
  - 호숫가 [`d4_final_lake_1080p.jpg`](shots/d4_final_lake_1080p.jpg)
  - 전경 [`d4_final_overview_1080p.jpg`](shots/d4_final_overview_1080p.jpg)
  - 숲 안 [`d4_final_forest_1080p.jpg`](shots/d4_final_forest_1080p.jpg)
  - 오두막 [`d4_final_cabin_1080p.jpg`](shots/d4_final_cabin_1080p.jpg)
- 창 모드 WASD 6컷: [`shots/d4_window_wasd.jpg`](shots/d4_window_wasd.jpg)

## 에이전트 루프

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| it01 | 오두막에 처마 판·창틀이 생겼다. 그러나 벽이 주황으로 포화됐고 지붕 윗면이 희다. 원경 나무가 능선에만 서고 가파른 사면은 비었다(경사 42° 제한). 오두막 시점 카메라가 나무 속에 있다 | 원경 규칙 경사 55°·`min_normal_y` 0.5, 길 자갈 어둡게, 근경 가문비 → 스캔 소나무, 오두막 시점 이동 |
| it02 | 사면 아래쪽에 숲 띠가 생겼다. 벽이 아직 주황이고, 지붕 처마 밑이 빨갛다(골강판 원색) | 시안 벽 평균색(밝은 면 `(130,113,91)`)에 맞춰 벽 색조를 무채색 쪽으로. 원경 규칙 65°, `min_normal_y` 0.4. 빈터 층 → `forest_leaves_04` |
| it03 | 산 사면에 나무가 흩어져 "숲 덮인 산"이 읽히기 시작했다. 봉우리 윗부분(640 m 위)은 아직 맨 바위 | 원경 밀도 ×2, 상한 높이 780 m, 지붕 색조로 빨강 상쇄 |
| it04 | 호숫가 시점의 산이 숲으로 덮였다. 1080p 17.72 ms로 성능 기준 초과 | 위 "(c) 성능 조정 기록" 조정 1·2 |
| it05(최종) | 시안 앵글 봉우리 윗면에 매끈한 세로 줄이 남았다. 근경 하층이 D3보다 성기다(격자 예산, 막힌 곳 1) | 원경 규칙 78°·840 m·`min_normal_y` 0.2, `max_instances` 60만 → 100만 |

지형 마스크 생성은 회당 25~30초, MCP 캡처 세션은 회당 40~70초 GPU를 썼다.

## 사람이 손댄 지점

- **0건**. 에셋 선택·받기·가공 옵션, 레시피·재질·마스크 규칙, 반복 판단, 성능 조정, 측정을 모두 에이전트가 했다.
- (d) 채점은 에이전트 자기 채점이다. 특히 7번(1 → 2)은 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. 스캔 가공은 전부 `yunreal_cli asset import`, 오두막 형태는 `mesh.generate`, 재질은 `material.write`, 배치 마스크는 `terrain.generate`로 했다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 에셋 받기·md5 확인 | `curl.exe`, `Get-FileHash`(`tools/fetch_assets.ps1 -List assets_d4.urls.txt`) | 엔진에 내려받기 기능 없음 | 전송 |
| Poly Haven 메타데이터 조회, 받기 목록 작성 | `curl` + `node -e`(공개 API JSON에서 URL·md5 뽑기) | 엔진에 웹 조회 없음 | 조회 |
| 레시피 3개, `build_d4`·`terrain_d4_place` 단계, D4 장면 작성 | 에이전트의 `node` 편집 스크립트(D3 장면 복사 후 값 바꾸기, 파일은 저장소에 남기지 않음) | 장면·레시피 JSON을 쓰는 엔진 편집 도구가 없음(`scene.patch`는 열린 세션만) | 편집 |
| 시안 색 재기, 바닥 확대 보기 | 에이전트의 짧은 Python 읽기(PIL 평균색·자르기) | 엔진에 이미지 조회 도구 없음 | 조회 |
| 문서용 이미지 | `scene_d/tools/make_shots_d4.py`(PIL) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 정량 지표 | `scene_c/tools/compare_metrics.py`(기존, 수정 없음) | 측정 전용 | 측정 |
| B 카드 나무 재생성 | `scene_b/tools/veg_gen.py`(기존, 수정 없음) | D와 같음 | 생성(기존 산출물 재현) |

## 막힌 곳과 남은 문제 (엔진 한계 / 에셋 한계)

1. **지형 전체 산포가 근경 하층 밀도를 몰래 깎음 (엔진 한계, 파라미터로 피함)**
   - 원인: `FoliageField`는 렌더되는 지형당 하나이고 산포 사각형(`area_min/max`)도 하나다. 원경 산에 나무를 두려면 필드 전체를 지형 전체로 넓혀야 한다.
   - 그러면 `foliage_scatter.cpp`의 격자 예산(`밀도 × 면적 > 4 × max_instances`면 격자를 성기게)에 걸린다. 고사리(0.22/m² × 16.8 km² = 370만 칸 > 240만)부터 모든 고밀도 종의 근경 밀도가 약 35 % 줄었다. 경고는 없다.
   - 마스크가 그 종을 205 m 안으로만 허용해도 후보 칸 수는 지형 전체 기준이다. it01~it04 화면의 하층이 D3보다 성긴 원인이었다.
   - 조치: `max_instances`를 100만으로 올려 예산(400만 칸) 안에 넣었다. 실제 인스턴스 수는 그보다 훨씬 적다. 비용은 로딩 +약 6초(벽시계 60프레임 19.3 → 25.3 s)다.
   - 엔진 개선 후보: 종별 산포 영역(`FoliageSpecies.area_min/max`), 마스크가 0인 칸을 예산에서 빼기, 또는 예산 초과 경고.
2. **오두막 통짜 CC0 스캔 없음 (에셋 한계)**
   - Poly Haven·ambientCG에 오두막·통나무집 모델이 없다. 형태는 레시피(상자·원기둥 불리언)라 판재 두께·처마 서까래·지붕 끝 접힘 같은 실물의 불규칙성이 없다.
   - 사진 착각을 막는 큰 이유 중 하나다. 후보: 사진측량 생성 모델(경로 B 생성) 또는 CC-BY 모델(라이선스 정책 변경 필요).
3. **지붕 윗면의 흰 반사 (렌더 + 에셋)**
   - 낮은 시선에서 골강판 윗면이 프레넬로 하늘을 비춰 희게 뜬다. 거칠기 ×1.6·금속성 0.3으로 줄였지만 남았다.
   - 시안 지붕도 하늘을 비추지만 회색이다. 후보: 시선 각도별 반사 차폐(지붕 위 나무 그늘 반사, 특수 반사 AO)가 ③ 창 재질과 함께 검토할 항목이다.
4. **밝게 뜬 바닥 (에셋·노출)**
   - 자갈길과 빈터 바닥이 노출 2.5에서 흰 반점처럼 뜬다(`d4_final_forest_1080p.jpg`). 지형 층에는 색조 배율이 없어 매크로 색조로만 누른다.
   - 시안 바닥은 어둡다. 후보: 지형 층별 기본색 배율(작은 엔진 기능).
5. **원경 76° 넘는 절벽 (엔진 한계, D3 막힌 곳 1의 나머지)**: 숲으로 덮이지 않는 급절벽은 여전히 매크로 색·노멀만 받아 매끈하다. 시안 앵글에서는 거의 가려졌고 호숫가 시점 오른쪽 벽에 남는다.
6. **물안개·연기 (엔진 한계, 후속 ③)**: D3와 같다. 대기 1점이 여기서 막힌다.
7. **카드 수관의 솔 모양 (에셋 한계, D3와 같음)**: 위에서 본 B 카드 솔송이 솔처럼 보인다. 스캔 소나무로 일부만 바꿨다. 종 수 상한 16개를 모두 써서 더 바꾸려면 다른 종을 빼야 한다.
8. **작은 것들**
   - 가공 옵션 없는 `asset import`는 `.processed.glb`를 만들지 않고 프리팹이 원본 glTF를 가리킨다. 그래서 소품 5개는 장면이 `_dl/` 원본 glTF를 직접 참조한다(D3의 그루터기·통나무와 같은 방식).
   - `mesh.generate`가 여러 조각 부품(처마 판 2장 등)에 `ok: false`(분리된 조각, 공중 부품) 린트 경고를 낸다. 내보내기는 되고 장면에 영향은 없다.

## 저장소 용량

- 받은 원본 1.13 GB(그중 `pine_tree_01` 958 MB)와 가져오기 결과는 저장소에 넣지 않았다(`_dl/`·`assets/` git 제외). 받기 목록·잠금 목록만 커밋했다.
- 커밋한 이미지는 문서용 jpg 16장(약 9 MB, D3와 같은 규모)이다.
- 작업이 끝난 뒤 `_dl/`·`assets/`·`terrain/`·`out/`과 `build/`를 지웠다.

## 검증

- **Debug 시험 전체 통과**: `scripts/build.ps1 -Preset windows-msvc-debug -Test` **744/744 통과**(`sdk/ts`는 `npm ci` 후). 약 50분, 공용 ccache 사용. 엔진 소스 변경이 0건이라 새 회귀 시험은 없다.
- **릴리스 빌드**: `windows-msvc-release` 경고 0(`/W4 /WX`).
- **가져오기**: `import_assets_d4.ps1` 16건 모두 성공. 경고는 `moss_01` 높이 0.04 m 1건뿐(평평한 이끼라 정상).
- **MCP 단계**: `terrain_d4_place`·`build_d4`·`final_d4` 오류 0, `final_d4` 캡처 세션 `validation_errors` 0.
- **검증 레이어**: 위 (e) 행(레이어 삽입 확인 후 Validation/VUID 0줄).
- **창 모드 WASD**: 위 (b) 표. 같은 최종 장면이다(`walktest_window_d4`는 D4 장면에서 엔티티 0만 플레이어로 바꾼 것).

## 파이프라인 (사람 손 없이 재현, 저장소 루트에서)

```powershell
# 0) 릴리스 빌드, D 에셋 받기·가져오기, B 카드 재생성 (LOG_D와 같음)
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
$D = "docs/experiments/prompt_to_scene/scene_d"
powershell -ExecutionPolicy Bypass -File $D/tools/fetch_assets.ps1
python -P docs/experiments/prompt_to_scene/scene_b/tools/veg_gen.py
powershell -ExecutionPolicy Bypass -File $D/tools/import_assets.ps1
# 1) D4 추가 에셋 받기(md5 확인)와 엔진 가져오기
powershell -ExecutionPolicy Bypass -File $D/tools/fetch_assets.ps1 -List assets_d4.urls.txt
powershell -ExecutionPolicy Bypass -File $D/tools/import_assets_d4.ps1
# 2) MCP: D·D2 재질과 메시 → D3 지형 → D4 배치 마스크 → D4 오두막·재질 → 최종 캡처
. .\scripts\vulkan_env.ps1
foreach ($s in "build", "build_d2", "terrain_d3", "terrain_d4_place", "build_d4", "final_d4") {
  python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/$s.json" --scene "$D/forest_cabin_d4.yun.scene.json" --log "$D/out/${s}_stderr.log"
}
# 3) 측정: 창 모드 WASD, 1080p FPS(D3와 번갈아), 문서 이미지
powershell -ExecutionPolicy Bypass -File $D/tools/window_walk_test.ps1 -Scene walktest_window_d4.yun.scene.json -OutName window_walk_d4 -MinWaitSec 28
powershell -ExecutionPolicy Bypass -File $D/tools/bench.ps1 -Runs 1 -Scene forest_cabin_d4.yun.scene.json
python -P $D/tools/make_shots_d4.py
```

## 판정

**점수 13/14(D3 12 → +1: 무결함 +1). 사진 착각 "아니오"라 (d)는 미충족이다.**
- ②로 풀린 것: 원경 산의 숲 표면(임포스터 산포 × `terrain.generate` 배치 마스크), 관목 흰 점(꽃 없는 CC0 관목), 오두막 디테일(CC0 스캔 재질 + 디테일 레시피).
- 남은 것: 대기 1점(③ 국소 안개)과, 사진 착각을 막는 오두막 형태의 기계적 깔끔함·지붕 반사·밝은 바닥이다.
- 다음: 오너 결정대로 ③(국소 안개 볼륨 + 창 유리·실내 빛 재질)을 진행한다. ③에서 지붕 반사 차폐와 지형 층 색조 배율도 함께 검토할 것을 권한다.
