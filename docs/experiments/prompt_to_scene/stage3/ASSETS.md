# 3단계(S3) 장면의 외부 에셋 고지

3단계 수직 슬라이스 3종([`../LOG_S3.md`](../LOG_S3.md))이 쓰는 외부 에셋의 출처와 라이선스를 모읍니다.

- 출처: 모두 Poly Haven(<https://polyhaven.com>)입니다. 받기 목록은 [`assets.urls.txt`](assets.urls.txt), 크기·md5·sha256·URL은 [`assets.lock.txt`](assets.lock.txt)에 고정했습니다(46종, 파일 242개).
- 라이선스: 전부 **CC0 1.0 Universal**(퍼블릭 도메인 헌정, <https://polyhaven.com/license>)입니다. 저작자 표기 의무는 없지만, 출처를 남기려고 Poly Haven이 표기한 저작자를 적습니다(Poly Haven 공개 API `info` 기준).
- 저장소에는 에셋 파일을 넣지 않습니다. `../scene_d/tools/fetch_assets.ps1 -Dir docs/experiments/prompt_to_scene/stage3`가 `_dl/`(git 제외)로 받고 md5를 확인합니다. 엔진 가져오기 결과(`<장면>/assets/`)·지형(`<장면>/terrain/`)·캡처(`<장면>/out/`)도 git 제외입니다.
- 받았지만 최종 장면에 쓰지 않은 것도 목록에 남겼습니다(반복 중 비교용).

| 에셋 | 종류 | 장면 | 저작자(Poly Haven 표기) |
| --- | --- | --- | --- |
| [Coastal Cliff 01](https://polyhaven.com/a/coastal_cliff_01) | 모델 | 해안 | Rob Tuytel(Photography, processing), Rico Cilliers(cleanup) |
| [Coastal Cliff 02](https://polyhaven.com/a/coastal_cliff_02) | 모델 | 해안 | Rob Tuytel(All) |
| [Coast Rocks 01](https://polyhaven.com/a/coast_rocks_01) | 모델 | 해안 | Rob Tuytel(Photography, processing), Rico Cilliers(cleanup) |
| [Coast Rocks 03](https://polyhaven.com/a/coast_rocks_03) | 모델 | 해안 | Rob Tuytel(Photography, processing), Rico Cilliers(cleanup) |
| [Coast Land Rocks 03](https://polyhaven.com/a/coast_land_rocks_03) | 모델 | 해안 | Rob Tuytel(Photography, processing), Rico Cilliers(cleanup) |
| [Coast Line 01](https://polyhaven.com/a/coast_line_01) | 모델 | 해안 | Rob Tuytel(Photography, processing), Rico Cilliers(cleanup) |
| [Island Tree 02](https://polyhaven.com/a/island_tree_02) | 모델 | 해안 | Rob Tuytel(scanning, processing), Rico Cilliers(cleanup, processing) |
| [Grass Medium 02](https://polyhaven.com/a/grass_medium_02) | 모델 | 해안 | Rico Cilliers(All) |
| [Crystalline Iceplant](https://polyhaven.com/a/crystalline_iceplant) | 모델 | 해안 | James Ray Cock(modeling), Jenelle van Heerden(Photography) |
| [Namaqualand Boulder 02](https://polyhaven.com/a/namaqualand_boulder_02) | 모델 | 계곡 | Greg Zaal(Photography), Rico Cilliers(modeling) |
| [Namaqualand Boulder 03](https://polyhaven.com/a/namaqualand_boulder_03) | 모델 | 계곡 | Jenelle van Heerden(modeling), Dario Barresi(Photography) |
| [Namaqualand Boulder 04](https://polyhaven.com/a/namaqualand_boulder_04) | 모델 | 계곡 | Jenelle van Heerden(All) |
| [Namaqualand Boulder 05](https://polyhaven.com/a/namaqualand_boulder_05) | 모델 | 계곡 | Jenelle van Heerden(modeling), Dario Barresi(Photography) |
| [Namaqualand Boulder 06](https://polyhaven.com/a/namaqualand_boulder_06) | 모델 | 계곡 | Greg Zaal(Photography), Jenelle van Heerden(modeling) |
| [Namaqualand Boulders 01](https://polyhaven.com/a/namaqualand_boulders_01) | 모델 | 계곡 | Greg Zaal(Photography), Jenelle van Heerden(modeling) |
| [Namaqualand Cliff 01](https://polyhaven.com/a/namaqualand_cliff_01) | 모델 | 계곡 | Jenelle van Heerden(Photography), Rico Cilliers(modeling) |
| [Namaqualand Cliff 02](https://polyhaven.com/a/namaqualand_cliff_02) | 모델 | 계곡 | Dario Barresi(Photography), Rico Cilliers(modeling) |
| [Namaqualand Rocks 01](https://polyhaven.com/a/namaqualand_rocks_01) | 모델 | 계곡 | Greg Zaal(Photography), Jenelle van Heerden(modeling) |
| [Namaqualand Stones 01](https://polyhaven.com/a/namaqualand_stones_01) | 모델 | 계곡 | Greg Zaal(Photography), Jenelle van Heerden(modeling) |
| [Quiver Tree 02](https://polyhaven.com/a/quiver_tree_02) | 모델 | 계곡 | Dario Barresi(photography), Rico Cilliers(modeling) |
| [Dead Quiver Trunk](https://polyhaven.com/a/dead_quiver_trunk) | 모델 | 계곡 | James Ray Cock(Photography), Dario Barresi(Photography), Rico Cilliers(modeling) |
| [Wild Rooibos Bush](https://polyhaven.com/a/wild_rooibos_bush) | 모델 | 계곡 | James Ray Cock(modeling), Jenelle van Heerden(photography) |
| [Searsia Lucida](https://polyhaven.com/a/searsia_lucida) | 모델 | 계곡 | James Ray Cock(modeling), Jenelle van Heerden(Photography) |
| [Flower Gazania](https://polyhaven.com/a/flower_gazania) | 모델 | 계곡 | James Ray Cock(modeling), Jenelle van Heerden(Photography) |
| [Boulder 01](https://polyhaven.com/a/boulder_01) | 모델 | 초원 | Rico Cilliers(All) |
| [Stone 01](https://polyhaven.com/a/stone_01) | 모델 | 초원 | Dario Barresi(Photography), Rico Cilliers(photography, processing) |
| [Rock 07](https://polyhaven.com/a/rock_07) | 모델 | 초원 | Jenelle van Heerden(All) |
| [Rock 09](https://polyhaven.com/a/rock_09) | 모델 | 초원 | Jenelle van Heerden(All) |
| [Grass Medium 01](https://polyhaven.com/a/grass_medium_01) | 모델 | 초원 | Rob Tuytel(Photography), Rico Cilliers(Modeling) |
| [Dandelion 01](https://polyhaven.com/a/dandelion_01) | 모델 | 초원 | Rob Tuytel(Photography), Rico Cilliers(Modeling) |
| [Celandine 01](https://polyhaven.com/a/celandine_01) | 모델 | 초원 | Rob Tuytel(Photography), Rico Cilliers(modeling) |
| [Shrub Sorrel 01](https://polyhaven.com/a/shrub_sorrel_01) | 모델 | 초원 | Rico Cilliers(All) |
| [Coast Sand 01](https://polyhaven.com/a/coast_sand_01) | 텍스처 | 해안 | Rob Tuytel(All) |
| [Damp Beach Sand](https://polyhaven.com/a/damp_beach_sand) | 텍스처 | 해안 | Dimitrios Savva(All) |
| [Sparse Grass](https://polyhaven.com/a/sparse_grass) | 텍스처 | 해안·초원 | Amal Kumar(All) |
| [Cliff Side](https://polyhaven.com/a/cliff_side) | 텍스처 | 해안 | James Ray Cock(Photography), Jenelle van Heerden(Processing), Dario Barresi(Photography) |
| [Dry Ground 01](https://polyhaven.com/a/dry_ground_01) | 텍스처 | 계곡 | Rob Tuytel(All) |
| [Dry Ground Rocks](https://polyhaven.com/a/dry_ground_rocks) | 텍스처 | 계곡 | Rob Tuytel(All) |
| [Rock Boulder Dry](https://polyhaven.com/a/rock_boulder_dry) | 텍스처 | 계곡 | Dimitrios Savva(Photography), Rico Cilliers(Processing) |
| [Red Laterite Soil Stones](https://polyhaven.com/a/red_laterite_soil_stones) | 텍스처 | 계곡 | Amal Kumar(All) |
| [Rocky Terrain 02](https://polyhaven.com/a/rocky_terrain_02) | 텍스처 | 초원 | Amal Kumar(All) |
| [Snow 02](https://polyhaven.com/a/snow_02) | 텍스처 | 초원 | Rob Tuytel(All) |
| [Aerial Grass Rock](https://polyhaven.com/a/aerial_grass_rock) | 텍스처 | 초원 | Rob Tuytel(All) |
| [Grass Path 3](https://polyhaven.com/a/grass_path_3) | 텍스처 | 초원 | Rob Tuytel(All) |
| [Fir Sapling](https://polyhaven.com/a/fir_sapling) | 모델 | 초원 | Rob Tuytel(photography), Rico Cilliers(modeling) |
| [Fir Sapling Medium](https://polyhaven.com/a/fir_sapling_medium) | 모델 | 초원(마일스톤 1단계 추가) | Rob Tuytel(photography), Rico Cilliers(modeling) |
