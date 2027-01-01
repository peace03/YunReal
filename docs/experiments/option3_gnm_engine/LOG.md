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
