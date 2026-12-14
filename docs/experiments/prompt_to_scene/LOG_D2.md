# 경로 D 재시험 로그 (D2): 재질 `alpha_mode`·UV 변환과 하늘 강도·노출 분리 후

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D.md`](LOG_D.md)(9/14). 장면 데이터·도구: [`scene_d/`](scene_d/).

## 결론 (한 줄)

D에서 막혔던 두 엔진 기능을 추가했다: 재질 `alpha_mode`·UV 변환, 하늘·IBL 강도와 노출의 분리. 같은 시안·같은 체크리스트로 경로 D를 다시 돌렸다. 사실감은 **10/14**(D 9/14에서 +1, 사진 착각 "아니오")로 기준 12점에 못 미친다.
B 카드 나무(솔송·가문비·오리나무)에 Poly Haven 스캔 잎·껍질을 입혔고, 판자·자갈의 텍스처 밀도를 맞췄으며, 하늘색과 지면 밝기를 따로 조절했다. 식생과 재질은 사진 쪽으로 확실히 움직였다. 그러나 남은 감점은 모두 **원경·하늘·대기**(HDRI 한 장이 산과 하늘을 함께 맡는 구조)와 오두막 형태에 있다. 이번 두 기능으로는 풀리지 않는다.
판정(오너와 합의한 기준): 12/14 미만이므로 **이 방식은 한계에 닿았다**. 개선 시도 2회(it01~it06, a2)를 끝으로 멈추고 [`IMPOSSIBLE.md`](IMPOSSIBLE.md)에 이유와 대안을 적었다.

## 1단계: 엔진 변경 (main 병합)

| 무엇 | 내용 |
| --- | --- |
| 재질 `alpha_mode` | `OPAQUE`/`MASK`/`BLEND`(glTF 호환, 대소문자 무시, 대문자로 씀). `.yun.mat.json`, `material.write`(MCP), `asset.import`의 `process.material_alpha_modes`, CLI `--alpha-mode <재질>=<모드>`에서 지정한다. `MASK`는 기본색 알파와 상관없이 불투명 경로(G-Buffer·그림자)로 가고, 컷오프는 문서 값 → glb 값 → 0.5 순이다 |
| 재질 UV 변환 | `uv_transform {offset, scale, rotation}`(glTF `KHR_texture_transform`과 같은 T·R·S). 런타임은 2×3 아핀으로 바꿔 G-Buffer·CSM 마스크·투명 전방·폴리지 G-Buffer·폴리지 그림자·임포스터 굽기 셰이더에 넘기고, 노멀맵 xy를 같은 변환으로 보정한다. 가져오기에서는 `process.material_uv_transforms`/`--uv-transform`이 UV와 탄젠트에 구워 넣는다. 구워 넣을 때는 공유 정점을 복사해 다른 재질의 UV를 건드리지 않는다. 로더의 `KHR_texture_transform` 굽기와는 겹치지 않는다(로더가 먼저 굽고, 재질 문서의 변환은 그 위에 곱해진다) |
| 알파 일관성 | `coverage_cutoff()` 하나로 메시 G-Buffer, CSM, 폴리지 G-Buffer(TAA 해시 알파 테스트 = 알파 투 커버리지 대용), 폴리지 그림자, 임포스터 굽기가 같은 컷오프를 쓴다. `BLEND`(투과 없음)는 폴리지 경로에서 0.5로 자른다 |
| 하늘·IBL 강도 | `SkyAtmosphere.sky_intensity`(보이는 하늘 배율), `sky_tint`(하늘 색조 RGB), `ibl_intensity`(환경광·반사 배율). 기본값 1 → 기존 장면과 결과가 같다. 노출(`PostProcessVolume.exposure_ev`)과 따로 움직인다. 디퍼드 배경·IBL, 투명 전방 IBL, 물 하늘 반사·환경광, 대기 하늘(동적·해석)에 모두 적용 |
| 회귀 시험 | `tests/unit/runtime/test_runtime_material_alpha_uv.cpp`(재질 문서 파싱, 메시 G-Buffer GPU, 폴리지 none/base/left/masked_right/mask/blend), `test_runtime_sky_ibl_intensity.cpp`(HDRI·절차 하늘에서 하늘·색조·IBL·노출 각각의 효과), 가져오기 시험(잎·껍질 같은 꼭짓점, π/2 회전, 탄젠트), MCP `material.write` 시험 |
| 수정 전 실패 확인 | main(342951c) 워크트리에 두 런타임 시험 파일만 넣어 빌드·실행: `test cases: 4 | 0 passed | 4 failed`(재질 파싱·G-Buffer·폴리지·하늘 모두 실패). 가져오기·MCP 시험은 새 API 필드를 쓰므로 수정 전에는 컴파일되지 않는다 |
| 문서 | `docs/architecture/02`(§6 알파·UV, 하늘·IBL), `03`(재질 알파 모드·UV 변환, 폴리지 핫스왑 주의, "하늘 밝기와 노출" 절), `05`(`material.write`, CLI, `asset.import` 처리 옵션). 스키마 `yun.mat.schema.json`·`yun.scene.schema.json`, `sdk/ts/yunreal.d.ts` |
| 알려진 한계 | RT GI의 하늘 조명(`rt_sky.slang`)은 `ibl_intensity`를 따르지 않는다(문서에 기록) |

검증: `scripts/build.ps1 -Preset windows-msvc-debug -Test` 결과는 아래 "검증".

## 2단계: 경로 D 재시험

### 기준 충족 여부 (D → D2)

| 기준 | D | **D2** | D2 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건. 엔진 작업 23:50~00:25(구현·회귀 시험), 재시험 00:25 받기 시작 → 00:47 엔진 가져오기 끝 → 00:49~00:57 룩 반복 6회 + 시도 2 → 00:58 최종 캡처 → 01:00 창 모드 WASD. 시작 23:45 → 최종 측정 01:56, 약 2시간 10분(디버그 전체 시험 대기 약 1시간 30분 포함). 장면 재시험 자체는 받기부터 창 모드 시험까지 약 35분 |
| (b) 걸어 다님 | 충족(창 모드) | **충족(창 모드 WASD)** | 아래 "(b) 창 모드 WASD" |
| (c) 60 FPS 초과 | 충족(13.7~14.4 ms) | **충족(13.4~13.7 ms)** | 1080p, 릴리스, `--no-validation`, 60/960프레임 벽시계 차 ÷ 900(`scene_d/tools/bench.ps1 -Scene forest_cabin_d2.yun.scene.json`). 유효 2회: **13.74 / 13.40 ms(73~75 FPS)**, GPU 평균 12.6~12.8 ms. 같은 세션에서 D 장면은 13.61 ms → 새 기능의 비용은 측정 오차 안. 첫 회(−10.17 ms)는 60프레임 실행이 셰이더 캐시 빌드(36.5초)를 포함해 버렸다 |
| (d) 사실감 | 9/14 | **10/14, 사진 착각 아니오** | 아래 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | 1080p 240프레임 헤드리스, `VK_LOADER_DEBUG=layer`: 로더 로그 `Insert instance layer "VK_LAYER_KHRONOS_validation"` 1줄, 엔진 보고 `"validation_errors":0,"validation_layer_active":true`, `Validation Error`/`VUID` 0줄. MCP 세션(검증 레이어 켬)의 `render.profile_frame`도 확인한 회차(D 재질 빌드, it01, 최종 캡처 2회) 모두 `validation_layer_active: true`, `validation_errors: 0` |

### (b) 창 모드 WASD

[`scene_d/tools/window_walk_test.ps1`](scene_d/tools/window_walk_test.ps1) `-Scene walktest_window_d2.yun.scene.json -OutName window_walk_d2`로 확인했다. 방법은 D와 같다(창 모드 1280×720, 검증 레이어 켬, `--bg-input` + `scripts/bg_input.ps1`, 사용자 입력 장치 미사용).

| 입력 | 위치 (x, z) | 로그 |
| --- | --- | --- |
| 시작 | (−1.00, −1.90) | `walk init pos=-1.00,1.66,-1.90 yaw=-95.0` |
| W 3초 | → (5.65, −1.32) | `keys=W`, 0.5초마다 1.1 m, `grounded=true` |
| D 1.5초 | → (5.35, 2.12) | `keys=D` |
| S 1.5초 | → (1.95, 1.82) | `keys=S` |
| A 1.5초 | → (2.24, −1.54) | `keys=A` |
| E 회전 + W 2.5초 | → (1.46, 4.05) | 회전한 방향으로 전진 |
| Esc | 정상 종료 | 강제 종료 없음 |

- 6컷: [`shots/d2_window_wasd.jpg`](shots/d2_window_wasd.jpg)
- 창 실행 stderr: `Validation`/`VUID` 0줄. 경고 1줄(`Terrain layer detail density 819.2 px/m is below 1024 px/m`, D와 같음)
- 헤드리스 `sim.step` 충돌 확인(`steps/walk.json`)은 D 결과를 그대로 쓴다. D2는 콜라이더·지형을 바꾸지 않았다.

### (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

항목마다 시안 | D | D2를 같은 앵글(`review_cam`, 시안 구도)로 잘라 나란히 놓은 시트 1장씩.

| 항목 | D | **D2** | 캡처 | D2 근거 |
| --- | --- | --- | --- | --- |
| 1. 구도·실루엣 | 1 | 1 | [`d2_item1.jpg`](shots/d2_item1.jpg) | 오두막·자갈길·전경 줄기·호수 틈의 배치는 그대로 대응. 산은 HDRI 사진이라 시안의 뾰족한 봉우리·시차가 없고, 오두막이 시안보다 멀고 작다 |
| 2. 재질 디테일 | 1 | **2** | [`d2_item2.jpg`](shots/d2_item2.jpg) | UV 변환으로 텍스처 밀도를 맞추자(판자 ×0.5, 함석 ×0.4, 자갈 ×0.3) 판자 줄·자갈 알갱이가 읽힌다. B 나무 줄기에 스캔 껍질(`bark_fir_scan`)이 붙었다. 함석 골은 여전히 약하고 창은 검은 면이다 |
| 3. 식생 | 2 | 2 | [`d2_item3.jpg`](shots/d2_item3.jpg) | 솔송·가문비 카드에 전나무 스캔 잔가지 아틀라스(`MASK` 0.45 + `uv_transform`으로 가지 하나씩 지정), 오리나무에 관목 스캔 잎. 절차 잎의 규칙적인 무늬가 사라졌다. 밀도는 D와 같다 |
| 4. 조명 | 1 | 1 | [`d2_item4.jpg`](shots/d2_item4.jpg) | 하늘은 살구빛(`sky_tint`), 하늘 0.6배·노출 +0.5로 숲이 밝아졌다(`lum_emd` 0.174 → 0.135). 그러나 시안의 분홍·주황 하늘 그라데이션, 낮은 해의 빛 번짐, 나무 꼭대기의 림라이트가 없다 |
| 5. 대기 | 1 | 1 | [`d2_item5.jpg`](shots/d2_item5.jpg) | 안개 높이 감쇠를 키워 물안개가 얇아지고 산이 더 드러났다. 그래도 물안개가 곧은 수평 띠이고, 산에 푸른 공기 원근이 없다(HDRI 색조가 산까지 물들인다) |
| 6. 접지 | 2 | 2 | [`d2_item6.jpg`](shots/d2_item6.jpg) | D와 같다. 밑동이 고사리·관목에 묻히고 접촉 그림자·AO가 있다 |
| 7. 무결함 | 1 | 1 | [`d2_item7.jpg`](shots/d2_item7.jpg) | 매끈한 원통 줄기와 절차 잎은 고쳐졌다. 남은 결함: 수평선의 곧은 흰 안개 띠(창 모드에서 더 뚜렷), 검은 창, 위에서 본 카드 수관이 솔처럼 보임([`d2_final_overview_1080p.jpg`](shots/d2_final_overview_1080p.jpg)), 관목 아틀라스의 꽃·씨앗 조각이 잎 사이에 흰 점으로 섞임 |
| **합계** | **9** | **10** | | 기준 12점 + 사진 착각 "예" → **미충족** |

### (d) 정량 지표 (`scene_c/tools/compare_metrics.py`, 수정 없이 측정에만 사용)

| 이미지 | flat_frac | hf_energy | grad_kl ↓ | color_emd ↓ | lum_emd ↓ |
| --- | --- | --- | --- | --- | --- |
| 시안 | 0.035 | 0.521 | 0 | 0 | 0 |
| D 근경(`d_final_close_1080p.jpg`) | 0.014 | 0.105 | 0.507 | **0.040** | 0.174 |
| **D2 근경** | 0.007 | **0.118** | **0.396** | 0.053 | **0.135** |
| D 플레이어 시점 | 0.014 | 0.099 | 0.545 | **0.040** | 0.181 |
| **D2 플레이어 시점** | 0.010 | **0.112** | **0.428** | 0.052 | **0.143** |

- D 값은 이번에 jpg로 다시 쟀다(LOG_D의 png 측정과 소수점 셋째 자리가 다르다).
- 세부 에너지 +12%, 기울기 분포 거리 −22%, 밝기 분포 거리 −21%로 시안 쪽으로 움직였다. 색 분포 거리는 30% 나빠졌다: 살구빛 색조가 시안의 푸른 산·초록 활엽까지 데우고, 오리나무 잎이 시안보다 연두색이다.

## 스크린샷

- 항목별 비교 7장: [`shots/d2_item1.jpg`](shots/d2_item1.jpg) ~ [`shots/d2_item7.jpg`](shots/d2_item7.jpg)
- 최종(1920×1080): 시안 구도 [`d2_final_close_1080p.jpg`](shots/d2_final_close_1080p.jpg), 플레이어 시작 [`d2_final_player_1080p.jpg`](shots/d2_final_player_1080p.jpg), 호숫가 [`d2_final_lake_1080p.jpg`](shots/d2_final_lake_1080p.jpg), 전경 [`d2_final_overview_1080p.jpg`](shots/d2_final_overview_1080p.jpg), 숲 안 [`d2_final_forest_1080p.jpg`](shots/d2_final_forest_1080p.jpg)
- 창 모드 WASD 6컷: [`shots/d2_window_wasd.jpg`](shots/d2_window_wasd.jpg)

## 이번에 새 엔진 기능으로 한 일

모두 장면 데이터(`forest_cabin_d2.yun.scene.json`)와 MCP `material.write`([`scene_d/steps/build_d2.json`](scene_d/steps/build_d2.json))로 했다. 가공 코드는 없다.

- **B 카드에 스캔 잎**: `FoliageSpecies.part_materials`로 B glb의 `needles`·`leaves`·`bark` 부분을 새 재질로 덮었다.
  - 솔송 `needles_hemlock_scan`: 알베도 = 엔진 가져오기가 알파 맵을 합쳐 만든 `assets/fir_b/fir_b_fir_tree_01_twig_basecolor.png`, `alpha_mode: MASK`, `alpha_cutoff: 0.45`, `uv_transform {offset [0.31, 0.40], scale [0.34, 0.39]}`(아틀라스 왼쪽 큰 가지 하나)
  - 가문비 `needles_spruce_scan`: 같은 아틀라스, `offset [0.635, 0.45]`, `scale [0.32, 0.38]`(오른쪽 큰 가지)
  - 오리나무 `alder_leaf_scan`: 관목 01 잎 아틀라스, `offset [0.2, 0]`, `scale [0.75, 0.83]`(나무껍질 띠와 노란 잎 열 제외), 거칠기 ×1.9
  - 줄기·가지 `bark_fir_scan`: 전나무 스캔 껍질, `scale [1, 1.4]`(가로세로 밀도 맞춤), `alpha_mode: OPAQUE`
- **텍스처 밀도**: 오두막 판자 ×0.5, 함석 ×0.4, 자갈 ×0.3 (`mesh.generate` 메시의 UV가 m당 1.5~2.8 반복이라 스캔 텍스처가 너무 잘게 깔려 뭉개졌다)
- **하늘·노출 분리**: `sky_intensity 0.6`, `sky_tint [1.0, 0.8, 0.76]`, `ibl_intensity 0.9`, `exposure_ev −0.25 → +0.5`. D에서는 노출을 올리면 HDRI 하늘이 하얗게 날아갔다. 이제 하늘은 어둡게 두고 지면만 올릴 수 있다.
- **시도 2(a2)**: 안개 밀도 0.0005 → 0.0012·높이 감쇠 0.02 → 0.12(얇은 물안개), 해 색 `[1.0, 0.64, 0.46]`, 색조를 조금 더 분홍 쪽으로. 띠가 얇아졌지만 점수는 같다.

## 에이전트 루프

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| it01 | 솔송에 진짜 바늘잎이 생김. 오리나무 잎이 희게 빛나고, 오두막이 붉고 납작함. 산이 주황색 | 오리나무 아틀라스 영역 축소·기본색 낮춤, 판자·함석·자갈 UV 배율, 기본색 조정, 색조 완화 |
| it02 | 판자 줄이 읽힘. 오리나무 여전히 흼, 바늘잎 가장자리 은빛 | 바늘잎 기본색, 오리나무 기본색 더 낮춤, IBL 0.9 |
| it03~it04 | 기본색·금속도·투과를 바꿔도 흰 기운이 거의 안 변함(차이 평균 0.06) → 원인은 거칠기: 관목 ARM의 거칠기 중앙값 0.48이라 밝은 하늘이 반사됨 | `roughness_factor` 2.0은 `material.write`에서 1로 잘림 → `scalars.roughness`로 1.5~1.9 배율 |
| it05 | 잎이 초록으로 돌아옴 | 자갈 기본색 낮춤, 색조 미세 조정(it06) |
| a2(최종) | 흰 안개 띠가 원경을 가림 | 안개 얇게, 해 색·색조를 노을 쪽으로 |

MCP 캡처 세션은 회당 20~30초 GPU를 썼다. 시도는 헌장 합의대로 2회(it01~it06 묶음, a2)에서 멈췄다.

## 사람이 손댄 지점

- **0건**. 아틀라스 영역 고르기, 재질 값, 반복 판단, 측정을 모두 에이전트가 했다.
- (d) 채점은 에이전트 자기 채점이다. 특히 2번(재질 2점)은 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터를 만드는 Python 등)는 **0건**이다. D의 목록(받기 `curl`, B 카드 `veg_gen.py` 재실행, `mcp_run.py`, 평지 `fsutil`)에 다음이 더해졌다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| D2 장면 파일 작성 | 에이전트의 텍스트 편집(D 장면을 복사해 `part_materials`·하늘·노출·안개 줄만 바꿈) | `scene.save`는 가능하지만, `scene.patch` 결과 JSON의 `settings`에 `environment_hdri`가 빠져 있어 저장하면 HDRI를 잃을 위험이 있었다(막힌 곳 4) | 편집 |
| 아틀라스 영역 고르기 | 아틀라스 미리보기 이미지(자홍 배경 합성, 저장소 밖) | 엔진에 텍스처 보기·좌표 고르기 도구가 없음 | 조회 |
| 문서용 이미지 | `scene_d/tools/make_shots_d2.py`(PIL) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 정량 지표 | `scene_c/tools/compare_metrics.py`(기존, 수정 없음) | 측정 전용 | 측정 |

## 막힌 곳과 남은 문제 (엔진 한계 / 에셋 한계)

1. **원경 = HDRI 한 장 (엔진 한계)**: 산과 하늘이 같은 사진이라 `sky_tint`가 산까지 물들고, 산에 공기 원근·시차가 없다. 시안의 "분홍 하늘 + 푸른 산"을 동시에 만들 수 없다. 1·4·5번이 여기서 막힌다. HDRI 하늘 영역만 고르는 마스크/수평선 그라데이션, 또는 지형 원경 + 동적 하늘 조합이 필요하다.
2. **수평선 흰 띠 (엔진 한계)**: 평평한 물 평면이 HDRI 수평선과 만나는 곳에 볼류메트릭 안개가 곧은 띠로 쌓인다. 호숫가 경사·먼 기슭 지형이 없어 생긴다(지형 생성·편집 MCP 도구 없음, D 막힌 곳 3 그대로). 국소 안개 볼륨이나 연기 같은 형태 있는 안개도 없다.
3. **오두막 형태 (에셋 한계)**: `mesh.generate` CSG 레시피 오두막이라 처마·창틀·유리·데크·난로 연통의 디테일이 없고 창이 검은 면이다. 맞는 CC0 오두막 스캔이 없다.
4. **작은 엔진 결함 (이번에 발견)**:
   - `material.write`가 `roughness_factor`를 [0, 1]로 자른다. 잎 거칠기를 텍스처보다 높이려면 `scalars.roughness`(배율)를 직접 써야 하고, 둘을 같이 주면 `roughness_factor`가 이긴다. 도구 설명에 없다.
   - `scene.patch` 결과 JSON의 `settings`에 `environment_hdri`가 없다. 라이브 씬 직렬화가 장면 설정을 다 싣지 않는 것으로 보인다(이번에는 `scene.save`를 쓰지 않아 영향 없음, 원인 미확인).
5. **에셋 아틀라스 품질 (에셋 한계)**: 관목 01 아틀라스에 꽃·씨앗 조각이 섞여 있어 UV 변환으로 완전히 빼지 못한다. 전나무 잔가지 한 장을 B 카드(1.6 × 1.05 m)에 늘이면 위에서 볼 때 솔처럼 보인다.

## 검증

- 디버그 전체 시험 `scripts/build.ps1 -Preset windows-msvc-debug -Test`: 빌드 성공. 시험은 백그라운드 실행 시간 제한(1시간)에 걸려 590/727에서 끊겼다(590개 모두 통과). 나머지를 `ctest --preset windows-msvc-debug --output-on-failure -I 591,727`로 이어 돌려 137/137 통과. **합계 727/727 통과**(D의 721개 + 새 시험 6개). 시험 시간이 길어진 것은 같은 GPU로 MCP 캡처를 함께 돌렸기 때문이다
- TS 스크립트 시험용 `sdk/ts/node_modules`는 D와 같이 `npm ci`로 설치했다(gitignore 대상)
- 수정 전 실패: 위 1단계 표(4/4 실패)
- 릴리스 빌드: `scripts/build.ps1 -Preset windows-msvc-release` 성공(경고 없음)

## 파이프라인 (사람 손 없이 재현, 저장소 루트에서)

```powershell
# 0)~2) LOG_D와 같음: 릴리스 빌드, fetch_assets.ps1, veg_gen.py, 평지 하이트맵, import_assets.ps1
$D = "docs/experiments/prompt_to_scene/scene_d"
. .\scripts\vulkan_env.ps1
# 3) MCP: 마스크 → D 재질·오두막 메시 → D2 재질(alpha_mode·uv_transform) → 최종 캡처
foreach ($s in "mask", "build", "build_d2", "final_d2") {
  python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/$s.json" --scene "$D/forest_cabin_d2.yun.scene.json" --log "$D/out/${s}_stderr.log"
}
# 4) 측정: 창 모드 WASD, 1080p FPS, 문서 이미지
powershell -ExecutionPolicy Bypass -File $D/tools/window_walk_test.ps1 -Scene walktest_window_d2.yun.scene.json -OutName window_walk_d2
powershell -ExecutionPolicy Bypass -File $D/tools/bench.ps1 -Scene forest_cabin_d2.yun.scene.json
python -P $D/tools/make_shots_d2.py
```

## 판정

**12/14 미만(10/14) → 이 방식(에셋 혼합 + 작은 엔진 기능)은 한계에 닿았다. 멈춘다.** 이유와 대안은 [`IMPOSSIBLE.md`](IMPOSSIBLE.md)의 "경로 D2" 절.
