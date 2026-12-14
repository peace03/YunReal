# 경로 C 로그: 웹의 공개 에셋(CC0)을 찾아 받아 조립

헌장: [`CHARTER.md`](CHARTER.md). 경로 A: [`LOG_A.md`](LOG_A.md). 장면 데이터·도구: [`scene_c/`](scene_c/).

## 결론 (한 줄)

경로 A의 장면 뼈대(지형 배치·호수·오두막 자리·플레이어·하늘)를 그대로 두고 메시·텍스처만 **Poly Haven의 CC0 스캔 에셋**으로 바꿨더니
사실감이 **6/14 → 9/14**로 올랐다(같은 시기 경로 B는 7/14, [`LOG_B.md`](LOG_B.md)). 고사리·지면·판자벽·함석지붕은 사진에 가까워졌지만, 침엽수가 성긴 조림지처럼 보이고
원경 산에 하이트맵 결함이 남아 **(d)는 여전히 미충족**(12점·"사진 착각" 기준 미달)이다. (a)(c)(e)는 충족, (b)는 경로 A와 같이 헤드리스로 충족.
엔진 소스는 고치지 않았다. 엔진이 못 하는 가져오기 처리(탄젠트, `KHR_texture_transform`, 잎 알파, 폴리곤 감축)는 전부 Python 전처리로 우회했다.

## 기준 충족 여부

| 기준 | 판정 | 근거 |
| --- | --- | --- |
| (a) 무인·시간 | **충족** | 사람 개입 0건. 시작 17:36, 최종 측정 18:16(벽시계 약 40분, 이 중 다른 작업의 GPU 단독 구간 대기 포함). 에셋 받기 약 1.5분(630 MB), 가공 약 10초, 장면 생성 약 16초, MCP 캡처 세션 회당 20~25초 |
| (b) 걸어 다님 | **부분 충족**(A와 같음) | 헤드리스 `sim.step` 자동 걷기: 오두막 쪽은 9초 동안 약 19 m 걸어 현관 디딤판에 오른 뒤 벽 앞(오두막 중심에서 약 2.8 m)에서 멈춤. 나무 쪽은 줄기 캡슐(`(-9.5, 6.5)`)에 닿아 옆으로 미끄러진 뒤 계속 걸음. 지형 높이 추종 정상. 창 모드 WASD는 미확인(경로 A와 같은 이유) |
| (c) 60 FPS 초과 | **충족(여유 작음)** | 1920×1080, 릴리스, `--no-validation`, 플레이어 시작 시점(자갈길, 오두막·숲·호수 방향). 60/960프레임 벽시계 차 ÷ 900 = **14.37 / 15.51 ms**(약 64~70 FPS, 두 번). GPU 평균 13.1~13.4 ms. MCP `render.profile_frame` 300프레임: GPU 12.7 ms, p50 13.7 ms, p95 16.4 ms, 최대 20.4 ms. 경로 A(약 7 ms)의 두 배 |
| (d) 사실감 | **미충족 (9/14, 사진 착각 아니오)** | 아래 채점표. 비교 이미지 [`shots/c_compare_concept_A_C.jpg`](shots/c_compare_concept_A_C.jpg) |
| (e) 검증 오류 0 | **충족** | `VK_ADD_LAYER_PATH`로 검증 레이어를 넣고, 로더 로그(`VK_LOADER_DEBUG=layer`)로 `VK_LAYER_KHRONOS_validation` 로드를 확인한 1080p 240프레임 헤드리스: `validation_errors: 0`, `Validation Error`/`VUID` 0줄. (MCP 캡처 세션의 stderr 로그는 비어 있어 근거로 쓰지 않았다) |

### (d) 사실감 채점 (시안 대비, 에이전트 채점, 오너 재검토 대상)

| 항목 | A | C | C 메모 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 1 | 1 | 오른쪽 오두막, 왼쪽 호수, 왼쪽 전경 굵은 줄기, 뒤 산까지 대응. 산이 둥근 능선(시안은 뾰족한 봉우리), 시안보다 숲이 성겨 하늘이 많이 보임 |
| 2. 재질 디테일 | 1 | 2 | 판자벽(스캔 사이딩)·함석지붕·자갈·숲 바닥이 사진 텍스처. 실측 크기로 UV를 잡아 판자 폭·골 간격이 맞음. 벽 이끼·얼룩, 창틀·문 디테일은 없음 |
| 3. 식생 | 0 | 1 | 고사리(`fern_02`)는 사진과 구별이 어려운 수준. 전나무(`fir_tree_01`)는 실물 스캔이지만 밑동이 드러나고 수관이 성긴 유럽 전나무라 시안의 빽빽한 가문비·솔송과 다르고, 하늘을 배경으로 잎 카드가 점묘처럼 보임. 시안 오른쪽의 활엽 덤불·오리나무에 해당하는 CC0 에셋을 못 찾음 |
| 4. 조명 | 1 | 1 | 낮은 해의 따뜻한 빛 번짐, 오두막 앞면 그늘, 역광 안개는 맞음. 하늘이 시안보다 파랗고 분홍기가 약함 |
| 5. 대기 | 1 | 1 | 원경 산의 푸른 공기 원근과 산 사면 임포스터 숲이 시안과 비슷해짐. 호수 위 안개·연기는 약함 |
| 6. 접지 | 1 | 2 | 오두막 기초석·디딤판이 땅에 붙고, 고사리·나무 밑동에 접촉 그림자·AO. 떠 있는 물체 없음 |
| 7. 무결함 | 1 | 1 | 깜박임 없음. 남은 결함: 원경 산 능선의 밝은 물결선, 전경 나무 줄기 텍스처의 띠, 하늘 앞 잎 카드 점묘, 회색 평면 창 |
| **합계** | **6** | **9** | 기준 12점 + 사진 착각 "예" → **미충족** |

### (d) 정량 지표 (시안 대비, `scene_c/tools/compare_metrics.py`)

같은 크기(960×720, 중앙 잘라내기)로 맞춰 계산한 대리 지표다. 낮을수록 시안에 가까운 항목(`grad_kl`, `color_emd`, `lum_emd`)과 높을수록 사진다운 항목(`hf_energy`)이 있다.

| 이미지 | flat_frac | hf_energy | grad_kl ↓ | color_emd ↓ | lum_emd ↓ |
| --- | --- | --- | --- | --- | --- |
| 시안 | 0.035 | 0.521 | 0 | 0 | 0 |
| A 근경 | 0.232 | 0.041 | 1.090 | 0.053 | 0.144 |
| **C 근경** | 0.254 | **0.077** | **0.761** | **0.044** | **0.086** |
| A 플레이어 시점 | 0.188 | 0.043 | 1.004 | 0.050 | 0.149 |
| **C 플레이어 시점** | 0.291 | **0.064** | **0.796** | 0.056 | **0.112** |

- 근경 기준으로 A 대비 세부 에너지(`hf_energy`) 약 1.9배, 기울기 분포 거리(`grad_kl`) 30% 감소, 밝기 분포 거리(`lum_emd`) 40% 감소, 색 분포 거리 17% 감소.
- `flat_frac`(밋밋한 8×8 블록 비율)는 오히려 약간 늘었다: C 구도가 하늘을 더 많이 담았기 때문이다(시안은 하늘이 거의 없음). 세부 에너지는 여전히 시안의 1/7 수준이다. 숲의 밀도가 사진과의 가장 큰 차이다.

## 스크린샷

- 시안·A·C 나란히: [`shots/c_compare_concept_A_C.jpg`](shots/c_compare_concept_A_C.jpg)
- 최종(1920×1080): 시안 구도 [`shots/c_final_close_1080p.jpg`](shots/c_final_close_1080p.jpg), 플레이어 시작 시점 [`shots/c_final_player_1080p.jpg`](shots/c_final_player_1080p.jpg), 전경 [`shots/c_final_overview_1080p.jpg`](shots/c_final_overview_1080p.jpg), 숲 안 [`shots/c_final_forest_1080p.jpg`](shots/c_final_forest_1080p.jpg)
- 반복 과정 6컷: [`shots/c_iterations.jpg`](shots/c_iterations.jpg)
- 경로 A: [`shots/a_final_close_1080p.jpg`](shots/a_final_close_1080p.jpg), 시안: [`concept/concept_cabin_dusk.jpg`](concept/concept_cabin_dusk.jpg)

## 쓴 외부 에셋 (THIRD_PARTY 형식)

출처는 모두 Poly Haven(<https://polyhaven.com>), 라이선스는 전부 **CC0 1.0**(<https://polyhaven.com/license>, 저작자 표시 의무 없음, 재배포 가능). 에이전트가 Poly Haven 공개 API(`api.polyhaven.com/files/<id>`)로 고르고 받았다.
**저장소에는 에셋 파일을 넣지 않았다**: [`scene_c/tools/fetch_assets.py`](scene_c/tools/fetch_assets.py)가 받고, [`scene_c/assets.lock.json`](scene_c/assets.lock.json)에 파일 61개의 URL·크기·md5(Poly Haven 제공)·sha256을 고정했다(받은 용량 630 MB, `scene_c/_dl/`은 git 제외).
엔진 바이너리에 들어가지 않으므로 `THIRD_PARTY_LICENSES.md`는 고치지 않았다.

| 에셋 | URL | 저작자(Poly Haven 표기) | 라이선스 | 받은 것 | 사용 범위 |
| --- | --- | --- | --- | --- | --- |
| Fir Tree 01 (`fir_tree_01`) | <https://polyhaven.com/a/fir_tree_01> | Rob Tuytel(사진), Rico Cilliers(모델링) | CC0 | glTF 2k + `twig_alpha` (511 MB, 대부분 `.bin`) | 침엽수 3종 LOD0/LOD1, 하층 어린 나무 |
| Fern 02 (`fern_02`) | <https://polyhaven.com/a/fern_02> | Rob Tuytel(스캔), Rico Cilliers(모델링) | CC0 | glTF 2k + Alpha (3.6 MB) | 고사리 4종 |
| Shrub 04 (`shrub_04`) | <https://polyhaven.com/a/shrub_04> | Rico Cilliers | CC0 | glTF 2k + Alpha (4.5 MB) | 작은 관목 |
| Rock Moss Set 01 (`rock_moss_set_01`) | <https://polyhaven.com/a/rock_moss_set_01> | Kless Gyzen | CC0 | glTF 1k (1.9 MB) | 길가·물가 이끼 바위 6종 |
| Tree Stump 01 (`tree_stump_01`) | <https://polyhaven.com/a/tree_stump_01> | Rob Tuytel | CC0 | glTF 1k (3.9 MB) | 그루터기 |
| Forrest Ground 01 (`forrest_ground_01`) | <https://polyhaven.com/a/forrest_ground_01> | Rob Tuytel | CC0 | 2k diff/nor_gl/arm/disp | 지형 물가 층 |
| Gravel (`gravel`) | <https://polyhaven.com/a/gravel> | Dimitrios Savva | CC0 | 2k | 지형 자갈길 층 |
| Mossy Rock (`mossy_rock`) | <https://polyhaven.com/a/mossy_rock> | Rob Tuytel | CC0 | 2k | 지형 바위 층, 오두막 기초석 |
| Mud Forest (`mud_forest`) | <https://polyhaven.com/a/mud_forest> | eye-candy.xyz | CC0 | 2k | 지형 숲 바닥 층(기본·경사면) |
| Weathered Plank Siding (`weathered_plank_siding`) | <https://polyhaven.com/a/weathered_plank_siding> | Dimitrios Savva | CC0 | 2k | 오두막 벽·문·데크·테두리 |
| Corrugated Iron 02 (`corrugated_iron_02`) | <https://polyhaven.com/a/corrugated_iron_02> | Sergej Majboroda(사진), Jenelle van Heerden(가공) | CC0 | 2k | 오두막 함석지붕 |

검토했지만 쓰지 않은 것: `pine_tree_01`(958 MB, 1,700만 폴리곤), `fir_sapling_medium`(230만 폴리곤), Quaternius·Kenney(양식화 로우폴리라 (d)에 역효과), Sketchfab CC0(로그인 필요, 라이선스 표기가 모델마다 달라 확인 비용 큼).
오두막·활엽 덤불(데블스클럽·새먼베리)·시트카 가문비에 맞는 CC0 스캔은 찾지 못했다.

## 파이프라인 (사람 손 없이 재현)

```powershell
python -P docs/experiments/prompt_to_scene/scene_c/tools/fetch_assets.py     # Poly Haven에서 받기 + md5/sha256 검증 (약 1.5분)
python -P docs/experiments/prompt_to_scene/scene_c/tools/process_assets.py   # glTF -> 엔진용 GLB (약 10초)
python -P docs/experiments/prompt_to_scene/scene_c/tools/gen_scene.py        # 지형 맵·재질·씬 JSON (경로 A 배치 재사용)
python -P docs/experiments/prompt_to_scene/scene_c/tools/make_tests.py       # 걷기 시험 씬·MCP 단계
. .\scripts\vulkan_env.ps1; $env:VK_ADD_LAYER_PATH = "$env:VULKAN_SDK\Bin"
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/prompt_to_scene/scene_c/steps/s01.json --scene docs/experiments/prompt_to_scene/scene_c/forest_cabin_c.yun.scene.json --log docs/experiments/prompt_to_scene/scene_c/out/s01_stderr.log
```

- `process_assets.py`가 하는 일(엔진 가져오기에서 막힌 곳의 우회, 아래 "막힌 곳" 1~5):
  - 전나무 잎(`twig`)은 4~11만 개의 작은 카드 덩어리(삼각형 4개씩)다. 시드 고정으로 일부만 남기고 남긴 카드를 중심 기준으로 키워 수관 덮임을 유지한다(LOD0: 45%/9%/5% 유지 → 26~31만 삼각형, LOD1: 8%/1.6%/0.8% → 약 4만 1천~4만 3천 삼각형). LOD1은 줄기·가지를 정점 군집화(7 cm/3 cm 격자)로 줄이고 죽은 가지를 뺀다. 원본은 나무당 45만~410만 삼각형이다.
  - `KHR_texture_transform`을 UV에 굽고, UV 기울기로 탄젠트를 계산해 `TANGENT`로 쓰고, `COLOR_0`(Poly Haven은 AO 등)을 엔진 폴리지 바람 가중치(R 흔들림, G 잎 떨림, B 위상, A 두께)로 바꾸고, jpg 확산색 + 별도 알파 맵을 RGBA png로 합쳐 `alphaMode: MASK`로 바꾼다.
  - 오두막은 `build_cabin.py`가 상자·삼각기둥으로 만들고, 실측 크기(사이딩 1.57 m, 함석 2.7 m)로 평면 UV를 준다(경로 A와 같은 7.2 × 4.8 m).
- `gen_scene.py`: 경로 A의 `gen_assets.py`를 모듈로 불러 같은 지형·호수·오두막 자리·플레이어 시작점을 쓰고, 덤불 마스크(벽 앞까지), 원경 산 하이트맵 흐림, 산 사면 나무 마스크, 매크로 색, 자갈 패드 축소를 덧붙인다.
- CPU 미리보기 `preview_tree.py`(알파 테스트 점 스플랫 측면 실루엣)로 GPU 없이 잎 솎기 비율을 점검했다.

## 에이전트 루프 (생성 → 캡처 → 비판 → 수정)

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| it01 | 고사리·지면은 사진 같음. 지붕 슬래브가 90° 돌아 솟음, 원경 산이 다면체+늘어진 바위, 숲이 밑동 드러난 조림지, 어두움 | 지붕 회전 수정, 노출 +0.7, 근경 나무 축척 범위 확대 |
| it02 | 지붕 정상. 잎이 누런 올리브, 숲 바닥이 창백함 | 잎 재질 문서 `base_color` 청록 쪽 보정, 숲 바닥 층을 `mud_forest`로 교체, 어린 나무 종 추가 |
| it03 | 안개를 올리니 역광 그늘 속 산이 오히려 검게 가라앉음 | 안개를 되돌리고 태양 방위 4개 비교(it04) |
| it04 | 140°가 시안(왼쪽 밝은 빛 번짐, 오두막 앞면 그늘)에 가장 가까움 | 태양 140°·고도 9°, 시안에 가까운 근접 구도(카메라 `(-2.5, 4.0, 5.0)`, yaw −28°) |
| it05 | GPU 40 ms. 원거리 그림자 캐스케이드의 폴리지 그림자 26 ms | 고사리·관목 그림자 끔(접촉 그림자·GTAO가 대신), 그림자 거리 70 m → 20.9 ms. LOD1 군집화·임포스터 거리 36 m → 15.2 ms, 고사리 밀도·컬 거리 축소 → 11.8 ms |
| it06 | 원경 산 각짐이 시야를 지배 | 오두막에서 220 m 밖 하이트맵을 흐림, 경사면 바위를 숲 바닥으로 → 각짐 사라짐. 그러나 밝은 물결선 등장 |
| it07 | 안개 끔/AO 끔/공기 원근 끔 비교(`steps/s_dbg.json`): 볼류메트릭 안개를 끄면 산 사면 숲과 푸른 공기 원근이 살아남. 물결선은 셋 다에서 남음(안개 탓 아님) | 안개 밀도 0.004 → 0.0012, 왼쪽 전경에 큰 줄기 배치 |
| it08 | 오두막 둘레 6 m 자갈 패드가 맨흙으로 보임, 지붕이 너무 밝음, 전경 줄기에 띠 | 자갈을 길과 처마 밑 0.8 m로 축소, 지붕 반사율 낮춤, UV 없는 `trunk_c`에 반복 가능한 bark 텍스처 |

캡처 세션은 회당 15~25초(씬 로드 0.2초, 캡처 2~3초)로 GPU를 짧게만 썼다. 다른 작업의 GPU 단독 구간 동안은 GPU를 쓰지 않고 CPU 작업(가공·미리보기·문서)만 했다.

## 사람이 손댄 지점

- 없음. 에셋 사이트·개별 에셋 선택, 라이선스 확인, 받기, 가공 방식, 구도·조명 판단을 모두 에이전트가 했다.
- 작업 지시 쪽 개입(사람 손으로 세지 않음): 코디네이터의 GPU 단독 구간 중지·재개 안내를 따랐다(대기 시간이 벽시계에 포함됨).
- 주의: (d) 채점은 에이전트 자기 채점이다. 특히 2번(재질)·6번(접지)의 2점은 오너 재검토 대상이다.

## 막힌 곳 (엔진 가져오기 경로, 우선순위 순)

1. **폴리곤 감축 도구 없음**: 사진 스캔 나무는 그루당 45만~1,700만 삼각형인데, 엔진은 `MeshRenderer`의 자동 LOD(2,000 삼각형 이상)만 있고 폴리지 종(`FoliageSpecies`)·MCP에는 메시 단순화·잎 카드 솎기 도구가 없다. Python으로 잎 카드 솎기와 정점 군집화를 따로 짜서 우회했다(군집화는 UV 이음매가 거칠다). 후보: `asset.import`에 meshoptimizer 기반 `simplify`/`thin_cards` 옵션.
2. **`TANGENT` 없는 glTF에 UV 무관 탄젠트**: `mesh_loader.cpp`는 탄젠트가 없으면 법선에서 임의 직교 벡터를 만든다(MikkTSpace 아님). Poly Haven glTF는 탄젠트를 싣지 않으므로 노멀 맵 방향이 틀린다. Python에서 UV 기울기 탄젠트를 계산해 우회.
3. **`KHR_texture_transform` 무시**: `fir_tree_01` 껍질·줄기 재질이 이 확장으로 타일링을 지정한다. 엔진은 읽지 않아 텍스처가 늘어난다. UV에 구워 우회.
4. **`COLOR_0`의 의미 충돌**: 폴리지는 `COLOR_0`를 바람 가중치로 읽는데, 외부 glTF의 정점색(AO·변이색)이 그대로 들어오면 엉뚱하게 흔들린다. 정점색을 바람 가중치로 바꿔 써서 우회. 후보: 바람 가중치를 `COLOR_1`이나 별도 속성으로, 또는 가져오기 때 정점색 무시 옵션.
5. **잎 알파가 별도 맵 + `BLEND`**: Poly Haven 잎은 확산색 jpg(알파 없음) + 별도 알파 맵이고 재질이 `BLEND`라 엔진이 반투명 전방 패스로 그린다. RGBA png로 합치고 `MASK`로 바꿔 우회.
6. **glTF 메시 경로는 `occlusionTexture`를 요청하지 않음**(`runtime_renderer.cpp`의 텍스처 요청 목록에 없음): 스캔 에셋의 AO가 쓰이지 않는다(영향 작음, 기록만).
7. **원경 지형**: 경로 A 하이트맵의 2 m 능선 노이즈가 1 km 밖에서 조명 받은 다면체로 보인다. 하이트맵을 흐려 각짐은 없앴지만 흐린 능선에 밝은 물결선이 남았다(안개·AO·공기 원근을 꺼도 남음, 원인 미확인).
8. **볼류메트릭 안개가 역광 원경을 어둡게 만듦**: 밀도를 올리면 산이 밝은 안개가 아니라 검게 가라앉는다(그늘 속 프록셀의 흡수). 시안 같은 밝은 원경 안개를 만들 수 없어 안개를 거의 끄고 공기 원근에만 의존했다.
9. 성능 여유: 스캔 나무·고사리로 프레임이 A의 약 2배(14~15 ms)다. 폴리지 그림자 캐스케이드 비용이 가장 크다(고사리 그림자를 끈 이유).
10. 경로 A의 막힌 곳 1(검증 레이어가 조용히 꺼짐)은 그대로다. 이번 측정은 `VK_ADD_LAYER_PATH`와 로더 로그로 레이어 로드를 확인했다.

## 하지 않은 것

- 창 모드 WASD·창 모드 FPS(경로 A와 같은 이유: 포커스·마우스 잠금이 같은 PC의 다른 작업을 방해).
- 엔진 소스 수정: 없음.
- 활엽 덤불·시트카 가문비·오두막의 CC0 스캔: 찾지 못했다. 다른 사이트(Sketchfab CC0 등)는 로그인·모델별 라이선스 확인이 필요해 이번 시간 안에서는 뺐다.

## 이 경로를 계속할 가치

**있다(B와 결합 조건).** 같은 장면 뼈대에서 에셋 원천만 바꿔 A 대비 +3점과 정량 지표 전반의 개선이 나왔고, 걸린 시간은 수십 분, 사람 손은 0이다.
남은 차이는 (1) 시안의 수종·밀도에 맞는 나무(빽빽한 가문비·솔송, 활엽 덤불)가 CC0에 없고, (2) 엔진 가져오기 경로에 감축·탄젠트·확장 처리가 없어 에이전트가 매번 전처리를 짜야 하며,
(3) 원경 지형·안개 표현이 사진 수준에 못 미친다는 것이다. B와 견주면, B가 절차 생성으로 못 넘은 "표면 정보의 질"을 C의 사진 스캔이 채웠고, C가 못 구한 수종(솔송·가문비·오리나무·활엽 덤불)은 B의 카드 식생 작성기가 만들 수 있다. 다음 단계로 권하는 것: 막힌 곳 1~4를 엔진의 `asset.import` 옵션으로 흡수하고, 없는 에셋(오두막·활엽 덤불)만 경로 B(생성)로 채우는 혼합 경로.

## 후속: 막힌 곳 1~5를 엔진 `asset.import`로 흡수 (2단계 1부)

`process_assets.py`의 우회를 엔진 가져오기 옵션과 로더 자동 처리로 옮겼다(설명은 `docs/architecture/05-ai-bridge-and-mcp.md`의 "모델 가공 (process)").
같은 Poly Haven 원본(`fir_tree_01` 2k, `fern_02`)을 Python 없이 `yunreal_cli asset import`로 가져와 견줬다.

| 막힌 곳 | 우회(Python) | 엔진 기능 | 대체 |
| --- | --- | --- | --- |
| 1 감축 | 시드 고정 카드 솎기 + 남은 카드 확대, LOD1 정점 군집화 | `process.card_keep_ratio`/`card_target_count`/`card_seed`/`card_grow`(결정론적), `simplify_ratio`(meshoptimizer, 카드 제외), `exclude_materials`, `include_nodes` | 예 (군집화 → 속성 보존 단순화로 바뀜) |
| 2 탄젠트 | UV 기울기 탄젠트를 `TANGENT`로 | 로더가 `TANGENT` 없고 `TEXCOORD_0` 있는 프리미티브에 UV 탄젠트 자동 생성(meshoptimizer, MikkTSpace류) | 예 (옵션 불필요) |
| 3 `KHR_texture_transform` | UV에 굽기 | 로더가 확장을 읽어 `TEXCOORD_0`에 굽기(기본색 변환 우선, 재질 안 변환이 다르면 경고) | 예 (옵션 불필요) |
| 4 `COLOR_0` 의미 | 정점색을 바람 가중치로 다시 씀 | `process.vertex_colors`: `keep`/`drop`/`wind_tree`/`wind_plant` | 예 |
| 5 별도 알파 맵 + `BLEND` | RGBA png 합치기 + `MASK` | `process.alpha_maps`/`auto_alpha_maps`(이웃 `*_alpha.*` 자동 탐색), `alpha_to_mask`, `alpha_cutoff`(텍스처 알파에 접어 재질 컷오프 0.5 유지: 밉 커버리지 보존·TAA 알파 투 커버리지와 같은 기준) | 예 |

측정(Debug 빌드, 결정론적):

- 전나무 LOD0(`--node fir_tree_01_c_LOD0 --card-keep 0.45 --card-seed 11 --vertex-colors wind_tree --auto-alpha-maps --alpha-cutoff 0.45`): 원본 파일 전체 698만 삼각형 중 노드 하나를 가공해 25만 9,618 삼각형(Python LOD0 26~31만), 카드 9만 1,639 → 4만 1,238, 자동 확대 1.49배, UV 탄젠트 프리미티브 11, 텍스처 변환 3, 알파 맵 합침 1, `MASK` 전환 1, 경고 0, 59초.
- 전나무 LOD1(`--card-keep 0.08 --simplify 0.1 --exclude-material fir_tree_01_dead_branches`): 4만 2,083 삼각형(Python 약 4만 1천~4만 3천), 카드 7,331.
- 고사리(`--node fern_02_b --vertex-colors wind_plant --auto-alpha-maps --alpha-cutoff 0.4`): 노드 하나 2,384 삼각형, 알파 맵 합침·`MASK` 전환.
- 가공 결과(`*.processed.glb`)를 헤드리스 플레이어로 24프레임 그림: `ok`, `validation_layer_active: true`, `validation_errors: 0`.

남은 것: UV 없는 `trunk_c`에 원통 투영 UV를 주는 일(엔진은 UV를 만들지 않음), 정점색을 바람 가중치로 바꾸면 스캔 AO가 버려짐, 6(`occlusionTexture`)·7·8·9는 그대로.
10(검증 레이어)은 `scripts/vulkan_env.ps1`이 SDK `Bin`을 `VK_ADD_LAYER_PATH`에 넣도록 고치고 `validation_layer_active` 보고·`scripts/check_validation_layer.ps1` 점검을 더해 해소했다(`docs/architecture/02-rhi-and-render-graph.md` §1).
