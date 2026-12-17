# 경로 D 장면의 외부 에셋 고지

경로 D(`LOG_D.md`~`LOG_D4.md`)가 쓰는 외부 에셋의 출처와 라이선스를 모읍니다.

- 출처: 모두 Poly Haven(<https://polyhaven.com>)입니다. 받기 목록은 [`assets.urls.txt`](assets.urls.txt)(D~D3)와 [`assets_d4.urls.txt`](assets_d4.urls.txt)(D4 추가분)입니다. 크기·md5·sha256·URL은 [`assets.lock.txt`](assets.lock.txt)와 [`assets_d4.lock.txt`](assets_d4.lock.txt)에 고정했습니다.
- 라이선스: 전부 **CC0 1.0 Universal**(퍼블릭 도메인 헌정, <https://polyhaven.com/license>)입니다. 저작자 표기 의무는 없지만, 출처를 남기려고 Poly Haven이 표기한 저작자를 적습니다.
- 저장소에는 에셋 파일을 넣지 않습니다. `tools/fetch_assets.ps1 [-List assets_d4.urls.txt]`가 `_dl/`(git 제외)로 받고 md5를 확인합니다. 엔진 가져오기 결과(`assets/`)도 git 제외입니다.
- 엔진 바이너리에 들어가지 않으므로 `THIRD_PARTY_LICENSES.md`에는 이 문서를 가리키는 한 줄만 둡니다.
- 시안 사진(`../concept/concept_cabin_dusk.jpg`)은 USDA Forest Service 저작물로 퍼블릭 도메인입니다(`../CHARTER.md`).

## D~D3 (14종)

| 에셋 | 종류 | 저작자(Poly Haven 표기) |
| --- | --- | --- |
| [Fir Tree 01](https://polyhaven.com/a/fir_tree_01) | 모델 | Rob Tuytel(사진), Rico Cilliers(모델링) |
| [Fern 02](https://polyhaven.com/a/fern_02) | 모델 | Rob Tuytel(스캔), Rico Cilliers(모델링) |
| [Nettle Plant](https://polyhaven.com/a/nettle_plant) | 모델 | Rob Tuytel(사진), Rico Cilliers(모델링) |
| [Shrub 01](https://polyhaven.com/a/shrub_01) | 모델 | Rico Cilliers |
| [Shrub 04](https://polyhaven.com/a/shrub_04) | 모델 | Rico Cilliers |
| [Rock Moss Set 01](https://polyhaven.com/a/rock_moss_set_01) | 모델 | Kless Gyzen |
| [Tree Stump 01](https://polyhaven.com/a/tree_stump_01) | 모델 | Rob Tuytel |
| [Dead Tree Trunk](https://polyhaven.com/a/dead_tree_trunk) | 모델 | Rob Tuytel |
| [Forest Ground 01](https://polyhaven.com/a/forrest_ground_01) | 텍스처 | Rob Tuytel |
| [Mud Forest](https://polyhaven.com/a/mud_forest) | 텍스처 | eye-candy.xyz |
| [Gravel](https://polyhaven.com/a/gravel) | 텍스처 | Dimitrios Savva |
| [Weathered Plank Siding](https://polyhaven.com/a/weathered_plank_siding) | 텍스처 | Dimitrios Savva |
| [Corrugated Iron 02](https://polyhaven.com/a/corrugated_iron_02) | 텍스처 | Sergej Majboroda(사진), Jenelle van Heerden(가공) |
| [Rock Face](https://polyhaven.com/a/rock_face) | 텍스처 | Greg Zaal(사진), Dario Barresi(가공) |
| [Montorfano](https://polyhaven.com/a/montorfano) | HDRI | Andreas Mischok (D·D2만, D3부터 쓰지 않음) |

## D4 추가분 (16종, 대안 ② CC0 스캔 보강)

| 에셋 | 종류 | 받은 것 | 장면에서 | 저작자(Poly Haven 표기) |
| --- | --- | --- | --- | --- |
| [Pine Tree 01](https://polyhaven.com/a/pine_tree_01) | 모델 | glTF 2k(958 MB, 받은 뒤 정리) | 근경 침엽수(B 가문비 카드 나무 대체) | Rob Tuytel(사진), Rico Cilliers(모델링) |
| [Fir Sapling Medium](https://polyhaven.com/a/fir_sapling_medium) | 모델 | glTF 2k | 하층 어린 전나무 | Rob Tuytel(사진), Rico Cilliers(모델링) |
| [Shrub 02](https://polyhaven.com/a/shrub_02) | 모델 | glTF 2k | 활엽 관목(꽃 있는 Shrub 01 대체) | Rico Cilliers |
| [Shrub 03](https://polyhaven.com/a/shrub_03) | 모델 | glTF 2k | 낮은 활엽 관목, 오리나무 잎 아틀라스 | Rico Cilliers |
| [Moss 01](https://polyhaven.com/a/moss_01) | 모델 | glTF 2k | 통나무·그루터기 둘레 이끼 | Rob Tuytel |
| [Tree Stump 02](https://polyhaven.com/a/tree_stump_02) | 모델 | glTF 1k | 그루터기 | Rob Tuytel |
| [Dead Tree Trunk 02](https://polyhaven.com/a/dead_tree_trunk_02) | 모델 | glTF 1k | 쓰러진 통나무 | Jenelle van Heerden(사진), Rico Cilliers(가공) |
| [Rock Moss Set 02](https://polyhaven.com/a/rock_moss_set_02) | 모델 | glTF 1k | 이끼 바위 2종 | Kless Gyzen |
| [Dry Branches Medium 01](https://polyhaven.com/a/dry_branches_medium_01) | 모델 | glTF 1k | 바닥 마른 가지 | Rico Cilliers |
| [Root Cluster 01](https://polyhaven.com/a/root_cluster_01) | 모델 | glTF 1k | 나무 밑동 뿌리 | Jenelle van Heerden(사진), Rico Cilliers(사진·가공) |
| [Wooden Crate 01](https://polyhaven.com/a/wooden_crate_01) | 모델 | glTF 1k | 데크 위 상자 | James Ray Cock |
| [Wooden Bucket 01](https://polyhaven.com/a/wooden_bucket_01) | 모델 | glTF 1k | 데크 위 양동이 | James Ray Cock |
| [Planks Brown 10](https://polyhaven.com/a/planks_brown_10) | 텍스처 | 2k | 오두막 겹판 벽 | Rob Tuytel |
| [Box Profile Metal Sheet](https://polyhaven.com/a/box_profile_metal_sheet) | 텍스처 | 2k | 오두막 골강판 지붕 | Amal Kumar |
| [Old Planks 02](https://polyhaven.com/a/old_planks_02) | 텍스처 | 2k | 오두막 테두리 판·문·데크·계단 | Rob Tuytel |
| [Forest Leaves 04](https://polyhaven.com/a/forest_leaves_04) | 텍스처 | 2k | 지형 빈터 층(바늘잎·낙엽) | Rob Tuytel |

오두막 통짜 모델은 공개 CC0 원천(Poly Haven, ambientCG)에서 찾지 못했습니다. 그래서 오두막 형태는 엔진 `mesh.generate` 레시피로 만들고, 위 CC0 스캔 텍스처를 입혔습니다.

## D10 추가분 (1종, 2.5단계 묶음2)

목록·잠금: [`assets_d10.urls.txt`](assets_d10.urls.txt), [`assets_d10.lock.txt`](assets_d10.lock.txt)(크기·MD5·SHA-256). `_dl/gravel/`(D4에서 받은 자갈 텍스처 폴더)에 받습니다.

| 에셋 | 종류 | 받은 것 | 장면에서 | 저작자(Poly Haven 표기) |
| --- | --- | --- | --- | --- |
| [Gravel](https://polyhaven.com/a/gravel) | 텍스처(변위 맵만) | `gravel_disp_2k.jpg` 2k, 2.1 MB | 자갈길 재질 `height` 슬롯(POM·PDO·웅덩이 채움) | Dimitrios Savva |
