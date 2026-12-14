# 경로 D 재시험 로그 (D3): 지형 생성 도구와 시각 기반 동적 하늘 후

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D2.md`](LOG_D2.md)(10/14). 장면 데이터·도구: [`scene_d/`](scene_d/).

## 결론 (한 줄)

D2가 막힌 원인 세 가지 중 둘(HDRI 한 장에 의존한 원경, 지형 공백의 안개 띠)을 겨냥해 두 엔진 기능을 추가했다. 하나는 MCP `terrain.generate`(레시피 → 하이트맵·스플랫·원경 매크로 색·노멀)이고, 다른 하나는 `SkyAtmosphere.time_of_day_h`(시각·위도·날짜·방위 → 태양 방향)다.
같은 시안·같은 앵글·같은 체크리스트로 경로 D를 다시 돌린 결과 사실감은 **12/14**(D2 10/14에서 +2)다. 점수 기준 12점에는 닿았다. 그러나 "사진으로 착각할 만한가"는 **아니오**라서 헌장 (d)는 아직 충족하지 못한다.
HDRI 없이 동적 하늘(분홍 노을 + 구름 층)과 생성 지형(뾰족한 봉우리, 호수 분지·기슭, 먼 기슭 숲)이 원경을 맡는다. 수평선의 흰 안개 띠는 사라졌다. 남은 감점은 대기(물안개·연기)와 무결함(오두막 형태, 원경 산 사면이 매끈함)이다. 이는 후속 ②(CC0 스캔 에셋 보강)와 ③(국소 안개 + 창 재질)이 겨냥하는 곳이다.

## 1단계: 엔진 변경 (main 병합)

| 무엇 | 내용 |
| --- | --- |
| 지형 생성기 `yr::asset::generate_terrain_heights` / `build_terrain_maps` | 레시피(`TerrainGenSpec`) → 높이장(최대 8193²)과 흐름 지도 → `.r16`(최솟값~최댓값 정규화) + 스플랫 RGBA8 1~2장 + 원경 매크로 알베도(sRGB × 골짜기 AO) + 캐노피 디테일 노멀 + 음영 미리보기. 높이 연산 8종을 순서대로 적용한다: `noise`(fBm, 능선 `ridged`, 도메인 왜곡 `warp_m`, `bias`, 거리 램프), `mountain`(점·폴리라인 산맥), `erode`(물방울 수력 침식), `thermal`(경사 완화, 질량 보존), `smooth`, `flatten`, `basin`(호수 분지 + 기슭 띠), `path`. `noise`·`mountain`의 `outside` 다각형 마스크는 산이 호수 기슭에서 완만하게 솟게 한다. 스플랫·색 규칙은 높이·경사·거리 창, 흐름, 노이즈, `inside`/`outside` 다각형(길·빈터), 매크로 색, 캐노피 굴곡을 쓴다. 결정적이고(같은 레시피·시드 → 같은 파일), 행 단위 병렬이다(4097² 침식 250만 방울 + 4096² 지도 약 35초) |
| MCP `terrain.generate` (새 `terrain` 도메인) | 레시피 인라인 또는 `recipe_path`. 출력 경로를 모두 먼저 검사하고(씬 폴더 기준, 링크 해석 후 가둠, 확장자 제한) 임시 파일 + 이름 변경으로 쓴다. 응답의 `height_offset`·`height_scale`·`transform_position`·크기를 `Terrain`에 그대로 넣는다. 레이어 커버리지와 단계별 시간을 돌려준다 |
| `SkyAtmosphere.time_of_day_h` | `time_of_day_h`(기본 −1 = 끔), `latitude_deg`, `day_of_year`, `north_heading_deg`. 켜면 적위(Cooper 식)·시간각으로 태양 방향을 계산해 `DirectionalLight` 회전 대신 쓴다. CSM, 디퍼드 조명, 동적·절차 하늘, 안개·대기 원근, 물, 구름, 식생이 모두 이 방향을 받는다. 스키마·`sdk/ts/yunreal.d.ts`·Flecs 반영 |
| 회귀 시험 | `tests/unit/asset/test_terrain_gen.cpp`(9건: 노이즈 결정성·램프, 산·평탄·분지·길, 침식·열 침식, 잘못된 레시피, r16 왕복, 규칙·지도, 길 다각형, 호수 마스크, bias·분지 왜곡), `tests/unit/ai_bridge/test_terrain_tools.cpp`(파일 생성·응답 값, 경로·레이어 검사), `tests/unit/pbr/test_pbr_time_of_day.cpp`(정오·일출·일몰 방위·위도·방위각 회전), `tests/unit/runtime/test_runtime_time_of_day.cpp`(GPU: 8시·16시·방위 180°에서 공의 밝은 쪽이 바뀜) |
| 수정 전 실패 확인 | main(3f7ef76) 임시 워크트리에 새 시험 파일만 넣어 빌드·실행. `yr_asset_tests`·`yr_pbr_tests`는 새 헤더·필드가 없어 컴파일 실패(C1083, C2039). `yr_ai_bridge_tests [terrain_tools]`는 `test cases: 2 \| 2 failed`(도구 없음), `yr_runtime_tests [time_of_day]`는 `test cases: 1 \| 1 failed`(새 필드가 든 장면 로드 실패) |
| 문서 | `docs/architecture/05`(도구 표, "2.4 지형 생성 도구", 쓸 때 주의), `03`("시각과 태양 위치" 절, Terrain "절차 생성"), `02`(시각·태양 위치). MCP 도구 설명에 `bias`·`outside`·영역 다각형·굴곡 거리·절벽 임계값·경로 기준을 적었다 |

검증: 아래 "검증".

## 2단계: 경로 D 재시험 (D3)

### D2에서 바꾼 것 (장면 [`forest_cabin_d3.yun.scene.json`](scene_d/forest_cabin_d3.yun.scene.json))

- **원경 = 생성 지형**: [`steps/terrain_d3.json`](scene_d/steps/terrain_d3.json) 한 번 호출로 4097² · 1 m(4 km 사방) 계곡을 만들었다. 연산은 13개다.
  - 숲 바닥 굴곡(진폭 3 m), 원경 언덕(110 m), 잔능선(12 m)을 깔았다. 셋 모두 호수 마스크 밖에서만 솟는다.
  - 시안 방향(동쪽 1.7 km)에 주봉(330 m, 능선 0.36)을 두고, 남동 능선과 가장자리 산맥 4개(능선 0.15)를 둘렀다.
  - 침식 250만 방울과 열 침식 15회(40°)를 거쳤다.
  - 마지막으로 호수 분지(수면 −0.5 m, 깊이 35 m, 기슭 3 m)를 파고, 오두막·길 평지(D의 마스크 상자를 다각형으로 옮김)를 0 m로 다졌다.
  - 규칙 8개: 숲(경사 55° 이하, 근경 굴곡 없음 / 260 m 밖 캐노피 굴곡), 빈터·길(다각형 안), 숲 얼룩, 바위(55° 이상, 680 m 이상), 호숫가 자갈(−0.15 m 이하). 커버리지는 숲 58% · 빈터 18% · 바위 8% · 자갈 16%다.
- **D의 보조 장치 제거**: 평지 하이트맵(`fsutil` 0바이트 파일), 구멍 4개, 보조 씬 AOV 배치 마스크(`placement_masks`)가 필요 없어졌다. 식생은 스플랫 레이어(숲 = 0)와 `min_height_m`(수면 위)으로 자리를 잡는다.
- **하늘 = 동적 하늘 + 구름 층**: `environment_hdri`를 뺐다. `dynamic_sky` + `cloud_enabled`(덮개 0.45, 고도 1800 m) + `time_of_day_h` 18.2, 위도 57°, 245일(9월 2일), `north_heading_deg` 252를 썼다. 해는 고도 4.6°이고 시안 시점에서 왼쪽 약 65°에 있다. `mie_scattering` 1.2e-5(저녁 연무), `sky_intensity` 0.45, `exposure_ev` 2.5를 썼다.
- **지형 재질**: 레이어 4개다. mud_forest(숲 바닥), forrest_ground_01(빈터), Poly Haven CC0 `rock_face`(새로 받음), gravel. 추가로 `cliff_layer` 2(임계값 0.6), `macro_albedo`·`macro_normal`, `macro_tint_strength` 0.7, `clipmap_levels` 8을 설정했다.
- 그 밖(오두막·길·바위·나무 배치·재질·노출 이외 후처리)은 D2와 같다. 식생 배치 좌표만 새 지형 원점(−2048)에 맞춰 옮겼다.

### 기준 충족 여부 (D2 → D3)

| 기준 | D2 | **D3** | D3 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건. 시작 04:06 → 엔진 기능·시험 → 05:00 무렵 지형·하늘 반복 6회 → 05:50 최종 캡처 → 디버그 전체 시험(약 46분) → 06:15 최종 측정. 약 2시간 10분 |
| (b) 걸어 다님 | 충족(창 모드) | **충족(창 모드 WASD)** | 아래 "(b) 창 모드 WASD". 생성 지형 위에서 `grounded=true` |
| (c) 60 FPS 초과 | 충족(13.4~13.7 ms) | **충족(중앙값 15.30 ms)** | 1080p, 릴리스, `--no-validation`, 60/960프레임 벽시계 차 ÷ 900(`scene_d/tools/bench.ps1`). D2·D3를 번갈아 3회씩. 측정 전 배경 GPU 부하 0 %(`nvidia-smi`, 다른 GPU 프로세스 없음). **D3: 15.26 / 15.73 / 15.30 ms(중앙값 15.30 ms, 65 FPS)**, GPU 평균 14.4 ms. 같은 세션 D2: 13.21 / 13.47 / 13.96 ms(중앙값 13.47 ms) → D3가 +1.83 ms |
| (d) 사실감 | 10/14 | **12/14, 사진 착각 아니오** | 아래 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | 1080p 240프레임 헤드리스, `VK_LOADER_DEBUG=layer`: 로더 로그 `Insert instance layer "VK_LAYER_KHRONOS_validation"` 1줄, 엔진 보고 `"validation_errors":0,"validation_layer_active":true`, `Validation Error`/`VUID` 0줄. 창 모드 WASD 실행(검증 레이어 켬) 로그도 0줄. MCP 캡처 세션의 `render.profile_frame`은 매회 `validation_layer_active: true`, `validation_errors: 0` |

### (b) 창 모드 WASD

[`scene_d/tools/window_walk_test.ps1`](scene_d/tools/window_walk_test.ps1) `-Scene walktest_window_d3.yun.scene.json -OutName window_walk_d3`(창 모드 1280×720, 검증 레이어 켬, `--bg-input`, 사용자 입력 장치 미사용). 6컷: [`shots/d3_window_wasd.jpg`](shots/d3_window_wasd.jpg).

| 입력 | 위치 (x, z) | 로그 |
| --- | --- | --- |
| 시작 | (−1.00, −1.90) | `walk init pos=-1.00,1.66,-1.90 yaw=-95.0` |
| W 3초 | → (5.61, −1.32) | `keys=W`, 0.5초마다 1.1 m, `grounded=true` |
| D 1.5초 | → (5.31, 2.08) | `keys=D` |
| S 1.5초 | → (1.92, 1.78) | `keys=S` |
| A 1.5초 | → (2.21, −1.58) | `keys=A` |
| E 회전 + W 2.5초 | → (1.43, 4.01) | 회전한 방향으로 전진 |

- Esc로 정상 종료. 창 실행 stderr의 `Validation`/`VUID` 0줄, 경고 1줄(`Terrain layer detail density 819.2 px/m is below 1024 px/m`, D·D2와 같음)

### (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

항목마다 시안 | D2 | D3을 같은 앵글(`review_cam`, 시안 구도)로 잘라 나란히 놓은 시트 1장씩.

| 항목 | D2 | **D3** | 캡처 | D3 근거 | 기여한 기능 |
| --- | --- | --- | --- | --- | --- |
| 1. 구도·실루엣 | 1 | **2** | [`d3_item1.jpg`](shots/d3_item1.jpg) | 나무 사이 틈으로 뾰족한 봉우리 하나가 시안 위치(왼쪽 가운데)에 서고, 그 앞에 호수, 왼쪽에 먼 기슭 숲 사면이 보인다. 생성 지형이라 걸으면 시차가 생긴다. 오두막은 여전히 시안보다 조금 멀고 작다 | `terrain.generate`(산·분지·기슭) |
| 2. 재질 디테일 | 2 | 2 | [`d3_item2.jpg`](shots/d3_item2.jpg) | D2와 같은 재질. 판자 줄·자갈 알갱이가 읽힌다. 함석 골이 약하다 | — |
| 3. 식생 | 2 | 2 | [`d3_item3.jpg`](shots/d3_item3.jpg) | D2와 같은 스캔 잎 카드·고사리 밀도. 밝은 노출에서 활엽 초록이 시안에 더 가깝다 | — |
| 4. 조명 | 1 | **2** | [`d3_item4.jpg`](shots/d3_item4.jpg) | 봉우리 뒤로 분홍·살구빛 하늘 그라데이션, 구름 아랫면의 보랏빛, 왼쪽 낮은 해(4.6°)가 줄기 왼쪽을 데운다. 하늘과 지면 밝기를 따로 맞췄다(`sky_intensity` 0.45 + 노출 2.5). HDRI 색조로 산까지 물들이던 D2 문제가 없다 | 동적 하늘 + `time_of_day_h` |
| 5. 대기 | 1 | 1 | [`d3_item5.jpg`](shots/d3_item5.jpg) | 산에 공기 원근(푸른 회색 연무, 대비 감소)이 생겼고 수평선의 흰 띠가 없어졌다. 그러나 시안의 물안개·연기 기둥이 없다(굴뚝 연기는 작은 구름 한 점). 형태 있는 국소 안개가 필요하다 | 동적 하늘의 대기 원근 + 지형(띠 제거) |
| 6. 접지 | 2 | 2 | [`d3_item6.jpg`](shots/d3_item6.jpg) | D2와 같다. 오두막·밑동이 평지에 붙어 있다 | — |
| 7. 무결함 | 1 | 1 | [`d3_item7.jpg`](shots/d3_item7.jpg) | 흰 안개 띠와 검은 창(이제 하늘을 비춤)은 고쳐졌다. 남은 결함: 원경 산 사면이 매끈하고 침식 줄이 세로로 보인다([`d3_final_lake_1080p.jpg`](shots/d3_final_lake_1080p.jpg)). 산에 나무 실루엣이 없어 "숲 덮인 산"이 아니다. 위에서 본 카드 수관이 솔처럼 보이고, 관목 아틀라스의 흰 점이 남았다. 오두막은 CSG 형태다 | 지형(띠 제거) |
| **합계** | **10** | **12** | | 점수 기준 12점 도달. "사진으로 착각할 만한가" **아니오**(오두막 형태, 매끈한 산 사면, 물안개 없음) → (d) **미충족** | |

### (d) 정량 지표 (`scene_c/tools/compare_metrics.py`, 수정 없이 측정에만 사용)

| 이미지 | flat_frac | hf_energy | grad_kl ↓ | color_emd ↓ | lum_emd ↓ |
| --- | --- | --- | --- | --- | --- |
| 시안 | 0.035 | 0.521 | 0 | 0 | 0 |
| D2 근경(`d2_final_close_1080p.jpg`) | 0.007 | 0.117 | 0.412 | 0.049 | **0.136** |
| **D3 근경** | 0.018 | **0.126** | **0.356** | **0.038** | **0.136** |
| D2 플레이어 시점 | 0.010 | 0.111 | 0.443 | 0.048 | 0.144 |
| **D3 플레이어 시점** | 0.015 | **0.125** | **0.357** | **0.037** | **0.142** |

- 기울기 분포 거리 −14~19 %, 색 분포 거리 −21~23 %, 세부 에너지 +7~13 %로 시안 쪽으로 움직였다. 밝기 분포는 D2와 같다.
- 반복 중간(it05, 노출 1.3)에는 밝기 거리가 0.181까지 나빠졌다(화면이 어두움). 노출을 2.5로 올리고 하늘을 0.45배로 낮춰 되돌렸다.

## 스크린샷

- 항목별 비교 7장: [`shots/d3_item1.jpg`](shots/d3_item1.jpg) ~ [`shots/d3_item7.jpg`](shots/d3_item7.jpg)
- 최종(1920×1080): 시안 구도 [`d3_final_close_1080p.jpg`](shots/d3_final_close_1080p.jpg), 플레이어 시작 [`d3_final_player_1080p.jpg`](shots/d3_final_player_1080p.jpg), 호숫가 [`d3_final_lake_1080p.jpg`](shots/d3_final_lake_1080p.jpg), 전경 [`d3_final_overview_1080p.jpg`](shots/d3_final_overview_1080p.jpg), 숲 안 [`d3_final_forest_1080p.jpg`](shots/d3_final_forest_1080p.jpg)
- 창 모드 WASD 6컷: [`shots/d3_window_wasd.jpg`](shots/d3_window_wasd.jpg)

## 에이전트 루프

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| it01 | 오두막·길·고사리가 없고 땅이 모래색이다. 산이 톱니처럼 뾰족하다. 해가 봉우리 바로 뒤에 있다 | 장면 편집 실수 두 가지를 고쳤다. 식생 좌표를 옮기면서 오두막·호수·길·바위까지 +1536 옮겼고, 하층 식생 `min_height_m` 0.02가 평지 높이(0 m)보다 높았다. 능선 ×0.55, 열 침식 50회(36°), 방위 215° |
| it02 | 오두막·고사리가 돌아왔다. 봉우리가 회색 바위다(렌더러 절벽 전환이 35°부터 바위). 지형을 다시 만든 호출이 `--scene` 없이 돌아 저장소 루트에 써졌다(장면은 옛 하이트맵 + 새 배율 → 평지가 물에 잠김) | `cliff_slope_threshold` 0.6, 바위 규칙 55°, 잔능선 진폭 25 → 12, 시각 18.2·방위 220°, 미 산란 2e-5. 루트의 잘못 쓴 파일을 지우고 장면 폴더로 다시 생성했다 |
| it03 | 봉우리가 주황색으로 뭉개진다(해 가까이의 미 전방 산란) | 해를 봉우리에서 왼쪽 65°로(방위 252°), 미 산란 1.2e-5 |
| it04 | 봉우리 사면이 매끈한 원뿔이다(36° 열 침식이 깎아 냄) | 주봉 능선 0.36, 열 침식 15회(40°), 침식 250만 방울 |
| it05 | 호숫가 시점에서 가장자리 산맥의 능선이 톱니 같다. 전경 숲 바닥에 검은·주황 얼룩이 있다(4 m 캐노피 굴곡이 근경에도 들어감) | 가장자리 산맥 능선 0.15, 숲 바닥 노이즈 `bias` 1.1, 굴곡 규칙을 거리 창으로 나눔(260 m 안은 굴곡 없음) |
| it06(최종) | 화면이 시안보다 어둡다(`lum_emd` 0.181) | 노출 1.3 → 2.5, `sky_intensity` 0.45, 근경 매크로 색조 0.7 |

지형 생성은 회당 27~37초, MCP 캡처 세션은 회당 20~60초 GPU를 썼다.

## 사람이 손댄 지점

- **0건**. 레시피, 장면 값, 반복 판단, 측정을 모두 에이전트가 했다.
- (d) 채점은 에이전트 자기 채점이다. 특히 1번·4번(각 2점)은 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터를 만드는 Python 등)는 **0건**이다. D의 `fsutil` 평지와 보조 씬 마스크는 이번 장면에서 빠졌다(`terrain.generate`로 대체). D2 기준선 측정을 위해서만 D2 장면용 평지·마스크를 같은 방법으로 다시 만들었다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| D3 장면 파일 작성 | 에이전트의 텍스트 편집(D2 장면 복사 후 하늘·지형·식생 좌표 줄 수정, `terrain.generate` 응답의 `height_scale` 옮겨 적기) | `terrain.generate`는 파일만 만들고 장면의 `Terrain` 값은 바꾸지 않는다(막힌 곳 3) | 편집 |
| 하이트맵 확인 | 에이전트의 짧은 Python 읽기(평지 높이·수면 아래 칸 수) | 엔진에 높이장 조회 도구 없음 | 조회 |
| 문서용 이미지 | `scene_d/tools/make_shots_d3.py`(PIL) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 정량 지표 | `scene_c/tools/compare_metrics.py`(기존, 수정 없음) | 측정 전용 | 측정 |

## 막힌 곳과 남은 문제 (엔진 한계 / 에셋 한계)

1. **원경 산의 표면 (엔진 한계)**: 1~2 km 산 사면은 매크로 색·노멀만 받는다. 클립맵 원경 셀이 커서 매끈한 면과 세로 침식 줄로 읽히고, 산에 나무 실루엣이 없다. 시안의 "숲 덮인 산"에는 원경 식생(임포스터 산란)이나 원경 디테일이 필요하다. 7번 감점의 절반이 여기에 있다.
2. **물안개·연기 (엔진 한계)**: 높이 안개와 대기 원근은 있다. 시안의 호수 물안개, 오두막 옆 연기 기둥 같은 형태 있는 국소 안개는 없다. 5번이 여기서 막힌다(후속 ③).
3. **지형 값 옮기기 (작은 엔진 한계)**: `terrain.generate` 응답의 `height_scale`·`height_offset`을 장면에 손으로(에이전트 편집) 옮겨야 한다. 레시피를 바꿀 때마다 배율이 달라진다. 대상 엔티티를 받아 `Terrain`을 직접 갱신하는 옵션이 있으면 반복이 줄고 실수(it02)도 막힌다.
4. **오두막 (에셋 한계)**: CSG 레시피 오두막이라 처마·창틀·유리·데크가 없다. 창은 이제 하늘을 비추지만 틀이 없는 평면이다(후속 ② 에셋, ③ 창 재질).
5. **식생 아틀라스 (에셋 한계)**: D2와 같다(관목 아틀라스의 흰 점, 위에서 본 카드 수관).
6. **비용**: D3는 D2보다 프레임이 1.83 ms 느리다. 동적 하늘 LUT + 볼류메트릭 구름 + 4 km 클립맵 8단계와, 식생이 새 지형 위에 더 넓게 산란되는 비용이다. 프로파일 상위는 식생 G-Buffer 4.9 ms, 식생 그림자 4단 5.2 ms, 디퍼드 조명 0.9 ms, 지형 G-Buffer 0.6 ms다. 60 FPS 기준 안이지만 여유가 1.4 ms다.

## 후속 판단

- 점수 기준(12/14)에는 이번 ①로 닿았다. 남은 감점(대기 1, 무결함 1)과 "사진 착각 아니오"의 원인은 물안개·연기(③), 오두막 형태(②·③), 원경 산의 숲 표면(엔진 원경 식생)이다.
- 그래서 **②(오두막 대용 CC0 스캔·모듈, 노을 HDRI는 IBL 보조로만)와 ③(국소 안개 볼륨, 창 유리·실내 빛 재질)은 여전히 필요하다.** ①의 동적 하늘·생성 지형은 ②·③에서 그대로 바탕으로 쓴다. 원경 식생 산란은 ③과 함께 검토할 엔진 항목으로 남긴다.

## 검증

- 디버그 전체 시험 `scripts/build.ps1 -Preset windows-msvc-debug -Test`: 빌드 성공(경고는 서드파티 fastgltf/simdutf뿐), **744/744 통과**(2784초). 이후 바꾼 두 곳(MCP 도구 설명 문구, 시각 시험을 `test_pbr_time_of_day.cpp`로 분리)은 증분 빌드 성공 후 `yr_ai_bridge_tests "[terrain_tools],[tools_meta]"`(4건 373 단언), `yr_pbr_tests "[time_of_day],[atmosphere]"`(7건) 통과
- TS 스크립트 시험용 `sdk/ts/node_modules`는 `npm ci`로 설치했다(gitignore 대상)
- 수정 전 실패: 위 1단계 표(4개 시험 실행 파일 모두 실패 또는 컴파일 실패)
- 릴리스 빌드: `scripts/build.ps1 -Preset windows-msvc-release` 성공. MCP·측정은 이 빌드로 했다

## 파이프라인 (사람 손 없이 재현, 저장소 루트에서)

```powershell
# 0)~2) LOG_D와 같음: 릴리스 빌드, fetch_assets.ps1(rock_face 포함), veg_gen.py, import_assets.ps1
#       (D3 장면은 fsutil 평지·mask 단계가 필요 없다)
$D = "docs/experiments/prompt_to_scene/scene_d"
. .\scripts\vulkan_env.ps1
# 3) MCP: D 재질·오두막 메시 → D2 재질 → 지형 생성 → 최종 캡처 (모두 D3 장면을 로드한 세션)
foreach ($s in "build", "build_d2", "terrain_d3", "final_d3") {
  python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/$s.json" --scene "$D/forest_cabin_d3.yun.scene.json" --log "$D/out/${s}_stderr.log"
}
# 4) 측정: 창 모드 WASD, 1080p FPS, 문서 이미지
powershell -ExecutionPolicy Bypass -File $D/tools/window_walk_test.ps1 -Scene walktest_window_d3.yun.scene.json -OutName window_walk_d3
powershell -ExecutionPolicy Bypass -File $D/tools/bench.ps1 -Scene forest_cabin_d3.yun.scene.json
python -P $D/tools/make_shots_d3.py
```

## 판정

**점수 12/14(D2 10 → +2: 구도 +1, 조명 +1). 점수 기준 도달, 사진 착각 "아니오"라 (d)는 미충족.** ①(지형 생성 + 동적 하늘)이 원경·하늘 문제를 풀었다. 남은 문제는 ②·③이 겨냥하는 근경 에셋과 국소 대기다.

후속: 대안 ②(CC0 스캔 에셋 보강) 재시험은 [`LOG_D4.md`](LOG_D4.md)에 있다.
