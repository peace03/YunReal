# 경로 D 로그: 혼합 (B 카드 식생 + C CC0 스캔), 엔진 가져오기·MCP만으로 조립

헌장: [`CHARTER.md`](CHARTER.md). 앞 경로: [`LOG_A.md`](LOG_A.md), [`LOG_B.md`](LOG_B.md), [`LOG_C.md`](LOG_C.md). 장면 데이터·도구: [`scene_d/`](scene_d/).
후속 재시험(재질 `alpha_mode`·UV 변환, 하늘 강도·노출 분리 후): [`LOG_D2.md`](LOG_D2.md).

## 결론 (한 줄)

경로 B의 카드 식생(솔송·가문비·오리나무)과 경로 C의 Poly Haven CC0 스캔(전나무·고사리·쐐기풀·관목·바위·지면·판자·함석·**HDRI**)을 섞었다. 스캔 가공은 전부 엔진 `yunreal_cli asset import`로 했다. 그 결과 사실감은 **9/14로 C와 같다**. 다만 숲 밀도·하층 식생·호수와 산 원경이 시안에 가장 가까워졌다(정량 지표 4개 중 3개가 C보다 시안 쪽, 밝기 분포만 나빠짐).
(a)(b)(c)(e)는 충족이다. 특히 **(b)는 처음으로 창 모드 WASD까지 확인**했다. (d)는 여전히 미충족이다(12점·"사진 착각" 기준 미달).
**우회 가공 코드는 0건**이다. C의 Python 전처리(`process_assets.py`)가 하던 일을 모두 엔진 가져오기 옵션으로 했다. 엔진 소스 변경은 1건으로, 릴리스 빌드를 막던 경고 C4723의 최소 수정이다.

## 기준 충족 여부 (A·B·C·D)

| 기준 | A | B | C | **D** | D 근거 |
| --- | --- | --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | 충족 | 충족 | **충족** | 사람 개입 0건. 시작 20:52, 받기 끝 20:59(597 MB), 엔진 가져오기 21:03~21:09, 룩 반복 it01~it03(21:10~21:15), 창 모드 시험 21:16. 장면 완성까지 약 25분. 디버그 전체 시험(약 50분)을 기다린 뒤 it04·최종 캡처 22:25. 엔진 수정 1건의 릴리스 재빌드 포함 |
| (b) 걸어 다님 | 헤드리스만 | 헤드리스만 | 헤드리스만 | **충족(창 모드 WASD 확인)** | 아래 "(b) 창 모드 WASD". 헤드리스 `sim.step`도 함께 확인: 오두막 쪽은 9초 걷다 벽(x 7.08 = 벽 7.4 − 반지름 0.3)에서 멈추고, 나무 쪽은 줄기 캡슐에 닿아 0.67 m 옆으로 미끄러진 뒤 계속 걷는다 |
| (c) 60 FPS 초과 | 충족(약 7 ms) | 경계(14.4 ms 중앙값) | 충족(14.4~15.5 ms) | **충족(13.1~14.4 ms)** | 1080p, 릴리스, `--no-validation`, 60/960프레임 벽시계 차 ÷ 900. it03 룩 두 번: 13.08 / 13.55 ms(74~76 FPS). 최종(it04) 룩 두 번: **13.71 / 14.44 ms(69~73 FPS)**, GPU 평균 12.3~12.8 ms. MCP `render.profile_frame`: GPU 11.9~12.2 ms |
| (d) 사실감 | 6/14 | 7/14 | 9/14 | **9/14, 사진 착각 아니오** | 아래 채점표. 비교 [`shots/d_compare_concept_A_C_D.jpg`](shots/d_compare_concept_A_C_D.jpg) |
| (e) 검증 오류 0 | 충족 | 충족 | 충족 | **충족(레이어 로드 확인)** | 1080p 240프레임 헤드리스, `VK_LOADER_DEBUG=layer`: 로더 로그에 `Insert instance layer … VK_LAYER_KHRONOS_validation` 1줄, 엔진 보고 `"validation_layer_active":true,"validation_errors":0`, `Validation Error`/`VUID` 0줄. MCP 빌드·최종 캡처 세션(검증 레이어 켬)의 `render.profile_frame`도 `validation_layer_active: true`, `validation_errors: 0`. `scripts/check_validation_layer.ps1` 결과는 아래 "막힌 곳" 4 |

### (b) 창 모드 WASD

[`scene_d/tools/window_walk_test.ps1`](scene_d/tools/window_walk_test.ps1)로 검증했다.
- 실행: 플레이어를 **창 모드**(1280×720, 헤드리스 아님, 검증 레이어 켬)로 띄우고 `--bg-input`을 준다. 키는 엔진의 백그라운드 입력 경로 `scripts/bg_input.ps1`(창에 `WM_APP` 키 메시지)로 보낸다. 사용자의 실제 키보드·마우스·포커스는 쓰지 않는다.
- 증거: `scripts/bg_external.ps1 win-capture`로 창 화면을 찍었다. 걷기 스크립트(`scene_d/scripts/fp_walker.ts`)는 키를 누르는 동안 0.5초마다 `walk t=.. keys=.. pos=..`를 남긴다.

| 입력 | 위치 (x, z) | 로그 |
| --- | --- | --- |
| 시작 | (−1.00, −1.90) | `walk init pos=-1.00,1.66,-1.90 yaw=-95.0` |
| W 3초 | → (5.68, −1.32) | `keys=W`, 0.5초마다 1.1 m(초당 2.2 m), `grounded=true` |
| D 1.5초 | → (5.39, 2.01) | `keys=D`, 오른쪽(+z) |
| S 1.5초 | → (2.07, 1.72) | `keys=S`, 뒤(−x) |
| A 1.5초 | → (2.37, −1.68) | `keys=A`, 왼쪽(−z) |
| E 회전 1초 + W 2.5초 | → (1.74, 3.82) | 회전한 방향으로 전진 |
| Esc | 정상 종료 | 강제 종료 없음 |

- 스크린샷 6장 시트: [`shots/d_window_wasd.jpg`](shots/d_window_wasd.jpg)
- 창 실행 stderr: `Validation`/`VUID` 줄 없음. 경고는 1줄(`Terrain layer detail density 819.2 px/m is below 1024 px/m`, 품질 안내)뿐이다.
- 이번 창 실행에서는 레이어 로드 여부를 따로 기록하지 않았다. (e) 판정은 위 헤드리스 로더 로그 기준이다.

### (d) 사실감 채점 (시안 대비, 에이전트 채점, 오너 재검토 대상)

| 항목 | A | B | C | **D** | D 메모 |
| --- | --- | --- | --- | --- | --- |
| 1. 구도·실루엣 | 1 | 1 | 1 | 1 | 오른쪽 오두막, 가운데 자갈길, 왼쪽 전경 굵은 줄기와 늘어진 가지, 가지 사이의 호수·산까지 대응. 산이 HDRI 사진이라 시차 없이 가깝고 흐릿하며, 시안의 뾰족한 봉우리가 아니다 |
| 2. 재질 디테일 | 1 | 1 | 2 | 1 | 판자·함석·자갈은 C와 같은 스캔 텍스처다. 그러나 이번 구도·조명(그늘, 어두운 기본색)에서는 판자결이 거의 안 읽히고, 자갈길이 매끈한 흙길처럼 보인다. 창은 검은 평면이다 |
| 3. 식생 | 0 | 1 | 1 | **2** | 네 경로 중 처음으로 시안의 밀도에 닿았다. 솔송·가문비(B 카드)와 전나무(C 스캔)가 빽빽하고, 오른쪽에 오리나무 활엽, 바닥에 고사리·쐐기풀·관목(C 스캔)이 겹친다. 결함은 7번에서 깎았다 |
| 4. 조명 | 1 | 1 | 1 | 1 | HDRI가 IBL·반사를 맡아 물·잎의 환경광이 자연스럽다. 하늘이 시안의 분홍·살구빛이 아니라 희고, 낮은 해의 빛 번짐이 약하다 |
| 5. 대기 | 1 | 1 | 1 | 1 | 산 아래 물안개 띠와 굴뚝 연기가 있다. 호숫가 컷은 사진에 가깝다([`shots/d_final_lake_1080p.jpg`](shots/d_final_lake_1080p.jpg)). 시안 구도에서는 안개 띠가 흰 수평 띠로 뭉친다 |
| 6. 접지 | 1 | 1 | 2 | 2 | 오두막 밑동이 고사리·관목에 묻히고, 나무 밑동·바위에 접촉 그림자·AO가 있다. 떠 있는 물체 없음 |
| 7. 무결함 | 1 | 1 | 1 | 1 | 하늘 앞 잎 카드의 점묘, B 나무 줄기가 매끈한 원통(껍질 텍스처 없음), 카메라에 가까운 고사리 잎의 덩어리진 알파, HDRI 산의 저해상도 흐림, 시안 구도 호수가 회색 띠 |
| **합계** | **6** | **7** | **9** | **9** | 기준 12점 + 사진 착각 "예" → **미충족** |

### (d) 정량 지표 (시안 대비, `scene_c/tools/compare_metrics.py`를 수정 없이 측정에만 사용)

| 이미지 | flat_frac | hf_energy | grad_kl ↓ | color_emd ↓ | lum_emd ↓ |
| --- | --- | --- | --- | --- | --- |
| 시안 | 0.035 | 0.521 | 0 | 0 | 0 |
| C 근경 | 0.254 | 0.077 | 0.761 | 0.044 | **0.086** |
| D 근경 it03 | 0.016 | 0.099 | 0.536 | 0.036 | 0.195 |
| **D 근경 최종(it04)** | **0.015** | **0.106** | **0.488** | **0.041** | 0.173 |
| C 플레이어 시점 | 0.291 | 0.064 | 0.796 | 0.056 | **0.112** |
| **D 플레이어 시점 최종** | **0.014** | **0.099** | **0.528** | **0.041** | 0.180 |

- 밋밋한 블록 비율(`flat_frac`)이 시안 수준(0.02 대 0.035)으로 내려갔다. 하늘이 거의 안 보이는 빽빽한 숲 덕분이다. 세부 에너지는 C의 1.4~1.5배, 기울기 분포 거리는 34~36% 줄었고, 색 분포 거리는 7~28% 줄었다.
- 밝기 분포 거리(`lum_emd`)는 C의 1.6~2배로 나빠졌다. D 화면이 시안보다 어둡다(숲 그늘). it04에서 노출을 −0.5 → −0.25로 올려 0.195 → 0.173으로 줄였지만, 더 올리면 HDRI 하늘이 하얗게 날아간다.

## 스크린샷

- 시안·A·C·D 나란히: [`shots/d_compare_concept_A_C_D.jpg`](shots/d_compare_concept_A_C_D.jpg)
- 최종(1920×1080):
  - 시안 구도 [`shots/d_final_close_1080p.jpg`](shots/d_final_close_1080p.jpg)
  - 플레이어 시작 시점 [`shots/d_final_player_1080p.jpg`](shots/d_final_player_1080p.jpg)
  - 호숫가 [`shots/d_final_lake_1080p.jpg`](shots/d_final_lake_1080p.jpg)
  - 전경 [`shots/d_final_overview_1080p.jpg`](shots/d_final_overview_1080p.jpg)
  - 숲 안 [`shots/d_final_forest_1080p.jpg`](shots/d_final_forest_1080p.jpg)
- 반복 과정: [`shots/d_iterations.jpg`](shots/d_iterations.jpg)
- 창 모드 WASD 6컷: [`shots/d_window_wasd.jpg`](shots/d_window_wasd.jpg)

## 쓴 외부 에셋 (THIRD_PARTY 형식)

- 출처: 모두 Poly Haven(<https://polyhaven.com>).
- 라이선스: 전부 **CC0 1.0**(<https://polyhaven.com/license>).
- 고르기: 에이전트가 공개 API(`api.polyhaven.com`)로 골랐다.
- 저장소에 에셋 파일은 넣지 않았다. [`scene_d/tools/fetch_assets.ps1`](scene_d/tools/fetch_assets.ps1)이 [`scene_d/assets.urls.txt`](scene_d/assets.urls.txt)의 파일 70개를 받고 md5를 확인한다. [`scene_d/assets.lock.txt`](scene_d/assets.lock.txt)에는 크기·md5·sha256·URL을 고정했다(597 MB, `scene_d/_dl/`은 git 제외).
- 엔진 바이너리에 들어가지 않으므로 `THIRD_PARTY_LICENSES.md`는 고치지 않았다.

| 에셋 | 저작자(Poly Haven 표기) | 받은 것 | 사용 범위 |
| --- | --- | --- | --- |
| [Fir Tree 01](https://polyhaven.com/a/fir_tree_01) | Rob Tuytel(사진), Rico Cilliers(모델링) | glTF 2k (488 MB) | 전나무 2종 LOD0/LOD1 |
| [Fern 02](https://polyhaven.com/a/fern_02) | Rob Tuytel(스캔), Rico Cilliers(모델링) | glTF 2k | 고사리 3종 |
| [Nettle Plant](https://polyhaven.com/a/nettle_plant) | Rob Tuytel(사진), Rico Cilliers(모델링) | glTF 2k | 쐐기풀 3종(시안 오른쪽 큰 잎 덤불 대용) |
| [Shrub 01](https://polyhaven.com/a/shrub_01) | Rico Cilliers | glTF 2k | 활엽 관목 |
| [Shrub 04](https://polyhaven.com/a/shrub_04) | Rico Cilliers | glTF 2k | 작은 관목 |
| [Rock Moss Set 01](https://polyhaven.com/a/rock_moss_set_01) | Kless Gyzen | glTF 1k | 이끼 바위 3종 |
| [Tree Stump 01](https://polyhaven.com/a/tree_stump_01) | Rob Tuytel | glTF 1k | 그루터기 |
| [Dead Tree Trunk](https://polyhaven.com/a/dead_tree_trunk) | Rob Tuytel | glTF 1k | 쓰러진 통나무 |
| [Forest Ground 01](https://polyhaven.com/a/forrest_ground_01) | Rob Tuytel | 2k diff/nor_gl/arm | (받았으나 최종 지형 층은 Mud Forest) |
| [Mud Forest](https://polyhaven.com/a/mud_forest) | eye-candy.xyz | 2k | 지형 숲 바닥 |
| [Gravel](https://polyhaven.com/a/gravel) | Dimitrios Savva | 2k | 자갈길 메시 재질 |
| [Weathered Plank Siding](https://polyhaven.com/a/weathered_plank_siding) | Dimitrios Savva | 2k | 오두막 벽 |
| [Corrugated Iron 02](https://polyhaven.com/a/corrugated_iron_02) | Sergej Majboroda(사진), Jenelle van Heerden(가공) | 2k | 오두막 함석지붕 |
| [Montorfano](https://polyhaven.com/a/montorfano) (HDRI) | Andreas Mischok | 4k `.hdr` (25.5 MB) | 하늘·원경 산·호수 반사·IBL(`settings.environment_hdri`) |

경로 B 생성물(솔송·가문비·오리나무 카드 glb)은 저장소의 [`scene_b/tools/veg_gen.py`](scene_b/tools/veg_gen.py)를 수정 없이 다시 실행해 만들고, 장면이 `../scene_b/meshes/`를 직접 참조한다.

## 파이프라인 (사람 손 없이 재현, 저장소 루트에서)

```powershell
# 0) 릴리스 빌드(엔진 수정 포함)
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
$D = "docs/experiments/prompt_to_scene/scene_d"
# 1) 받기(Poly Haven, md5 검증) · 경로 B 카드 식생 재생성 · 평지 하이트맵(0바이트 채움 파일)
powershell -ExecutionPolicy Bypass -File $D/tools/fetch_assets.ps1
python -P docs/experiments/prompt_to_scene/scene_b/tools/veg_gen.py
New-Item -ItemType Directory -Force $D/terrain | Out-Null; fsutil file createnew $D/terrain/flat_1025.r16 2101250
# 2) 스캔 가공: 엔진 가져오기만(yunreal_cli asset import, 18개)
powershell -ExecutionPolicy Bypass -File $D/tools/import_assets.ps1
# 3) MCP: 식생 배치 마스크 → 메시·재질 생성과 캡처 → 걷기 → 최종 캡처
. .\scripts\vulkan_env.ps1
foreach ($s in "mask", "build", "walk", "final") {
  python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/$s.json" --scene "$D/forest_cabin_d.yun.scene.json" --log "$D/out/${s}_stderr.log"
}
# 4) 측정: 창 모드 WASD, 1080p FPS
powershell -ExecutionPolicy Bypass -File $D/tools/window_walk_test.ps1
powershell -ExecutionPolicy Bypass -File $D/tools/bench.ps1
```

### 엔진 기능으로 한 일 (C의 Python 전처리 대체)

- **스캔 가공**: [`scene_d/tools/import_assets.ps1`](scene_d/tools/import_assets.ps1)은 `yunreal_cli asset import`의 가공 옵션만 쓴다.
  - 노드 고르기: `--node`
  - 카드 솎기: `--card-count`, `--card-keep`, `--card-seed`
  - 단순화: `--simplify`
  - 재질 빼기: `--exclude-material`
  - 바람 정점색: `--vertex-colors wind_tree|wind_plant`
  - 알파 맵 합치기와 `MASK` 전환: `--auto-alpha-maps`, `--alpha-cutoff`
  - UV 탄젠트·`KHR_texture_transform`은 로더가 자동으로 처리한다.
  - 결과:
    - 전나무 LOD0: 26만~30만 삼각형(카드 4만 2천 개)
    - 전나무 LOD1: 4만 6천 삼각형(카드 7,500, 단순화 0.1, 죽은 가지 제외)
    - 관목 01: 카드 1,440 → 504개, 5만 삼각형
    - 고사리·쐐기풀: 노드 하나씩
- **식생 배치 마스크**: 엔진에 마스크 작성 도구가 없어 **엔진 렌더러로 만들었다**([`scene_d/mask/mask_scene.yun.scene.json`](scene_d/mask/mask_scene.yun.scene.json), [`scene_d/steps/mask.json`](scene_d/steps/mask.json)).
  - 카메라: 보조 씬을 정확히 수직으로 내려다본다(높이 512 m, fov 90°, 1024×1024 → 1 px = 1 m).
  - 칠하기: 노랑(R+G = 나무+하층) 바닥 상자와, 초록(G = 하층만) 상자 3개(호수 시야 통로, 길·시점, 오두막 마당)를 놓는다.
  - 출력: `render.capture_aov`의 albedo AOV를 `FoliageField.placement_masks`(RGBA8, R = splat_layer 0 나무, G = splat_layer 1 하층)로 쓴다.
- **잎 투과**: 재질 문서에 `scalars`만 적은 `leaf_tr`(투과 0.6, 거칠기 ×1.5)를 `part_materials`로 덮었다. 런타임은 적힌 필드만 glb 재질 위에 덮어쓰므로, 스캔의 `MASK`·텍스처를 유지한 채 투과만 더해진다.
- **하늘·원경**: `settings.environment_hdri`에 Montorfano HDRI(숲 덮인 산 + 호수)를 넣었다. IBL·스카이박스가 되고, `dynamic_sky`는 끈다.
  - 지형은 평지 하이트맵 + `holes`(호수·길 자리)다.
  - 물은 `WaterSurface`(해수면 −0.12 m, SSR)다.
  - 경로 A·C의 원경 지형 각짐·물결선 문제를 지형 대신 사진 하늘로 피했다.
- **오두막·길**: 경로 A 레시피를 `mesh.generate`로 만들고, 스캔 텍스처는 `material.write`로 붙였다. 자갈길은 상자 레시피에 자갈 재질이다.
- **충돌**: 오두막 벽·테두리는 메시 콜라이더, 물가는 상자 콜라이더 2개, 가까운 나무 17그루는 캡슐 콜라이더다. 식생 인스턴스에는 충돌이 없어서 지점을 골라 따로 놓았다.

## 에이전트 루프 (생성 → 캡처 → 비판 → 수정)

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| it01 | 숲 밀도·HDRI 산은 시안 구도에 가까움. 과노출, 잎이 서리 낀 듯 희게 빛남 | 노출 −0.5, 잎 거칠기 ×1.5 |
| it02 | 원경에 흰 안개 덩어리, 땅이 밝은 회색, 하층이 성김 | 안개 밀도 0.0005·비등방성 0.5, 지형 층을 `mud_forest`로, 하층 밀도 2배, 따뜻한 화이트밸런스 |
| it03 | 오두막·길·호수 틈·산의 배치가 시안과 대응. 하늘이 흼, 시안 구도의 호수가 회색 띠. 호숫가 컷은 사진에 가까움. 전경 컷은 수관 안, 숲 안 컷은 카메라 앞 고사리 | 전경·숲 안 카메라 위치 수정. 정량 지표에서 화면이 어둡고(`lum_emd` 0.195) 판자결이 안 읽힘 |
| it04(최종) | 판자결이 보이고 밝기 분포가 나아짐(0.173). 하늘은 여전히 흼 | 노출 −0.5 → −0.25, 판자 기본색 `[0.55,0.37,0.26]` → `[0.78,0.56,0.42]` |

MCP 캡처 세션은 회당 20~30초만 GPU를 썼다. 디버그 `-Test`(GPU 시험 포함)가 도는 동안에는 캡처를 하지 않았다.

## 사람이 손댄 지점

- **0건**. 에셋 선택, 받기, 가공 옵션, 마스크, 구도·룩 판단, 창 모드 시험 설계를 모두 에이전트가 했다.
- 주의: (d) 채점은 에이전트 자기 채점이다. 특히 3번(식생) 2점은 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터를 만드는 Python 등)는 **0건**이다. 엔진에 해당 기능이 없어 엔진 밖 도구를 쓴 지점은 다음과 같다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 에셋 받기·md5 확인 | `curl.exe`, `Get-FileHash` (`fetch_assets.ps1`) | 엔진에 내려받기 기능 없음 | 전송 |
| 경로 B 카드 식생 | `scene_b/tools/veg_gen.py`(기존, 수정 없이 재실행) | 엔진에 식생·나무 생성기 없음 | 생성(기존 B 산출물 재현) |
| MCP 호출 | `scene_a/tools/mcp_run.py`(기존, 수정 없음) | stdio JSON-RPC 전송기일 뿐, 데이터를 가공하지 않음 | 전송 |
| 평지 하이트맵 | `fsutil file createnew`(0바이트로 채운 `.r16`) | 엔진에 하이트맵 생성·편집 도구 없음 | 빈 파일 |
| MCP 단계 JSON 작성, Poly Haven 메타데이터 조회 | `node -e` | 단계 목록·API 응답 JSON 편집(PS 5.1 `ConvertFrom-Json`이 Poly Haven 응답을 못 읽음) | 편집·조회 |
| 문서용 이미지(jpg 변환, 비교 시트) | `.NET System.Drawing`(`tools/make_shots.ps1`) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 정량 지표 | `scene_c/tools/compare_metrics.py`(기존, 수정 없음) | 측정 전용 | 측정 |

## 엔진 수정 (1건, 최소)

- **C4723(0의 나누기) 경고로 릴리스 빌드 실패**: `engine/asset/src/asset_import_cards.cpp`의 `model_frame()`이 밑동 중심을 `sx / n`으로 나눈다.
  - 원인: MSVC `/O2`가 `n`이 0일 수 있다고 보고 `/WX`에서 C4723을 오류로 낸다. 이 경고는 디버그 빌드에서는 나지 않는다.
  - 수정: 가장 낮은 점은 항상 포함되므로 `n ≥ 1`이다. 나누는 수를 `std::max<usize>(n, 1u)`로 바꿨다(동작 변화 없음).
  - 회귀 확인: 수정 전 `windows-msvc-release` 빌드 실패(`asset_import_cards.cpp(109-110): warning C4723`), 수정 후 성공. 디버그 `-Test` 결과는 아래 "검증".

## 막힌 곳 (우선순위 순)

1. **스캔 텍스처를 B 카드에 덮어쓸 수 없음**: `material.write`는 `alpha_mode`를 쓰지 못하고 UV 변환(아틀라스 영역 지정)도 없다. 그래서 B의 솔송·가문비 카드에 Poly Haven 잎 아틀라스를 입힐 수 없고, B 나무는 절차 텍스처 그대로다(줄기도 매끈한 원통). 후보는 두 가지다: 재질 문서에 `alpha_mode`·`uv_transform`을 추가, 또는 `asset.import`에 "카드 메시 + 아틀라스 재질 바꾸기" 옵션.
2. **식생 배치 마스크 도구 없음**: 마스크를 만들려고 보조 씬 + 수직 카메라 AOV 캡처라는 우회를 썼다(엔진 안이지만 꼼수). `FoliageField`에 "다각형/상자 제외 영역" 필드나 마스크 칠하기 MCP 도구가 있으면 바로 된다.
3. **지형 생성 도구 없음**: 하이트맵을 만들거나 편집하는 MCP 도구가 없어 평지(빈 파일) + `holes`로만 지형을 잡았다. 호숫가 경사, 길 다짐을 표현할 수 없다.
4. **`scripts/check_validation_layer.ps1` [3] 간헐 실패(기존 결함, 이번 변경과 무관)**: `yr_rhi_tests "[rhi][device]"`의 검증 레이어 장치 생성(`create_rhi_device`)이 가끔 실패한다(exit 42, `test_rhi.cpp:183`). 릴리스·디버그 둘 다 그렇다.
   - 재현 빈도: GPU가 빈 상태에서 점검 스크립트 4회 중 2회 실패(릴리스 1/3, 디버그 1/1). 시험 바이너리를 직접 돌리면 20회 연속 통과한 묶음도 있고, 실패가 몰린 시간대도 있다.
   - `VK_LOADER_DEBUG` 유무와는 상관이 없었다. 디버그 ctest 전체 실행에서는 두 사례 모두 통과했다.
   - 원인은 확인하지 못했다. 시험이 `Result`의 오류 메시지를 출력하지 않아 실패 사유가 남지 않는다. 다음 단계로 `test_rhi.cpp`에서 `result.error().message`를 `INFO`로 남기는 것을 권한다.
   - [1] 레이어 목록, [2] 로더 삽입, [4] 레이어를 막으면 실패·경고 출력은 정상이다.
   - (e)는 장면 실행의 로더 로그와 `validation_layer_active`로 판정했다.
5. **HDRI 원경의 한계**: 4k 등장방형이라 산이 흐리고 시차가 없다. 하늘색은 사진 그대로(흰 구름)라 시안의 분홍 노을을 만들 수 없다. HDRI 회전·색조 조절 필드도 없다.
6. **노출·밝기**: 숲이 빽빽해지자 화면이 시안보다 어두워졌다(`lum_emd` 악화). 노출을 올리면 HDRI 하늘이 날아간다. 하늘과 지면의 노출을 따로 조정할 수단(하늘 강도 배율)이 없다.
7. **창 모드 실행의 레이어 보고**: 창 모드 플레이어는 검증 레이어 로드 여부를 stderr에 따로 남기지 않는다. 헤드리스 결과 JSON에만 `validation_layer_active`가 있다.
8. 경로 C의 막힌 곳 6(`occlusionTexture` 미사용)과 8(역광 볼류메트릭 안개가 원경을 어둡게 함)은 그대로다. 이번에는 안개를 0.0005로 낮게 두었다.

## 검증

- 엔진 수정 회귀: 수정 전 `windows-msvc-release` 빌드는 C4723으로 실패했고, 수정 후 성공했다.
- `scripts/build.ps1 -Preset windows-msvc-debug -Test`: 첫 실행에서 721개 중 669개 통과, 52개 실패. 실패한 52개는 전부 TS 스크립트를 쓰는 런타임·플레이테스트 시험의 장면 로드 실패였다.
  - 원인: 이 워크트리에 `sdk/ts/node_modules`(esbuild)가 설치되지 않았다. 플레이어는 git 공용 체크아웃의 `sdk/ts`로 되돌아가 찾지만, 시험의 탐색에는 그 단계가 없다.
  - 조치: `sdk/ts`에서 `npm ci`(gitignore 대상)를 한 뒤 `ctest --rerun-failed`로 52개 모두 통과. 합계 **721/721 통과**. 엔진 수정과 무관한 환경 문제다.
- 이번 엔진 변경(asset 가져오기의 나눗셈 한 줄)은 디버그 동작을 바꾸지 않는다. 디버그에서는 원래 C4723이 나지 않는다.
- `mesh.generate`가 오두막 레시피 3개에 `ok: false`(내보내기는 됨, 린트 경고)를 돌려준다. 경로 A 레시피를 그대로 복사한 탓이며, 장면에는 영향이 없다.

## 하지 않은 것

- 창 모드 FPS 측정: 헤드리스 1080p로만 쟀다(경로 A~C와 같은 방법).
- 창 모드 WASD 재실행: it03 룩(노출 −0.5)에서 했다. it04는 노출과 판자 색만 바뀌어 걷기·충돌과 무관하므로 다시 하지 않았다.
- 오두막 스캔: 맞는 CC0 에셋이 없어 경로 A 레시피를 썼다.
- B 카드에 스캔 아틀라스 입히기: 막힌 곳 1 때문에 하지 못했다.

## 이 경로를 계속할 가치

**있다. 다만 다음 점수는 에셋보다 엔진 기능에서 나온다.** D는 Python 없이 엔진 가져오기·MCP만으로 C와 같은 점수에 닿았고, 식생 밀도는 처음으로 시안 수준이 됐다. 사람 손은 0건이다. 장면 완성까지 약 25분, 최종까지 약 1시간 30분(디버그 시험 대기 포함)이 걸렸다.
12점까지 남은 것은 다섯 가지다.
- (1) B 카드에 스캔 아틀라스 입히기(재질 `alpha_mode`/UV 변환): 재질·무결함 +1~2
- (2) 하늘 강도와 지면 노출 분리, HDRI 색조·회전: 조명 +1
- (3) 지형 편집 도구(호숫가 경사·길): 구도·접지
- (4) 오두막 디테일(창틀·문·데크·실내 불빛 창)
- (5) 가까운 카드 잎의 알파 품질
(1)·(2)는 엔진의 작은 기능 추가로 풀 수 있다.
