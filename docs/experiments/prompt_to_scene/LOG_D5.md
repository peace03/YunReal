# 경로 D 재시험 로그 (D5): 대안 ③ 국소 안개 볼륨 + 창 유리 렌더

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D4.md`](LOG_D4.md)(13/14). 장면 데이터·도구: [`scene_d/`](scene_d/).

## 결론 (한 줄)

D4에 남은 감점 중 렌더 쪽 두 가지를 겨냥했다. 대기(물안개·연기 없음)와 창 유리(노을 하늘을 금빛 거울처럼 비추는 창)다.

**엔진 기능 2개**
- ECS 컴포넌트 `LocalFogVolume`: 상자/타원체 국소 안개. 기존 froxel 볼류메트릭 안개에 더해지며 패스는 늘지 않는다.
- 투명 재질 스칼라 `ssr_reflection`·`env_reflection`: 유리 화면 공간 반사와 반사 차폐.

**장면 적용과 재채점**
- MCP(`scene.patch`·`material.write`·`mesh.generate`)만으로 장면에 볼륨 5개(먼 기슭, 호수 물안개, 물가, 숲 바닥, 굴뚝 연기)와 유리 부품·재질을 넣었다.
- 같은 시안·같은 앵글·같은 체크리스트로 재채점한 결과는 **13/14(D4와 같음)**이다.
- 창은 금빛 면에서 창살이 보이는 어두운 유리가 됐고(2·7번 근거 강화), 굴뚝 위로 연기 꼬리가 흐른다(5번).
- 그러나 시안의 핵심 대기인 산기슭에 걸린 흰 계곡 안개는 리뷰 앵글에서 대비가 생기지 않았다. 대기는 1점에 머물고, "사진으로 착각할 만한가"도 여전히 **아니오**라 (d)는 미충족이다.

**나머지 기준**
- (a)(b)(c)(e)는 충족이다.
- 1080p 프레임 중앙값은 16.44 ms다(같은 세션 D4 16.26 ms).

## D4에서 바꾼 것

### 1. 엔진: 국소 안개 볼륨 `LocalFogVolume`

**구조**
- 엔티티 하나가 볼륨 하나이고, `Transform`의 단위 상자(위치·회전·크기)를 차지한다.
- 필드: `shape`(`box`/`ellipsoid`), `density`, `albedo`, `height_falloff`, `edge_softness`, `noise_strength`·`noise_scale_m`(값 노이즈 2옥타브 가닥), `wind_mps`(노이즈 흐름), `visible`.
- 스키마 갱신: 장면 스키마, glaze 메타, `.d.ts`, `inspect` 필터. 문서: [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md) "국소 안개".

**렌더**
- 새 패스를 만들지 않았다. 기존 froxel 주입 셰이더(`volumetric_fog_inject.slang`, 160×90×64)가 froxel마다 볼륨 밀도·산란을 더한다.
- 그래서 볼륨은 CSM·구름 그림자, 위상 함수, 적분·합성을 그대로 받는다.
- CPU(`postfx_local_fog.cpp`) 처리 순서:
  1. 값을 정리한다.
  2. 숨김·밀도 0·크기 0·`fog_max_distance` 너머 볼륨을 뺀다.
  3. 카메라에 가까운 10개를 골라 96 B씩 UBO 하나에 싣는다.
- 주입 비용은 0.093 ms로, 볼륨 5개가 있어도 D4(전역 안개만)와 같은 수준이다. 적분 0.036 ms, 합성 0.098 ms(창 시점, 검증 켬)다.

**주변광 수정 (반복 중 발견)**
- 증상: 그늘 속 연기가 수관 위의 어두운 얼룩으로 읽혔다(it03).
- 원인: froxel 안개 주변광이 하늘과 무관한 작은 상수 `(0.16, 0.22, 0.32)`다. 엔진 대기 LUT의 하늘 복사는 `sun_intensity` 단위인데(태양 20이면 태양 직사 기여 3.0), 이 상수만 그 단위를 따르지 않았다.
- 수정: 국소 볼륨만 주변광을 `max(0.15 × sun_intensity, 1)`배로 받게 했다. 전역 높이 안개는 기존 장면이 바뀌지 않게 그대로 두었다.
- 수정 전 실패 확인: 새 회귀 시험 "back-lit volume"에서 태양을 20 → 60으로 올렸을 때 볼륨 밝기가 1.74배였다(기대 2.8배 이상). 수정 후 통과했다.

**회귀 시험** [`tests/unit/postfx/test_postfx_local_fog.cpp`](../../../tests/unit/postfx/test_postfx_local_fog.cpp)
- GPU 시험:
  - 상자 안에만 안개가 생긴다.
  - 숨김·밀도 0·크기 0·먼 볼륨은 0이다.
  - albedo가 색조를 바꾸고, 밀도에 비례한다.
  - 배열 7번째 볼륨과 회전 타원체도 그려진다.
  - 15개 중 가장 가까운 볼륨이 상한 10개 안에 남는다.
  - 역광 볼륨이 태양 세기에 비례한다.
- 코덱 왕복 시험.

### 2. 엔진: 유리 반사 출처 `ssr_reflection`·`env_reflection`

**문제**
- 기존 기능만으로 먼저 시도했다. 창유리를 별도 부품·엔티티로 떼고 투과 재질(`transmission 1`, `ior 1.52`, `absorption_distance`)을 입혔다.
- 결과는 D4 불투명 유리와 거의 같았다. 노을 하늘 큐브맵이 창 전체를 금빛 거울로 칠했다([`d5_window_glass.jpg`](shots/d5_window_glass.jpg) 가운데).
- 투명 전방 패스의 반사가 환경 큐브맵뿐이라, 처마 밑 창이 열린 하늘을 그대로 비춘다.

**검토한 대안**
- RT 반사: 플레이어 전체 옵션 `--rt-gi`(그림자·GI·반사 + 식생 TLAS)라 프레임 예산(여유 약 0.4 ms) 밖이다.
- 결론: 물 셰이더에 이미 있는 SSR을 투명 패스에 옵트인으로 옮기고, 큐브맵 반사 배율(반사 차폐)을 재질 스칼라로 열었다.

**새 재질 스칼라**
- `ssr_reflection`(0~1): 화면 공간 반사를 섞는다. 깊이 행진 32단 + 이분 정밀화 5회, 경계 신뢰도를 쓰며, 화면 밖 광선은 큐브맵으로 돌아간다.
- `env_reflection`(0~4, 기본 1): 큐브맵 반사의 배율이다.
- 둘 다 기본값이면 이전 이미지와 같다(기존 `[transparent]` 시험 5건이 그대로 통과).

**적용과 결과**
- 창 재질([`steps/build_d5.json`](scene_d/steps/build_d5.json)): `ssr_reflection 1`, `env_reflection 0.2`, `roughness 0.04`, 기본 색 `[0.82, 0.86, 0.84]`.
- 오두막 시점: 창이 어두운 유리 + 창살 + 약한 주변 반사로 읽힌다([`d5_cabin_glass.jpg`](shots/d5_cabin_glass.jpg)).
- 근접 창 시점: 해 원반과 하늘 수평선의 반사가 남는다(아래 막힌 곳 2).
- 실내: 실내 구조가 없어 투과로 비치는 어둠이 전부다. 창틀은 레시피 부품이라 투과와 무관하게 불투명이다.

**회귀 시험** [`tests/unit/pbr/test_pbr_glass_reflection.cpp`](../../../tests/unit/pbr/test_pbr_glass_reflection.cpp)
- 장면: 수평 유리 바닥 위에 발광 블록.
- `ssr_reflection 1`이면 반사 영역이 1.5배 이상 밝고, 반사 밖은 SSR과 무관하다.
- `env_reflection 0`이면 하늘 반사가 꺼진다.
- 검증 오류 0.
- 수정 전 실패 확인: main에는 두 필드가 없어 시험이 컴파일되지 않는다. 기존 기능만 쓴 장면 캡처(`probe_window_glass_existing`)는 금빛 거울 그대로다.

### 3. 장면 [`forest_cabin_d5.yun.scene.json`](scene_d/forest_cabin_d5.yun.scene.json)

[`steps/scene_d5.json`](scene_d/steps/scene_d5.json): D4 장면을 열고 `scene.patch` 하나로 다음을 넣은 뒤 저장했다.
- `cabin_misc` 메시를 유리 없는 `cabin_misc_d5`로 바꿨다.
- `cabin_glass` 엔티티(유리 부품 레시피 [`cabin_glass_d5`](scene_d/recipes/cabin_glass_d5.recipe.json), 그림자 끔)를 추가했다.
- 안개 볼륨 5개를 추가했다.

| 볼륨 | 모양·위치·크기(m) | 밀도(1/m)·높이 감쇠 | 노이즈 | 의도 |
| --- | --- | --- | --- | --- |
| `fog_far_shore` | 상자 (1350, 50, −80), 700×140×1900 | 0.009 · 0.03 | 0.9 / 90 m | 먼 기슭 산자락의 엷은 안개 |
| `fog_lake_mist` | 상자 (620, 3, −120), 1200×30×1500 | 0.008 · 0.12 | 0.75 / 40 m | 호수 수면 물안개 |
| `fog_shore` | 상자 (60, 1, −20), 70×8×90 | 0.03 · 0.5 | 0.8 / 5 m | 물가 낮은 안개 |
| `fog_forest_floor` | 상자 (5, 0.5, 0), 90×5×90 | 0.02 · 0.7 | 0.6 / 4 m | 숲 바닥 안개 |
| `fog_chimney_smoke` | 타원체 (9.35, 6.6, 2.4), 회전 x −72°, 1.6×7.5×1.6 | 1.6 · 0.05, albedo `[0.8, 0.72, 0.62]` | 0.8 / 1.1 m, 바람 (0.1, 0.4, −0.9) | 굴뚝에서 −z(리뷰 화면 왼쪽 위)로 흐르는 연기 |

## 기준 충족 여부 (D4 → D5)

| 기준 | D4 | **D5** | D5 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건. 시작 07:58(브랜치) → 엔진 기능 2개·회귀 시험, 반복 it01~it02 → 08:52 1차 최종 측정(벤치·검증 레이어·WASD) → 09:00~09:25 it03~it04와 주변광 수정 → 09:25 최종 재측정(벤치·검증 레이어·WASD)·문서 → 10:10 Debug 전체 시험 통과·병합 |
| (b) 걸어 다님 | 충족(창 모드 WASD) | **충족(창 모드 WASD)** | 아래 "(b) 창 모드 WASD" |
| (c) 60 FPS 초과 | 충족(16.22 ms) | **충족(중앙값 16.44 ms)** | 1080p, 릴리스, `--no-validation`, 60/960프레임 벽시계 차 ÷ 900(`scene_d/tools/bench.ps1`). D4·D5를 번갈아 3회씩. 측정 전 배경 GPU 부하 0 %(`nvidia-smi`, 398 MiB, 다른 GPU 프로세스는 입력 장치 에이전트 하나, Debug 시험은 중지한 상태). D4: 16.18 / 16.26 / 16.54 ms(중앙값 16.26, GPU 평균 15.21~15.42 ms). D5: 16.44 / 16.65 / 16.31 ms(중앙값 **16.44**, GPU 평균 15.60~15.69 ms). 1회는 16.6 ms를 넘었다. 로딩은 60프레임 벽시계 25.4~25.7 s로 D4와 같다 |
| (d) 사실감 | 13/14 | **13/14, 사진 착각 아니오** | 아래 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 헤드리스 1080p 240프레임을 돌렸다. 로더 로그에 `VK_LAYER_KHRONOS_validation` 인스턴스·디바이스 삽입 줄, Validation/VUID 0줄, 플레이어 보고 `validation_errors: 0`, `validation_layer_active: true`(GPU 평균 15.17 ms). 창 모드 WASD 실행도 Validation/VUID 0줄 |

### (c) 프레임 비용 분석

- 안개 3패스는 볼륨 5개가 있어도 D4와 같은 수준이다(주입 0.093 ms). 국소 안개 비용은 주입 셰이더의 froxel당 볼륨 10개 루프뿐이고, 볼륨 밖 froxel은 단위 상자 판정에서 바로 빠진다.
- 늘어난 비용의 대부분은 유리 때문이다.
  - D4에는 투명 그리기가 없어 투명 패스와 그 장면 색 복사를 건너뛰었다.
  - D5는 유리 2장 때문에 매 프레임 1080p HDR 장면 색 복사와 투명 전방 패스(0.19 ms, SSR 포함)가 돈다.
- 상쇄는 하지 않았다. 기준 안이지만 여유는 중앙값 기준 0.16 ms다.

### (b) 창 모드 WASD

[`scene_d/tools/window_walk_test.ps1`](scene_d/tools/window_walk_test.ps1) `-Scene walktest_window_d5.yun.scene.json -OutName window_walk_d5 -MinWaitSec 32`로 확인했다.
- 조건은 D4와 같다: 창 모드 1280×720, 검증 레이어 켬, `--bg-input`, 사용자 입력 장치 미사용.
- `walktest_window_d5`는 최종 장면에서 엔티티 0(플레이어 스크립트)에 `noMouseLock`만 켠 것이다([`steps/walktest_d5.json`](scene_d/steps/walktest_d5.json), MCP).
- 6컷: [`shots/d5_window_wasd.jpg`](shots/d5_window_wasd.jpg).

| 키 | 위치 x, z(m) | 바닥 |
| --- | --- | --- |
| 시작 | (−1.00, −1.90) | — |
| W | → (5.68, −1.32) | `grounded=true` |
| D | → (5.39, 2.08) | `grounded=true` |
| S | → (1.95, 1.78) | `grounded=true` |
| A | → (2.26, −1.69) | `grounded=true` |
| E(회전) 후 W | → (1.47, 3.94) | `grounded=true` |

- 눈높이 y는 1.60 m로 일정하다. 오두막 앞 자갈길과 숲 바닥 안개 볼륨 안을 걸었다.
- 로그: Validation/VUID 0줄, 경고는 지형 디테일 밀도 1줄(D4와 같음).

### (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

항목마다 시안 | D4 | D5를 같은 앵글(`review_cam`, 시안 구도)로 잘라 나란히 놓은 시트 1장씩.

| 항목 | D4 | **D5** | 캡처 | D5 근거 (1~2줄) | D4 대비 기여 |
| --- | --- | --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | [`d5_item1.jpg`](shots/d5_item1.jpg) | 배치는 D4와 같다. 굴뚝 위 연기 꼬리가 하늘 쪽 실루엣을 하나 더한다 | 연기 볼륨(점수 유지) |
| 2. 재질 디테일 | 2 | 2 | [`d5_item2.jpg`](shots/d5_item2.jpg) | 창이 금빛 판에서 창살이 보이는 어두운 유리로 바뀌어 시안의 어두운 창에 가까워졌다. 지붕 윗면의 흰 반사는 그대로다 | 유리 SSR·반사 차폐(점수 유지) |
| 3. 식생 | 2 | 2 | [`d5_item3.jpg`](shots/d5_item3.jpg) | D4와 같다 | — |
| 4. 조명 | 2 | 2 | [`d5_item4.jpg`](shots/d5_item4.jpg) | D4와 같은 동적 하늘·시각이다 | — |
| 5. 대기 | 1 | 1 | [`d5_item5.jpg`](shots/d5_item5.jpg) | 굴뚝 연기가 하늘빛 회색 꼬리로 흐르고, 숲 바닥·물가에 엷은 안개가 깔린다. 그러나 시안의 핵심인 산기슭의 흰 계곡 안개 띠가 없다(막힌 곳 1) | 국소 안개 볼륨 5개(점수 유지) |
| 6. 접지 | 2 | 2 | [`d5_item6.jpg`](shots/d5_item6.jpg) | D4와 같다. 숲 바닥 안개가 먼 하층과 바닥 경계를 조금 누그러뜨린다 | — |
| 7. 무결함 | 2 | 2 | [`d5_item7.jpg`](shots/d5_item7.jpg) | D4의 "빛나는 금빛 창"이 없어졌다. 근접 창 시점의 해 원반·수평선 반사는 리뷰 앵글에는 보이지 않는다 | 유리(점수 유지) |
| **합계** | **13** | **13** | | 점수 변화 없음. "사진으로 착각할 만한가" **아니오**: 계곡 안개 없음, 지붕 윗면 흰 반사, 밝게 뜬 바닥, 레시피 오두막의 기계적 형태 → (d) **미충족** | |

추가 비교:
- 창 유리 3단: [`d5_window_glass.jpg`](shots/d5_window_glass.jpg)(근접), [`d5_cabin_glass.jpg`](shots/d5_cabin_glass.jpg)(오두막 시점). 각각 D4 | 기존 투과 재질만 | D5다.
- 안개: [`d5_fog_lake.jpg`](shots/d5_fog_lake.jpg)(호숫가), [`d5_fog_forest.jpg`](shots/d5_fog_forest.jpg)(숲 안). 둘 다 D4 | D5다.
- 연기: [`d5_smoke.jpg`](shots/d5_smoke.jpg)(리뷰 앵글 확대, D4 | D5).

### (d) 정량 지표 (`scene_c/tools/compare_metrics.py`, 수정 없이 측정에만 사용)

| 이미지 | flat_frac | hf_energy | grad_kl ↓ | color_emd ↓ | lum_emd ↓ |
| --- | --- | --- | --- | --- | --- |
| 시안 | 0.035 | 0.521 | 0 | 0 | 0 |
| D4 근경(`d4_final_close_1080p.jpg`) | 0.015 | **0.131** | **0.336** | 0.040 | **0.155** |
| **D5 근경** | 0.015 | 0.129 | 0.343 | **0.036** | 0.155 |
| D4 플레이어 시점 | 0.011 | **0.130** | **0.335** | 0.041 | **0.158** |
| **D5 플레이어 시점** | 0.011 | 0.128 | 0.342 | **0.037** | 0.159 |

- 색 분포 거리는 약 −9 %로 시안 쪽으로 움직였다. 금빛 창이 어두운 유리가 되고, 연기·안개가 수관 일부를 회색으로 눌렀기 때문이다.
- 기울기 분포 거리는 +2 %, 세부 에너지는 −1~2 %로 조금 나빠졌다. 안개와 연기가 잔 무늬를 부드럽게 덮었기 때문이다.
- 이 지표들은 대리값일 뿐이라 체크리스트 점수와 함께 읽는다.

## 스크린샷

- 항목별 비교 7장: [`shots/d5_item1.jpg`](shots/d5_item1.jpg) ~ [`shots/d5_item7.jpg`](shots/d5_item7.jpg)
- 추가 비교: 창 [`d5_window_glass.jpg`](shots/d5_window_glass.jpg)·[`d5_cabin_glass.jpg`](shots/d5_cabin_glass.jpg), 안개 [`d5_fog_lake.jpg`](shots/d5_fog_lake.jpg)·[`d5_fog_forest.jpg`](shots/d5_fog_forest.jpg), 연기 [`d5_smoke.jpg`](shots/d5_smoke.jpg)
- 최종(1920×1080):
  - 시안 구도 [`d5_final_close_1080p.jpg`](shots/d5_final_close_1080p.jpg)
  - 플레이어 시작 [`d5_final_player_1080p.jpg`](shots/d5_final_player_1080p.jpg)
  - 호숫가 [`d5_final_lake_1080p.jpg`](shots/d5_final_lake_1080p.jpg)
  - 전경 [`d5_final_overview_1080p.jpg`](shots/d5_final_overview_1080p.jpg)
  - 숲 안 [`d5_final_forest_1080p.jpg`](shots/d5_final_forest_1080p.jpg)
  - 오두막 [`d5_final_cabin_1080p.jpg`](shots/d5_final_cabin_1080p.jpg)
  - 창 근접 [`d5_final_window_1080p.jpg`](shots/d5_final_window_1080p.jpg)
- 창 모드 WASD 6컷: [`shots/d5_window_wasd.jpg`](shots/d5_window_wasd.jpg)

## 에이전트 루프

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| 유리 전 | 기존 투과 재질만으로는 창이 D4처럼 노을 하늘을 금빛 거울로 비춘다(`probe_*_glass_existing`) | 엔진: 유리 SSR 옵트인 + 큐브맵 반사 배율 |
| it01 | 오두막 창이 어두운 유리가 됐다. 안개 볼륨 5개가 렌더되지만 리뷰 앵글에서는 거의 보이지 않는다. 연기는 굴뚝 위 수관에 가려지고, 햇빛 받은 연기 색이 하늘과 같다 | 단위 시험으로 배열 뒤쪽 볼륨·회전 타원체 동작을 확인(엔진 문제 아님). 연기 크기·밀도 증가, 먼 기슭 볼륨을 산자락으로 |
| it02(`d5_final` 1차) | 먼 기슭 안개 띠가 보인다. 연기는 여전히 수관 뒤다. 1080p 16.63 ms(같은 세션 D4 16.38 ms) | 연기를 −z로 기울여 리뷰 화면 왼쪽 위 빈 하늘·수관 앞으로 흐르게 |
| it03 | 연기가 보이지만 그늘 쪽이 어두운 얼룩처럼 읽힌다 | 엔진: 국소 안개 주변광을 `sun_intensity`에 비례(위 1, 회귀 시험 추가) |
| it04 | 연기 꼬리가 하늘빛을 받았지만 너무 파랗다. 리뷰 앵글 산기슭에 계곡 안개 볼륨을 시험(밀도 0.006~0.035, 위치 3종)했으나, 해당 띠의 휘도가 +3/255에 그쳤다 | 연기 albedo를 따뜻한 회색 `[0.8, 0.72, 0.62]`로. 계곡 볼륨은 효과가 없어 넣지 않음(막힌 곳 1) |

MCP 캡처 세션은 회당 35~70초 GPU를 썼다.

## 사람이 손댄 지점

- **0건**. 엔진 기능 설계·구현·회귀 시험, 볼륨 배치·재질 값, 반복 판단, 측정을 모두 에이전트가 했다.
- (d) 채점은 에이전트 자기 채점이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. 장면은 `scene.patch`, 유리 형태는 `mesh.generate`, 재질은 `material.write`로 만들었다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| `build_d5`·`scene_d5`·`final_d5` 단계 JSON과 레시피 2개 작성 | 에이전트의 `node` 편집 스크립트(설정 JSON → 단계 JSON, D4 레시피 복사 후 유리 부품 분리, 파일은 저장소에 남기지 않음) | MCP 단계 목록·레시피를 쓰는 엔진 편집 도구가 없음(`scene.patch`는 열린 세션만) | 편집 |
| 에셋 원본 복원 | 같은 기기의 다른 작업공간에서 D4 받은 원본 복사 후 `tools/fetch_assets.ps1`의 md5 확인 | 받기 재실행 시간 절약(같은 파일) | 전송 |
| 캡처 확대 보기, 계곡 안개 휘도 차 | 에이전트의 짧은 Python 읽기(PIL 자르기·차이) | 엔진에 이미지 조회 도구 없음 | 조회 |
| 문서용 이미지 | `scene_d/tools/make_shots_d5.py`(PIL) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 정량 지표 | `scene_c/tools/compare_metrics.py`(기존, 수정 없음) | 측정 전용 | 측정 |

## 막힌 곳과 남은 문제 (엔진 한계 / 에셋 한계)

1. **시안의 흰 계곡 안개가 리뷰 앵글에서 서지 않음 (렌더 한계)**
   - 시안의 안개는 어두운 숲 사면 앞에 걸린 흰 가닥이다.
   - 이 장면의 원경 산은 이미 공기원근(aerial perspective)으로 밝은 청회색이라, 그 앞에 흰 froxel 안개를 두어도 대비가 생기지 않는다(밀도 0.035까지 +3/255).
   - froxel 160×90은 1080p에서 화소 12개당 1칸이라, 수백 m 밖의 가는 띠는 칸 크기에 뭉개진다.
   - 후보:
     - 원경 공기원근 강도를 국소적으로 낮추는 볼륨(예: `LocalFogVolume`에 공기원근 차폐)
     - 원경 안개를 위한 별도 고해상도 레이마칭(반해상도 화면 공간, 볼륨 몇 개만)
2. **근접 창의 해 원반·하늘 수평선 반사 (렌더 한계)**
   - 창이 벽과 같은 방향을 보고 있어, 반사 대상(뒤쪽 숲)이 화면 밖이다. SSR이 닿지 못해 큐브맵(×0.2)과 태양 GGX 반사점이 남는다.
   - 근접 시점에서 숲 앞 창에 탁 트인 수평선이 비치는 것이 어색하다.
   - 후보: 국소 반사 프로브(오두막 주변 큐브맵 한 장 베이크, 박스 투영). RT 반사는 `--rt-gi` 전체 옵션이라 예산 밖이다.
3. **실내 표현 (에셋 + 렌더)**: 창 안쪽은 투과로 비치는 어둠뿐이다. 실내 구조나 실내 빛(인테리어 매핑, 발광 실내 카드)이 없다. 시안의 창도 어두워 이번 앵글에는 감점이 없다.
4. **안개 주변광 상수 (엔진 한계, 일부 수정)**
   - 국소 볼륨은 `sun_intensity`에 비례하게 고쳤다.
   - 전역 높이 안개와 함께 남은 한계: 주변광이 하늘 색(노을 분홍)이 아니라 고정 청색 계열이다.
   - 후보: 하늘 SH(이미 Sky-SH IBL이 있음)의 0차 항을 안개 주입 상수로 넘기기.
5. **프레임 여유 (렌더 비용)**
   - 투명 물체가 하나라도 있으면 1080p HDR 장면 색 복사가 매 프레임 돈다(D4는 투명 그리기가 없어 건너뛰었다).
   - 후보: 굴절 길이가 짧은 창 유리처럼 굴절이 필요 없는 재질은 복사를 건너뛰는 옵션, 또는 반해상도 복사.
6. **D4에서 넘어온 것 (이번 범위 밖)**
   - 골강판 지붕 윗면의 흰 반사: 반사 차폐 `env_reflection`은 투명 패스용이라 불투명 G-Buffer 재질에는 아직 없다.
   - 밝게 뜬 바닥: 지형 층 색조 배율이 없다.
   - 레시피 오두막의 기계적 형태: 에셋 한계.

## 저장소 용량

- 받은 원본(약 1.7 GB, D4와 같은 목록)과 가져오기 결과는 저장소에 넣지 않았다(`_dl/`·`assets/` git 제외).
- 커밋한 이미지는 문서용 jpg 20장이다.
- 작업이 끝난 뒤 `_dl/`·`assets/`·`terrain/`·`meshes/`·`materials/`·`out/`과 `build/`를 지웠다.

## 검증

- **Debug 시험 전체**: `scripts/build.ps1 -Preset windows-msvc-debug -Test` **747/747 통과**(D4 744 + 새 회귀 시험 3건, `sdk/ts`는 `npm ci` 후). 약 45분, 공용 ccache 사용. 최종 셰이더·시험 파일로 돌린 실행이다(앞선 실행은 주변광 수정 전에 시작해 중간에 멈췄고, 멈출 때까지 318건 실패 0)
- **릴리스 빌드**: `windows-msvc-release`에서 우리 코드 경고 0(`/W4 /WX`). 외부 의존성(simdutf) 경고만 있다.
- **새 회귀 시험**: `[local_fog]` 2건, `[glass]` 1건, 기존 `[transparent]` 5건과 안개 시험(`fog_max_distance`·CSM 빛기둥·바다 수평선)이 통과했다.
- **MCP 단계**: `build_d5`·`scene_d5`·`final_d5`·`walktest_d5` 오류 0이다. `final_d5` 캡처 세션은 `validation_errors` 0이며, GPU 14.33 ms(창 시점, 검증 켬, 안개 주입 0.093 ms, 투명 전방 0.193 ms)다.
- **검증 레이어**: 위 (e) 행.
- **창 모드 WASD**: 위 (b) 표. 같은 최종 장면이다.

## 파이프라인 (사람 손 없이 재현, 저장소 루트에서)

```powershell
# 0) 릴리스 빌드, D·D4 에셋 받기·가져오기, B 카드 재생성, D3 지형·D4 배치 (LOG_D4와 같음)
# 1) D5: 유리 메시·재질 → 장면(유리 엔티티 + 안개 볼륨 5개) → 최종 캡처, 창 모드용 장면
. .\scripts\vulkan_env.ps1
foreach ($s in "build_d5", "scene_d5", "final_d5", "walktest_d5") {
  python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/$s.json" --scene "$D/forest_cabin_d5.yun.scene.json" --log "$D/out/${s}_stderr.log"
}
# 2) 측정: 창 모드 WASD, 1080p FPS(D4와 번갈아), 문서 이미지
powershell -ExecutionPolicy Bypass -File $D/tools/window_walk_test.ps1 -Scene walktest_window_d5.yun.scene.json -OutName window_walk_d5 -MinWaitSec 32
powershell -ExecutionPolicy Bypass -File $D/tools/bench.ps1 -Runs 1 -Scene forest_cabin_d5.yun.scene.json
python -P $D/tools/make_shots_d5.py
```

## 판정

**점수 13/14(D4와 같음). 사진 착각 "아니오"라 (d)는 미충족이다.**

- ③으로 풀린 것:
  - 빛나는 금빛 창 → 창살이 보이는 어두운 유리(엔진 유리 SSR·반사 차폐)
  - 연기 기둥 없음 → 하늘빛 연기 꼬리(엔진 국소 안개 + 주변광 수정)
  - 물가·숲 바닥의 엷은 안개
- 남은 것:
  - 시안의 흰 계곡 안개 띠(원경 공기원근과의 대비, froxel 해상도)
  - 근접 창의 하늘 반사(국소 반사 프로브 없음)
  - 지붕 윗면 반사·밝은 바닥·레시피 오두막(D4에서 넘어옴)
- 12점 이상이라 헌장 규칙대로 기록만 하고 멈추지 않는다. 다음 후보는 위 막힌 곳 1·2(원경 안개 대비, 국소 반사 프로브)와 D4의 지붕 반사 차폐·지형 층 색조 배율이다.
