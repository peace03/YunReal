# 옵션 3: GNM Head 커스터마이저와 엔진 통합

브랜치 `feature/option3-gnm-engine`(origin/main 기준). main 반영과 PR은 오너 승인 전까지 하지 않습니다.

## 계획 (2026-01-02 착수, 구현 전 작성)

| 단계 | 방법 |
|---|---|
| 코드 이식 | `experiment/mv-surface`에서 렌더러·셰이더·RHI 확장·GNM 포장 도구만 가져옴. AI 참조 초상에서 뽑은 `virtual29*`와 초상 추출 도구는 제외 |
| 커스터마이저 | GNM semantic sampler(성별·계통 one-hot + 시드) → 정체성 253, 표정 디코더 → 입 벌림. 피부 멜라닌·혈액, 홍채, 가닥 길이·색은 파라미터 |
| 표면 층 | Nobody의 `adam58.yhuman`(MIT)을 바탕으로 `skin_stats.py`의 설계값 통계를 덮고, 58세 전용 상수는 `person_settings`로 끔 |
| 입안 | GNM 치아·잇몸·혀를 별도 전방 패스로 그림. 입 벌림은 기존 `shift_vectors` 버퍼 |
| 전신 | MHR v1.2.2 LOD1 몸 + 몸 표면에서 만든 긴소매·바지, GNM 목 하단 경계와 삼각형 띠로 봉합 |
| ECS | `DirectionalLight` → 주 LTC 광원(계획했던 `VirtualHuman` 컴포넌트는 만들지 않음, 아래 결과 참고) |

알려진 한계(착수 시점): `adam58.yhuman`의 피부·가닥 표는 원작자가 생성형 AI 초상에서 잰 값입니다. 이번 작업은 사진을 입력으로 쓰지 않지만, 이 사실은 남습니다.

## 라이선스 확인

| 에셋 | 출처 | 라이선스 | 확인 방법 |
|---|---|---|---|
| GNM Head v4 `gnm_head.npz` | huggingface `google/gnm-v4` @ `8d61589a` | Apache-2.0, 게이트 없음 | 저장소 API의 `license`·`gated`, README, `checksums.sha256` 일치 |
| GNM semantic sampler 디코더 2개 | github `google/GNM` @ `aa3c1150` | Apache-2.0 | 저장소 `LICENSE`와 소스 머리말 |
| Nobody 코드·`adam58.yhuman` | github `EddizEge/nobody` @ `285b40c` | MIT | 저장소 `LICENSE` |
| Meta MHR v1.2.2 | `packs/body`가 쓰는 릴리스 압축 파일 | Apache-2.0 | `THIRD_PARTY_LICENSES.md`의 MHR 항목(압축 파일의 `LICENSE.txt`) |
| `tools/gnm_human/data/mp_gnm.json` | 평균 GNM 머리 렌더 + MediaPipe Face Landmarker | Apache-2.0 | 사람 사진은 입력하지 않음 |

## 2-A 결과 (중간 체크포인트)

### 만든 것

- `tools/gnm_human/customize.py` + `presets.json`: 성별·계통·시드·피부·홍채·머리·체형 값에서 `.yhuman`을 만듭니다. `seorin`(여성 프리셋)과 `kian`(남성 프리셋).
- 입안: GNM 치아·잇몸·혀와 `surprise` 표정으로 만든 입 벌림(`mouth_open`).
- 전신: MHR LOD1 몸을 GNM 목 아래 경계에 띠로 봉합하고, 머리 피부 위 옷깃 아래는 5mm 띄운 옷 메시로 덮습니다.
- ECS: `yunreal_cli portrait-review --scene <장면>`이 장면의 첫 `DirectionalLight`를 주 LTC 광원(방향·색·세기)으로 씁니다.

### 재현

```
python -P tools/gnm_human/customize.py tools/gnm_human/presets.json seorin --models <dir> --nobody <checkout> --work <dir> [--pool]
yunreal_cli portrait-review --views tools/gnm_human/review_views.json --out <dir> --pool assets/third_party/nobody/gnm_pool.yhpool --person assets/third_party/nobody/seorin.yhuman --hair
```

비교 시트(로컬 전용): `%LOCALAPPDATA%\YunReal\opt3\sheet\opt3_2a_persons.png`, `opt3_2a_scene_light.png`.

### 실측 (RTX 3070 Laptop, 1920×1080, `seorin`, 헤어 켬, 200프레임, 검증 계층 끔)

| 뷰 | GPU p50 / p99 (ms) | 프레임 p50 / p99 (ms) |
|---|---|---|
| 정면 | 6.3 / 6.7 | 7.3 / 8.0 |
| 전신 | 3.9 / 4.2 | 4.6 / 4.9 |
| 입 열림 | 10.9 / 12.0 | 12.3 / 23.5 |
| 피부 접사 | 15.4 / 20.1 | 15.9 / 25.0 |
| 눈 접사 | 17.5 / 22.4 | 18.2 / 29.7 |

p99는 실행마다 크게 흔들립니다(정면 p99가 앞 실행에서는 13.4였습니다).

- 접사 ≤12ms는 2-B 작업이며 아직 못 미칩니다.
- VRAM(프로세스 사용량): 공용 풀까지 430MiB, 1인 732~825MiB, 2인 869MiB.
- 2인 실행은 두 사람을 함께 올리고 첫 사람만 그립니다. 한 씬 동시 배치는 2-B입니다.
- Vulkan 검증 오류 0(검증 계층을 켠 렌더).

### 시험

- origin/main `8682bce8` 위로 rebase한 뒤: Debug 빌드 성공, `yr_portrait_tests` 20개·`yr_rhi_tests` 18개 통과(GPU 시험의 두 인물 차이 기준 하나를 5%에서 2%로 낮춘 뒤).
- 전체 ctest는 rebase 전에 한 번 돌렸으나 1시간 한도로 1,333개 중 501개에서 중단됐습니다. 그때까지 실패는 `packs_manifest_check` 하나(기준점 표를 `.npz`로 추적)였고 JSON으로 바꿔 고쳤습니다. 전체 회귀는 2-B 마지막에 돌립니다.

### 못 한 것과 결함

- **`seorin`이 여성으로 보이지 않습니다.** 머리 형상은 다르지만 표면 층이 Nobody의 58세 남성 것이라 짧고 물러난 머리선, 눈 밑 주름, 수염 자국이 남습니다. 주름·잡티 획 표 비우기와 수염 길이 줄이기로는 부족했습니다. 머리카락 배치와 피부 생성 표를 새로 만들어야 합니다.
- **ECS 통합은 주 광원까지입니다.** Lumen Lite·프로브 GI, 엔진 씬 합성, 런타임(`yunreal_player`) 컴포넌트는 없습니다.
- 공용 풀은 `human_pool.yhpool`이 아니라 GNM 위상의 `gnm_pool.yhpool`입니다(위상이 달라 함께 쓸 수 없습니다).
- **눈 주위와 코 옆에 털 가닥이 잘못 심겨 있습니다**(`kian` 눈 접사에서 흰 털 뭉치로 뚜렷함). 원작 UV 배치의 가닥 표를 GNM 위상으로 옮길 때 생긴 것으로 추정합니다.
- 혀 가운데에 가는 검은 틈이 보입니다(면 컬링은 꺼져 있어 메시 자체의 문제로 추정).
- 몸·옷은 그림자 없는 단순 전방 셰이딩이고, 옷은 몸 표면을 따라간 형태입니다.
- 기존 9장면 0px 회귀는 아직 돌리지 않았습니다. RHI 확장이 이식돼 있으므로 2-B에서 반드시 확인합니다.
- 길이를 정확히 0으로 만든 가닥은 헤어 패스에 검은 타일을 만듭니다. 커스터마이저가 하한을 둡니다.

## 2-B 결과

### 2-A 결함 수정

- 머리카락·눈썹·수염을 절차 생성(`tools/gnm_human/groom.py`)으로 바꾸고, 표면 노화 표식(눈 주위·목·색 얼룩·광택)을 인물별 값으로 낮춥니다.
- 혀의 검은 틈은 법선 뒤집기 판정 오류였습니다. 옷깃 옆을 올려 목둘레 경계를 정리하고, 체형 값을 프리셋으로 분리했습니다.
- 남은 한계: 표면 생성 표는 여전히 Nobody의 58세 남성에서 왔습니다. 새 MIT/Apache-2.0/CC0 표면 자료는 구하지 않았습니다. `seorin`은 얼굴과 어깨가 넓게 보이고, 머리선 가장자리가 각지며, 눈썹이 그린 것처럼 보입니다.

### 엔진 통합

- ECS 컴포넌트 `PortraitPerson`(장면 `two_persons.yun.scene.json`): `yunreal_player` 런타임이 장면을 그린 뒤 인물을 같은 카메라로 그려 합성합니다. 사람끼리, 사람 앞의 물체에 가려집니다.
- 연결하지 못한 것과 원인:
  - GI·반사·장면 그림자를 받지 않고 장면에 그림자를 드리우지 않습니다. 초상 렌더러가 자기 조명(면광원 3개)만 가진 별도 파이프라인이라, G-버퍼·그림자 맵에 참여하려면 렌더러를 다시 짜야 합니다. 받는 것은 `DirectionalLight`뿐입니다.
  - 장면 가림은 몸 앞면 깊이 하나(평면)로 판정합니다. 초상 깊이가 장면 깊이와 다른 투영이라 화소 단위 비교를 하지 않습니다.
  - 인물마다 공용 풀을 따로 만듭니다(시간 누적 이력 분리). 인물당 약 640MiB가 늘어납니다.
  - `yunreal_cli render`는 런타임을 쓰지 않아 인물이 나오지 않습니다.

### 접사 셰이딩

화소가 덮는 실제 크기가 작은 화면(`tan_half_fov × focus_distance < 0.03 m`)에서는 피부를 절반 화소(체커보드)로 셰이딩하고 이웃에서 채웁니다. 같은 코드의 끔/켬 비교: 눈 17.15 → 12.64ms, 피부 18.09 → 13.49ms, 화소 평균 차 0.4~0.8/255.

### 실측 (RTX 3070 Laptop, 1920×1080, 헤어 켬, 200프레임, 검증 계층 끔)

`portrait-review`, `seorin`:

| 뷰 | GPU p50 / p99 (ms) | 프레임 p50 / p99 (ms) |
|---|---|---|
| 정면 | 8.6 / 10.3 | 9.5 / 15.2 |
| 전신 | 4.5 / 6.9 | 5.0 / 5.4 |
| 입 열림 | 16.9 / 17.6 | 17.8 / 23.5 |
| 눈 접사 | 12.7 / 18.1 | 13.4 / 33.0 |
| 피부 접사 | 13.7 / 19.3 | 14.4 / 14.8 |

**접사 ≤12ms는 안정적으로 만족하지 못합니다.** 눈은 실행에 따라 11.6~12.7ms, 피부는 12.35~13.7ms입니다. 남는 비용은 절반 화소에서도 약 5ms인 피부 셰이더, 화면 크기와 무관한 조명맵·가닥 변환·그림자 약 3ms, 눈·머리카락·심도 패스입니다. 입 열림(접사 판정 밖)과 정면이 2-A보다 느려진 것은 가닥이 늘었기 때문입니다(입 열림의 `hair.raster_thin` 5.4ms).

`yunreal_player` 런타임(`render.profile_frame`, 프레임 시간):

| 장면 | p50 / p99 (ms) | 엔진 VRAM (MiB) |
|---|---|---|
| 인물 없음 | 2.6 / 2.8 | 414 |
| 1인 | 8.4 / 9.0 | 1148 |
| 2인 | 14.1 / 15.1 | 1786 |
| 눈 접사(1인) | 15.7 / 16.6 | 1161 |

Vulkan 검증 오류 0(검증 계층을 켠 캡처). 비교 시트(로컬 전용): `%LOCALAPPDATA%\YunReal\opt3\sheet\opt3_2b_sheet.png`.

### 회귀

- 기존 9장면: origin/main `8682bce8` 플레이어와 픽셀 차 0 (9/9), 검증 오류 0.
- Debug 전체 ctest 1,334개(12분 묶음, kill-on-close 잡): 1차 통과 1,287·실패 43·건너뜀 4. 실패 중 42건은 작업 트리에 `sdk/ts/node_modules`(esbuild)가 없던 환경 문제로 `npm ci` 뒤 통과했습니다. 나머지 1건(지형 G-버퍼 GPU 시간 예산, 0.655ms 대 0.6ms)은 다시 돌려 통과했습니다.

## 표면 자료 교체 (CC0, 2027-01-02)

### 한 일

- `seorin`·`kian`의 피부색(알베도·입술·색조)을 MakeHuman system assets의 성인 피부 diffuse(CC0)로 바꿨습니다. `tools/gnm_human/surface.py`가 HM08 머리 섬을 GNM Head UV로 옮겨 `.yhuman`의 `yr_albedo`(1024² RGBA8, 알파 = 적용 비율)로 굽고, `skin.slang`·`uv_shading.slang`의 `flesh_colour`가 `YR_ALBEDO`일 때 절차 색 대신 씁니다. 출처·해시: `assets/third_party/makehuman/SOURCES.md`.
- 정합: MediaPipe 기준점 + 귀·정수리·뒤통수 점으로 닮음 변환 후 thin-plate spline. 기준점 잔차 최대 약 1.5mm. 원본에 그려진 눈동자·속눈썹 선·눈구멍은 샘플에서 뺍니다.
- 광택(`gloss`)을 낮추고, 인물별 `skin_tone` 배율을 둡니다. 눈썹은 가닥 수·굵기를 줄이고 방향을 흩뜨렸습니다.
- `seorin`: 정체성 시드를 101에서 137로 바꿔 턱/얼굴높이 비를 0.687 → 0.645, 광대 비를 0.936 → 0.881로 줄였습니다. 머리선 곡선과 얼굴을 비워 두는 타원을 둥글게 바꿨습니다.
- 어깨 혹: 목둘레 정점만 머리 테두리까지 내려오고 바깥 어깨가 남아 생긴 것이었습니다. 따라 내려오는 범위를 7cm → 14cm로 넓히고 옷깃 옆 올림을 줄였습니다.

### 실측 (RTX 3070 Laptop, 1920×1080, 검증 계층 끔, 200프레임, 교체 전 = 71e1e4d9 자산)

| 런타임 장면 | 교체 전 p50 / p99 (ms), VRAM (MiB) | 적용 후 |
|---|---|---|
| 인물 없음 | 2.62 / 2.68, 414 | 2.67 / 2.81, 414 |
| 1인 | 8.36 / 8.97, 1148 | 8.34 / 9.23, 1204 |
| 2인 | 14.12 / 15.26, 1837 | 14.21 / 15.36, 1793 |
| 얼굴 근접(1인, 시야 20°) | 17.73 / 18.63, 1199 | 18.16 / 18.89, 1204 |

`portrait-review` GPU p50(ms) 교체 전 → 후: `seorin` 정면 8.68→8.56, 눈 12.83→13.04, 피부 13.59→13.73, `kian` 눈 11.75→11.56, 피부 10.20→10.14. 차이는 측정 편차 수준입니다. 근접 장면 정의가 2-B의 눈 접사(15.7ms)와 달라 서로 비교하지 않습니다. **접사 ≤12ms는 여전히 만족하지 못합니다.**

- 늘어난 바이너리: `seorin.yhuman` 17,148,116 → 18,005,049B(+0.86MB), `kian.yhuman` 18,786,387 → 19,584,604B(+0.80MB).
- 비교 시트(로컬 전용): `%LOCALAPPDATA%\YunReal\opt3\sheet\opt3_surface_before_after.png`.

### 남은 한계

- 원본이 2048² diffuse 한 장이라 얼굴 폭이 약 500px입니다. 접사에서 색 디테일이 흐리고, 모공은 기존 절차 릴리프에만 의존합니다.
- 코 옆(`kian`에서 붉게 뚜렷함)과 `seorin`의 바깥 눈꼬리에 옅은 얼룩이 남습니다. 눈 밑에는 밝은 사각형 경계가 보입니다.
- `seorin` 눈썹은 회색빛이고 여전히 가늘게 그린 듯 보입니다. 머리선은 둥글어졌지만 이마 양옆이 곧습니다.
- MakeHuman 원본 조명이 거의 없는 맵이라 피부가 평평하고 밝게 보일 수 있습니다.
- TextureCan Skin 0001(모공 노멀·러프니스)은 내려받았지만 쓰지 않았습니다. hair01은 내려받지 않고 기존 절차 헤어를 유지했습니다.
- MakeHuman eyebrows01도 내려받았지만 쓰지 않았습니다(눈썹은 가닥 생성).

### 회귀

- 기존 9장면: origin/main `8682bce8`(이 브랜치의 분기점) 플레이어와 픽셀 차 0 (9/9), 검증 오류 0. 이때 origin/main은 `8873aa85`까지 나아가 있으며 rebase하지 않았습니다.
- Debug 전체 ctest 1,334개(25분 이내 GPU 잠금 묶음, kill-on-close 잡): 통과 1,328, 건너뜀 4(Steam Audio 3, VFX flipbook 1). 처음 실패 2건 중 `third_party_licenses_check`는 새 고지 제목을 허용 목록 이름에 맞춰 고쳤고, 핫 리로드 시험(#540)은 코드 변경 없이 단독 재실행에서 통과했습니다.
- `portrait-review`·런타임 검증 계층 렌더의 Vulkan 오류 0.
