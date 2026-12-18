# 경로 D 2.5단계 묶음3 (D11): 폭포 Flowmap + 2D 유체 빌보드 물보라 + FFT 바다 얕은 물·포말 마감

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D10.md`](LOG_D10.md)(14/14, MCP p50 12.49 ms). 비용 기록: [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md) 9절, 킬·보류한 접근: [`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md)("2.5단계 묶음3"). FFT 바다 쪽 기록: [`../fft_ocean/REPORT.md`](../fft_ocean/REPORT.md) 7절.

## 결론 (한 줄)

새 `Waterfall` 컴포넌트를 넣었다. 경로 시트에 Valve식 2위상 Flowmap 교차 블렌딩, 중력 가속 스트레치, Depth Fade 접촉 포말, 낙하 지점 포말 원판을 쓴다. 물보라는 엔진 코드 없이 기존 2D 유체 플립북 `VfxEffect` 레시피로 만들었다. FFT 바다는 포말 지속(`foam_decay_s`), 바람 따라 흰 물결(`whitecaps_from_wind`), RT 반사의 얕은 물 감쇠를 마감했다. D11은 D10의 북쪽 호숫가에 바위 노두 5개와 3.7 m 폭포, 물보라를 더한 장면이다.

- 폭포가 보이는 시점의 묶음 비용(p50): **+0.11 ms**(폭포 패스 0.038 ms + 물보라 그리기 +0.054 ms). 예산 +0.3~0.5 ms 안
- FFT 포말 지속(바다가 화면을 거의 덮는 시점, 별도 장면): **+0.18 ms**(첫 구현 +0.54 ms를 캐스케이드 2개·조건부 디타일 샘플로 줄임)
- 1080p p50: 출하 시점 **12.39 / 12.44 ms**(D10 같은 세션 12.49 / 12.48), 폭포 시점 10.07 ms. 기준 ≤16.67, 권장 ≤14.5 충족
- 검증 오류 0(레이어 로드 확인), D10 회귀 FLIP 0, 실사도 14/14 유지
- 기존 시험: Debug 전체 **777/778**. 실패 1건(`Terrain G-Buffer pass fits the 1080p budget`, GPU 시간 한도 2.0 ms)은 기준 커밋 26adab0 빌드도 이 PC에서 같은 값(2.0 ms 안팎)으로 실패하는 기존 문제다(아래 "회귀 시험")

(두 값은 플레이어 시점 / review_cam.)

## 목표와 가드레일 (요청 그대로)

| 가드레일 | 기준 | **D11** | 판정 |
| --- | --- | --- | --- |
| 묶음 예산 | +0.3~0.5 ms | 폭포 시점 p50 **+0.11 ms**(폭포 + 물보라), FFT 포말 지속 **+0.18 ms**(전체 화면 바다). 출하 시점은 폭포가 화면 밖이라 +0.00 ms(패스 0.006 ms) | 충족(예산 아래) |
| 1080p 프레임 | p50 ≤16.67 ms(권장 ≤14.5) | **12.39 / 12.44 ms**, 폭포 시점 10.07 ms | 충족(여유 4.2 ms) |
| 검증 오류 0 | | 검증 켠 폭포 시점 240 + 30프레임 `validation_errors: 0`, 레이어 삽입 줄 2개, VUID 0줄(아래 (e)) | 충족 |
| 실사도 | 14/14 하락 금지 | **14/14**(출하 시점 4개 FLIP ≤ 0.003) | 충족 |
| 기존 시험 | 통과 | Debug 전체 **777/778**, 엔진 경고 0. 실패 1건은 지형 GPU 시간 예산 시험으로, 기준 빌드(26adab0)도 같은 PC에서 같이 실패(번갈아 3회 중앙값 기준 2.005 ms, 새 빌드 2.009 ms, 한도 2.0 ms) | 충족(새 실패 0) |
| 회귀 FLIP | 새 기능을 켜지 않은 장면은 그대로 | 새 빌드 D10 vs 기존 빌드(26adab0) D10: **0**(4개 시점 모두 FLIP 0, SSIM 1) | 충족 |

## 기법별 판정

| 요청 기법 | 결과 | 근거 |
| --- | --- | --- |
| Flowmap 2-Phase 교차 블렌딩 (Valve / L4D2) | **채택** | 위상 둘이 반 주기 어긋나 삼각 가중으로 섞인다. 분산 보존 정규화로 섞인 구간의 대비를 지킨다. GPU 시험: 위상 리셋을 끼는 0.04 s 걸음 차이가 리셋 사이 걸음의 1.6배 아래 |
| 중력 가속 스트레치 | **채택** | 무늬 좌표 = 이동 시간(∫ v0/v ds), v = √(v0² + 2g·낙차). 아래로 갈수록 줄무늬가 v/v0배(발치에서 약 5배) 길어진다. [`d11_falls_stretch_compare.jpg`](shots/d11_falls_stretch_compare.jpg) |
| Depth Fade 포말 | **채택** | 장면 깊이(수면 포함)와의 간격이 `foam_depth_m` 안이면 포말, 8 cm 동안 교차선을 녹인다. GPU 시험: 바닥 접촉 띠가 1.15배 넘게 밝고, 바닥 뒤 픽셀은 그대로 |
| 낙하 지점 물보라 = 기존 2D 유체 빌보드 재활용 | **채택(엔진 변경 0)** | `VfxEffect` 레시피 [`vfx/waterfall_mist.yun.vfx.json`](scene_d/vfx/waterfall_mist.yun.vfx.json): 플립북 `smoke` 카드 12장 + `spray` 물방울 140개. 흰 물줄기 위에서는 대비가 작아 효과가 작다(남은 문제 2). [`d11_falls_mist_compare.jpg`](shots/d11_falls_mist_compare.jpg) |
| FFT `wind_speed` | **이미 있음 + 흰 물결 추가** | 바람→해상 상태는 `wave_spectrum: "jonswap"`이 이미 한다(fft_ocean REPORT). 이번에 흰 물결 면적을 Monahan 법칙으로 바람에 묶는 `whitecaps_from_wind`를 더했다. 첫 계수는 13 m/s에서 바다 전체가 우윳빛이라 1/4로 다시 맞췄다(IMPOSSIBLE) |
| 얕은 물 반사 감쇠 | **채택(RT 경로)** | SSR·프래그먼트는 이미 감쇠했다. RT 반사 복원 패스(`cs_rt_trace`)에도 같은 감쇠를 넣었다. GPU 시험: 수심 0.3 m 해저 위 RT 반사가 파도 1/8 반사에 가깝고(차이의 3배 < 원래 파도와의 차이) |
| 포말 누적/감쇠 | **채택** | FFT resolve가 캐스케이드별 Jacobian 최솟값을 `slope_div.y`에 쌓고 exp(−dt/`foam_decay_s`)로 되돌린다. GPU 시험: 4 s 감쇠가 즉시 포말보다 4/3배 넘게 많고, 0.15 s보다 많다. [`d11_ocean_foam_compare.jpg`](shots/d11_ocean_foam_compare.jpg) |

## 엔진 변경

자세한 설명은 [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md) 2절 "폭포 (`Waterfall`)"와 5절 먼바다 옵션에 있다.

1. **`Waterfall` 컴포넌트**: 스키마(`yun.scene.schema.json`), flecs 멤버(`yr.Waterfall`, 프리팹 상속), 장면 코덱·inspect 필터 `waterfall`. 런타임 `update_waterfall_render()`가 월드 변환을 적용해 `PbrPipeline::set_waterfalls`로 넘긴다(최대 8개).
2. **경로 리샘플**(`engine/render/pbr/src/waterfall_math.cpp`, `render::waterfall::build_rows`): Catmull-Rom 조밀 폴리라인 → 같은 호 길이 48줄, 줄마다 위치·접선·가로·법선, 낙차, 속력, 이동 시간 무늬 좌표, 반폭.
3. **폭포 패스**(`waterfall_pass.cpp`, `shaders/pbr/waterfall.slang`): 반투명 패스에서 수면 다음에 그린다. 정점 버퍼 없이 줄 스토리지 버퍼로 활 단면 시트(47×8칸)와 포말 원판을 그린다. 깊이 버퍼를 쓰지 않고 장면 깊이를 읽어 수동 깊이 시험을 한다. 사전 곱 알파. 태양 그림자는 같은 프레임 CSM(디퍼드 조명이 남긴 `last_csm`) 4탭 PCF. PSO는 처음 그릴 때 컴파일하므로 폭포 없는 장면은 비용 0, 비트 동일.
4. **FFT 포말 지속**(`water_fft.cpp`, `water_fft_resolve.slang`, `water_surface.slang` 바인딩 21): `WaterSurface.foam_decay_s`. 스펙트럼이 바뀌거나 시계가 0.25 s 넘게 뛰면 초기화. 수면 셰이더는 긴 캐스케이드 2개만, 디타일 사본은 섞이는 곳에서만 읽는다.
5. **바람 흰 물결**(`water_waves.cpp` `water::whitecap_threshold_shift`): `WaterSurface.whitecaps_from_wind`. 문턱 이동 = 0.0625 × log2(W(U)/W(8 m/s)), ±0.4. 끄면 비트 동일.
6. **RT 반사 얕은 물 감쇠**(`water_surface.slang` `cs_rt_trace`): `shallow_depth_m` > 0이면 복원한 수면점 아래 수심으로 파도를 줄인 뒤 법선을 쓴다.
7. **빌드**: `engine/ecs/CMakeLists.txt`에서 `scene_codec.cpp`에 `/bigobj`(Debug에서 Glaze 반영 컴포넌트가 늘어 COFF 섹션 수 초과 C1128).

## 장면 변경 (D10 → D11)

장면 [`forest_cabin_d11.yun.scene.json`](scene_d/forest_cabin_d11.yun.scene.json)은 [`scene_d/steps/scene_d11.json`](scene_d/steps/scene_d11.json)(MCP `scene.load` D10 → `scene.patch` 엔티티 7개 추가 → `scene.save`)으로 만들었다. 기존 엔티티는 바꾸지 않았다(인덱스 0~63 그대로).

| 엔티티 | 내용 | 이유 |
| --- | --- | --- |
| `falls_rock`(rock5, 위치 (12, 0.9, −23.5), 배율 3.5·5·3.5) | 북쪽 호숫가 노두 본체. 윗면이 판판하고 북쪽 면이 가파른 rock5를 세워 물이 넘는 턱으로 씀 | 경로 D 지형은 260 m 안에 절벽이 없다(지형 높이 0~5 m) |
| `falls_rock_b`·`_d`·`_e`(rock1·rock1·rock3) | 본체 옆·뒤·밑을 메워 떠 보이는 밑면과 물줄기 뒤 빈 곳을 가림 | 스캔 바위 한 덩이는 달걀형이라 밑이 떠 보였다 |
| `falls_rock_c`(rock3, 물속) | 낙하 지점 앞 물속 바위 | 접촉 포말·물보라가 닿을 곳 |
| `falls`(`Waterfall`) | 턱 (11.3, 3.6, −25.8)에서 북쪽으로 v0 1.8 m/s 포물선 낙하, 낙차 3.7 m, 폭 2.4 → 3.6 m, 줄무늬 0.3 m, 포말 원판 2.8 m | |
| `falls_mist`(`VfxEffect`, tier high) | 낙하 지점 수면의 물보라·안개 | 2D 유체 플립북 재활용 |

출하 시점(플레이어·review_cam·호수·오두막)에는 폭포가 화면 밖이다. 폭포 전용 시점은 캡처 도구의 `review_cam` 위치 덮어쓰기로 찍었다: 호수 위 정면 `falls` (7.5, 1.4, −38) 요 −160°, 옆 `falls_side` (22, 1.6, −31) 요 113°.

튜닝(폭포 정면 시점, 셰이더만 바꿔 재캡처, 임시 단계 파일은 커밋 안 함):

| 시도 | 바꾼 것 | 판단 |
| --- | --- | --- |
| t1 | 첫 값(줄무늬 0.45 m, 밀도 `(f − 0.25)·1.6`) | 흰 커튼. 포말 원판이 단단한 흰 타원(접촉 포말이 원판 전체에 켜짐) |
| t2 | 원판에서 접촉 포말 끔, 위 0.3 m 알파 시작, 가는 옥타브 추가 | 원판 해결. 여전히 균일한 흰 막 |
| t4 | 길쭉한 옥타브 비중 올림(둥근 옥타브 0.35 → 0.15), 밀도 대비 3.0, 얇은 곳 알파 0.15 | 물줄기·틈이 보임(채택 방향). 너무 투명 |
| t5 | 밀도 중심 +0.18, 시작 0.5 m | 채택. 물줄기 사이로 뒤 바위가 비침 |
| t6~t8 | 물보라 카드 크기 2.5~5 m(플립북 연기가 카드 가운데만 차지), 알파 0.28 → 0.4 | 빨간색 디버그 레시피로 그려지는 위치를 먼저 확인 |
| t9~t10 | 노두를 0.7 m 낮추고 밑을 바위 2개로 메움 | 떠 보이던 밑면 해결 |

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, D10과 번갈아 3회, 설정 [`../perf_budget/steps/bench_pathd_d11.json`](../perf_budget/steps/bench_pathd_d11.json), 배경 GPU 0%):

| 앵글 | D10 회차별 p50 (ms) | D10 중앙값 | D11 회차별 p50 (ms) | **D11 중앙값** | GPU D10 → D11 |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 12.49 / 12.49 / 12.43 | 12.49 | 12.43 / 12.39 / 12.37 | **12.39** | 11.22 → 11.17 |
| review_cam | 12.48 / 12.50 / 12.41 | 12.48 | 12.46 / 12.44 / 12.33 | **12.44** | 11.31 → 11.19 |

- 출하 시점에서 폭포는 화면 밖이다. `pbr_waterfall` 패스는 0.006 ms(시트·원판 2드로, 754삼각형, 수동 깊이 시험에서 모두 버림), 물보라 시뮬레이션 +0.001 ms, 그리기 +0.004 ms다. 그 밖 패스는 `foliage_shadow_0` −0.14, `pbr_deferred_lighting` +0.06~0.09 ms 등 ±0.14 ms 안에서 움직였고 합은 −0.05~−0.10 ms다. 묶음이 출하 시점을 느리게 하지 않았다.

**폭포 시점 분해**([`../perf_budget/steps/bench_d11_split.json`](../perf_budget/steps/bench_d11_split.json), `falls` 시점, D11에서 하나씩 끔, 번갈아 3회 중앙값, ms):

| 변형 | p50 | GPU | `pbr_waterfall` | `vfx_effects_draw` | 몫 |
| --- | --- | --- | --- | --- | --- |
| D11(전부 켬) | 10.07 | 9.18 | 0.038 | 0.064 | |
| 폭포 끔 | 10.02 | 9.14 | 0 | 0.064 | 폭포 p50 **+0.05**, 패스 0.038 |
| 물보라 끔 | 9.99 | 8.91 | 0.038 | 0.010 | 물보라 p50 **+0.08**, 그리기 +0.054 |
| 둘 다 끔 | 9.96 | 8.88 | 0 | 0.010 | 합 p50 **+0.11** |

- 물보라 그리기 0.054 ms는 화면의 큰 카드(2.5~5 m) 겹침 비용이다. 시뮬레이션은 +0.001 ms.
- FFT 포말 지속 비용은 [`../fft_ocean/REPORT.md`](../fft_ocean/REPORT.md) 7절(전체 화면 바다 +0.18 ms).

## 화질 (FLIP)

- 캡처 조건은 D10과 같다. 바람을 끄고, 시점마다 새 플레이어를 띄워 48프레임째를 찍었다(1920×1080, [`scene_d/tools/capture_views.py`](scene_d/tools/capture_views.py)). 비교 단계: [`../perf_budget/steps/cmp_d11.json`](../perf_budget/steps/cmp_d11.json).
- **회귀**: 새 빌드로 찍은 D10과 기존 빌드(26adab0, 임시 작업 트리 릴리스 빌드)의 D10은 review_cam·플레이어·호수·오두막 모두 FLIP 0, SSIM 1이다. 폭포·포말 지속·바람 흰 물결을 쓰지 않는 장면은 비트 단위로 같다.
- **D11 vs D10**

| 시점 | FLIP 평균 | SSIM | 바뀐 곳 |
| --- | --- | --- | --- |
| review_cam | 0.0030 | 0.9993 | 굴뚝 연기 입자 배치 |
| 플레이어 시점 | 0.0026 | 0.9993 | 같음 |
| 호수 | 0 | 1 | 없음 |
| 오두막 | 0.0010 | 0.9997 | 굴뚝 연기 입자 배치 |

- 굴뚝 연기가 바뀐 것은 `VfxEffect`가 하나 늘어 입자 슬롯 배치·난수 순서가 달라졌기 때문이다(연기 덩어리 위치만 다름, 밀도·색 같음). 폭포·노두는 출하 시점 4개 어디에도 보이지 않는다.

## (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

출하 시점 4개는 D10과 사실상 같다(위 FLIP). 비교 이미지: [`d11_review_cam_compare.jpg`](shots/d11_review_cam_compare.jpg). 폭포 시점(새 포트폴리오 컷): [`d11_falls_1080p.jpg`](shots/d11_falls_1080p.jpg), [`d11_falls_side_1080p.jpg`](shots/d11_falls_side_1080p.jpg), 스트레치 비교 [`d11_falls_stretch_compare.jpg`](shots/d11_falls_stretch_compare.jpg), 물보라 비교 [`d11_falls_mist_compare.jpg`](shots/d11_falls_mist_compare.jpg). FFT 바다: [`d11_ocean_foam_compare.jpg`](shots/d11_ocean_foam_compare.jpg).

| 항목 | D10 | **D11** | D11 근거 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | 출하 시점 같다 |
| 2. 재질 디테일 | 2 | 2 | 같다 |
| 3. 식생 | 2 | 2 | 같다 |
| 4. 조명 | 2 | 2 | 같다 |
| 5. 대기 | 2 | 2 | 굴뚝 연기 덩어리 위치만 다르다 |
| 6. 접지 | 2 | 2 | 같다 |
| 7. 무결함 | 2 | 2 | 같다. 폭포 시점에서도 물줄기 가장자리 계단·위상 리셋 튐·깊이 싸움은 보이지 않는다 |
| **합계** | **14** | **14** | |

폭포 시점 자체 평가(점수에 넣지 않음): 물줄기가 줄무늬·틈·투명한 가장자리로 갈라지고 아래로 갈수록 길게 늘어나며, 턱 근처는 투명하고 아래는 하얗다. 약점은 셋이다. 노두가 둥근 스캔 바위라 절벽보다 큰 바위 더미로 보인다. 물줄기가 수면 반사(SSR)에 비치지 않는다. 해 질 녘 정면광이라 물줄기가 주황빛으로 밝다.

**"사진으로 착각할 만한가": 아니오.** 헌장 (d)는 여전히 미충족으로 적는다(D8부터 같은 항목).

## 기준 충족 여부 (D10 → D11)

| 기준 | D10 | **D11** | D11 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건 |
| (b) 걸어 다님 | 충족(변경 없음) | **충족** | 노두 바위 5개는 메시 렌더러만 있다(충돌체 없음, 기존 바위와 같음). 폭포는 시각 요소다 |
| (c) 60 FPS 초과 | 충족(12.49 ms) | **충족(MCP p50 12.39 ms, 약 81 FPS)** | 위 "프레임 시간" |
| (d) 사실감 | 14/14 | **14/14, 사진 착각 아니오** | 위 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 D11 폭포 시점 1080p 240 + 30프레임(MCP, 검증 켬). 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스), VUID 0줄, `validation_errors: 0` 두 번 |

## 회귀 시험

- `tests/unit/pbr/test_pbr_waterfall.cpp`(새 파일)
  - CPU: 줄 수·낙차·속력 √(v0² + 2gh)·반폭·프레임 방향, 무늬 좌표 비율(턱 ≈ 1, 발치 = v0/v), `stretch` 0이면 무늬 좌표 = 호 길이, 곡선 경로 단위 프레임, 퇴화·NaN 경로는 줄 없음.
  - GPU(표준·Reversed-Z): 시트 안쪽 80% 넘게 덮음, 바깥 열 불변, 결정성, 움직임, 위상 리셋 걸음 < 리셋 사이 걸음 × 1.6, 발치 세로 거칠기(stretch 1) < stretch 0 × 0.6, 폭포 제거 시 비트 동일, 드로 수.
  - GPU: 바닥 접촉 띠 포말 1.15배 초과, 높은 띠 불변, 바닥 뒤 픽셀 불변, 포말 원판이 바닥을 5% 넘게 밝힘(먼 곳 불변), 검증 오류 0.
- `tests/unit/pbr/test_pbr_water_foam_persist.cpp`(새 파일): 포말 지속(위 표), 끄면 비트 동일, Gerstner는 무시. 바람 흰 물결: CPU 문턱 이동(8 m/s 0, 단조, ±0.4 클램프, NaN 유한), GPU 8 m/s 켬 = 끔 비트 동일, 흰 물결 픽셀 4 m/s < 8 m/s, 14 m/s > 8 m/s × 1.25.
- `tests/unit/rt_gi/test_rt_gi_water.cpp`: RT 반사 얕은 물 감쇠(위 표).
- `tests/unit/core_ecs/test_foliage_component.cpp`: `Waterfall` 장면 코덱 왕복, inspect 필터, flecs 스키마, `yun.scene.schema.json`이 `Waterfall`과 `WaterSurface` 새 필드를 나열하는지.
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **777/778**(D10 771 + 새 시험 7: 폭포 3, 포말 지속·흰 물결 2, RT 얕은 물 1, ECS 1), 엔진 코드 경고 0(`/W4 /WX`). 새 작업 트리라 `sdk/ts`에서 `npm ci`를 먼저 돌렸다. 한 번에 돌리면 도구 시간 제한(30분)에 걸려 1~480번은 `build.ps1 -Test`, 481~778번은 같은 빌드에서 `ctest -I 481,778`로 이어 돌렸다.
  - 실패 1건 `Runtime: Terrain G-Buffer pass fits the 1080p budget on a discrete GPU`: 수평선 시점 + 타일 반복 완화의 `terrain_gbuffer`가 2.01~2.04 ms로 한도 2.0 ms를 조금 넘는다. 이 묶음은 지형 패스·셰이더를 바꾸지 않았다. 확인하려고 기준 커밋 26adab0의 Debug `yr_runtime_tests`를 따로 빌드해 같은 시험을 새 빌드와 번갈아 3회 돌렸다: 기준 2.030 / 1.972 / 2.005 ms(3회 모두 실패), 새 빌드 2.009 / 1.997 / 2.035 ms(3회 모두 실패). 기준에서도 실패하는 기존 문제다(D10의 젖음이 이 패스에 +0.11 ms를 더해 한도에 붙었고, 이 PC의 GPU 상태에 따라 넘는다. 예전 기록: [`../exp_b_hitch_and_asset_mcp/REPORT.md`](../exp_b_hitch_and_asset_mcp/REPORT.md)). 남은 문제 7.

## 빌드 문제 원인 규명: 공용 ccache가 다른 작업 트리의 헤더 경로를 의존성으로 남김

D10 "남은 문제" 5(릴리스만 시작 시 접근 위반, 원인 미확정)와 같은 증상이 이번에도 났다. `PbrWaterData`·`PbrPipeline::Impl`·`SceneComponents` 헤더를 바꾼 뒤 증분 릴리스 빌드의 플레이어가 출력 한 줄 없이 `VCRUNTIME140.dll`에서 0xC0000005로 죽었고, 릴리스 `yr_pbr_tests`도 물을 그리는 시험마다 죽었다. 원인을 확인했다.

1. `ninja -t deps`로 본 릴리스 오브젝트 1280개 중 1273개의 헤더 의존성이 **다른 작업 트리**(`stage25-b2-rock-wet` 2594줄, `exp-ff-rig`, `trumpetfish`, `mizuchi` 등)의 헤더를 가리켰다. 예: `pbr_pipeline_init.cpp.obj`의 의존성은 `../../../stage25-b2-rock-wet/engine/render/pbr/src/pbr_internal.hpp`다.
2. `cmake/BuildCache.cmake`는 작업 트리마다 `CCACHE_BASEDIR`을 자기 루트로, `CCACHE_NOHASHDIR=1`로 둬 다른 작업 트리가 컴파일한 오브젝트를 재사용한다. 캐시 적중 때 ccache는 처음 컴파일한 작업 트리의 `/showIncludes` 출력(절대 경로)을 그대로 재생하고, ninja는 그 경로를 의존성으로 기록한다.
3. 그래서 이 작업 트리의 헤더를 고쳐도 ninja는 그 오브젝트를 다시 컴파일하지 않는다(헤더 07:48 수정, 오브젝트 07:41, 재빌드 0건). 오브젝트마다 `Impl` 배치가 달라져 죽었다. `build.ps1`의 "의존성 유실(#deps 0)" 검사는 의존성이 있긴 하므로 잡지 못한다.
4. 캐시 적중 오브젝트의 내용 자체는 맞다(ccache 매니페스트는 base_dir 상대 경로로 이 작업 트리의 헤더 내용을 비교). 그래서 클린 빌드(`-Clean`)로 풀린다. 이번에도 클린 빌드 뒤 릴리스 플레이어·시험이 모두 정상이었다.

이 문제의 근본 수정(ccache 재생 출력의 경로 바꾸기 또는 다른 작업 트리 경로 의존성 감지)은 빌드 인프라 작업이라 이번 묶음에서 하지 않았다("남은 문제" 4).

덧붙여, Catch2를 `-s`(성공한 단언도 출력)로 돌리면 큰 `std::vector<u8>` 비교(`hdr ==`)를 문자열로 만들다가 기존 시험(`Switching Gerstner -> FFT ...`)까지 실패·접근 위반이 난다. 렌더링 비결정성이 아니라 시험 출력 문제다. `-s` 없이는 매번 통과한다.

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release   # 헤더를 바꿨으면 -Clean
# 에셋 준비(LOG_D4 "파이프라인") + D10 장면 생성(LOG_D10 재현)
. .\scripts\vulkan_env.ps1
$D = "docs/experiments/prompt_to_scene/scene_d"
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_d11.json" --scene "$D/forest_cabin_d10.yun.scene.json" --log "$D/out/scene_d11_stderr.log"
# MCP 측정(D10과 번갈아 3회), 폭포 시점 분해(3회), FFT 포말 지속(3회)
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_pathd_d11.json --runs 3
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_d11_split.json --runs 3
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/fft_ocean/steps/bench_b3.json --runs 3
# 캡처(폴더 docs/experiments/perf_budget/out/cap11 에 base_d10/ d10/ d11/ d11_stretch0/ d11_nomist/)
python -P "$D/tools/capture_views.py" --scene "$PWD/$D/forest_cabin_d11.yun.scene.json" --out docs/experiments/perf_budget/out/cap11/d11
#   폭포 시점: --views falls,falls_side --view-json <{"falls": ["review_cam", {"position": [7.5, 1.4, -38], "rotation_euler_deg": [4, -160, 0]}], "falls_side": ["review_cam", {"position": [22, 1.6, -31], "rotation_euler_deg": [3, 113, 0]}]}>
#   스트레치 0 / 물보라 끔: --patch <[{"op": "replace", "path": "/entities/69/components/Waterfall/stretch", "value": 0}]> / <.../entities/70/components/VfxEffect/enabled false>
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/perf_budget/steps/cmp_d11.json --scene "$D/forest_cabin_d10.yun.scene.json"
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/fft_ocean/steps/capture_b3.json --scene docs/experiments/fft_ocean/ocean_after.yun.scene.json
# 문서 이미지
python -P "$D/tools/make_shots_d11.py" docs/experiments/perf_budget/out/cap11 docs/experiments/fft_ocean/out/b3
```

## 사람이 손댄 지점

- **0건**. 진단, 기능 설계·구현·시험, 장면 패치, 측정, 채점을 모두 에이전트가 했다.
- 폭포 위치(경로 D에 절벽이 없어 호숫가에 바위 노두를 쌓음)와 (d) 채점은 에이전트 판단이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. D11 장면은 MCP `scene.patch`로, 물보라는 VFX 레시피 JSON으로 만들었다. 단계 파일 [`scene_d11.json`](scene_d/steps/scene_d11.json)은 튜닝 값(턱 위치, 포물선 경로 점)을 바꿔 다시 만들 수 있게 임시 스크립트로 썼다(내용은 MCP 호출 목록 그대로, 포물선 점은 x = v0·t, y = −g·t²/2).

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 폭포 위치 고르기 | 임시 스크립트(지형 r16 높이 표, 바위 glb 윗면 높이 표) | 엔진에 지형 단면·메시 높이 조회 MCP 도구가 없음. 장면 데이터는 만들지 않음 | 측정 |
| 튜닝·비교 캡처 | [`capture_views.py`](scene_d/tools/capture_views.py)(시점·패치별 새 플레이어로 MCP 캡처) | 패치 변형을 여러 시점에서 찍는 엔진 편집 도구가 없음 | 측정 |
| 회귀 기준 빌드 | 임시 git 작업 트리(26adab0)에 릴리스 플레이어 복사, 공용 ccache | 기존 빌드로 같은 장면을 찍기 위함. 측정 후 삭제 | 측정 |
| 측정 | `cheap_fake_rendering/tools/mcp_bench.py`(기존) | 측정 전용 | 측정 |
| 문서용 이미지 | [`scene_d/tools/make_shots_d11.py`](scene_d/tools/make_shots_d11.py)(PIL, 나란히 붙이기·자르기) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |

## 남은 문제

1. **경로 D에는 자연 절벽이 없다.** 폭포는 호숫가에 스캔 바위 5개를 쌓은 노두에서 떨어진다. 둥근 바위라 절벽 폭포보다 "바위 더미 위 샘"에 가깝다. 지형 절벽(하이트맵 계단)이나 절벽 메시가 있으면 같은 컴포넌트로 더 큰 폭포를 놓을 수 있다.
2. **물보라 효과가 작다.** 흰 물줄기 앞에서 흰 안개 카드는 대비가 작고, 플립북 연기가 카드 가운데만 차지해 카드를 크게 키워야 했다(그리기 0.054 ms). 물보라 전용 플립북(낮게 퍼지는 안개, `source: "mist"`)이 있으면 카드 수·크기를 줄일 수 있다.
3. **폭포가 수면 반사에 비치지 않고, 속도 버퍼를 쓰지 않는다.** 수면 SSR 다음에 그려서 호수에 물줄기가 비치지 않는다. TAA는 바닥 속도로 재투영해 빠른 발치 줄무늬가 세로로 조금 번진다(정지 캡처에서는 오히려 운동감으로 보임).
4. **공용 ccache의 다른 작업 트리 의존성(빌드 인프라).** 위 "빌드 문제 원인 규명". 헤더 구조체를 바꾸는 작업은 지금은 `build.ps1 -Clean`이 필요하다. 근본 수정 후보: ccache를 감싸 `/showIncludes` 출력의 다른 작업 트리 접두어를 이 작업 트리로 바꾸는 런처, 또는 `build.ps1`이 `ninja -t deps`에서 저장소 밖 작업 트리 경로를 찾으면 경고하고 클린 빌드.
5. **바람 흰 물결 계수는 한 장면에서 맞췄다.** 문턱 이동 0.0625/배는 `fft_ocean` 장면(JONSWAP, choppiness 0.8, 기준 문턱 0.15)의 스윕 기준이다. 파도 가파름이 많이 다른 바다에서는 `crest_foam_threshold`를 다시 맞춰야 한다.
6. **"사진 착각" 미충족**(D8부터 같은 항목: 안개 가닥 모양, 오두막 형태).
7. **지형 G-Buffer 예산 시험이 기준 커밋에서도 실패한다.** 위 "회귀 시험". D10 젖음 이후 Debug 시험의 수평선 + 타일 반복 완화 시점이 2.0 ms 한도에 붙어 있다. 한도를 D10 비용만큼 올리거나 젖음 패치 노이즈를 싸게 하는 것이 후보다(이 묶음 범위 밖).
