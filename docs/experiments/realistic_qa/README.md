# 실사 씬·QA 경량 보강 (2026-12-27)

참고 출처: [Prithvi-Web/cinematic-city-blender](https://github.com/Prithvi-Web/cinematic-city-blender) (MIT). 작업 방식(그레이박스 선고정, 1:1 크롭 검수, 보폭-속도 동기화, 반복 물체 변주)만 참고했고 코드·에셋은 복사하지 않았습니다. 매치무브와 그림자 역산은 범위 밖입니다.

## 추가한 것

- **`per_instance_variation`** (재질 스칼라, `material.write` 파라미터, 0~1, 기본 0): GPU 인스턴싱 배치마다 알베도 색조(±14°)·명도(±25%)·러프니스(±0.2)를 달리합니다(괄호는 강도 1). 시드는 SV_InstanceID가 아니라 엔티티·노드의 영속 키 해시입니다. 드로우 안의 순번은 LOD 전환과 스트리밍에서 바뀌어 색이 튀기 때문입니다.
- **`scripts/contact_sheet.py --tile-crop [--region X,Y[,W,H]]`**: 프레임 1장을 축소 없이 잘라 라벨 시트로 만듭니다. `--self-test`(CTest `contact_sheet_selftest`)가 픽셀 일치를 검사합니다.
- 스킬: `yunreal-scene`(그레이박스 선고정, 변주), `yunreal-quality-loop`(타일 크롭), `yunreal-world`(보폭-속도 동기화).

## 재현

```powershell
python -P docs/experiments/realistic_qa/make_scene.py    # 검증 장면 다시 쓰기
git archive origin/main shaders -o base.tar              # 임시 폴더에 풀어 기준 셰이더로 사용
python -P docs/experiments/realistic_qa/verify.py <기준 셰이더가 있는 폴더> <출력 폴더>
```

## 결과

측정 환경: RTX 3070 Laptop, 1920×1080, 2026-12-27. `origin/main` 1a698bc(Phase J-3b) 위에서, GPU 잠금을 잡고 다른 플레이어가 없을 때 잰 값입니다.

| 항목 | 결과 |
| :--- | :--- |
| 끔 0px (검증 장면, main 셰이더 대비 `lit`·`albedo`) | 다른 픽셀 0 |
| 끔 0px (경로 D D12 `review_cam`, 9610a30 재측정) | `lit`·`albedo` 다른 픽셀 0 |
| 켬/끔 차이 (강도 0.6, `lit`) | 639,140 px (판자·창·기둥) |
| GPU 비용 `pbr_gbuffer` (300프레임, 3회 중앙값) | 0.249 → 0.252 ms (+0.003 ms) |
| perf_gate 경로 D (3회) | PASS: `pathd_d12_player` p50 13.03 ms, `pathd_d12_review_cam` p50 12.87 ms (한도 15.0), 대체 구체 0 |
| Vulkan 검증 (레이어 로드 확인) | 오류 0 |
| 빌드 | release·debug 성공, 우리 코드의 경고 0 |

### 경로 D에서 본 15 px 편차 (`lit`, ±1/255, `albedo`는 항상 0)

| 측정 | 기준(main 셰이더)끼리 | 기준 대 변주 빌드 끔 | 기준 대 main+주석 3줄 |
| :--- | ---: | ---: | ---: |
| 90c93c8 시점 | 15 px | 0 px | - |
| 1a698bc 위, 첫 측정 | 0 px | 15 px | 15 px (주석 화면 = 변주 빌드 화면, 이때 주석 사본은 줄바꿈도 LF로 바뀜) |
| 9610a30 재측정 | 0 px | 0 px | 0 px (CRLF 유지, 3줄 추가만) |

같은 셰이더에서도 두 가지 화면이 나온 적이 있고(첫 행), 변주 코드 없이 텍스트만 바꾼 main 셰이더도 15 px 쪽 화면을 냈습니다(둘째 행). 그래서 변주 코드 때문이 아니라고 판단합니다. 어느 조건에서 어느 화면이 나오는지는 확인하지 못했습니다.

변주 코드는 `#ifdef YR_INSTANCE_VARIATION` 안에만 있습니다. 런타임 분기나 Slang 제네릭으로 넣으면 기본 셰이더의 명령 수가 늘었고, 진입점에서 다른 진입점을 부르면 Slang 컴파일러가 접근 위반으로 종료했습니다.

### 디버그 시험

9610a30(Phase J-3b + Phase K + 이 작업)에서 1,279개 전체를 다시 돌렸습니다: 통과 1,274, 건너뜀 4(Steam Audio 3, VFX 플립북 1), 실패 1. 실패는 알려진 제외 대상 `Runtime: Terrain G-Buffer pass fits the 1080p budget on a discrete GPU`(#1135)입니다.

캡처: `%LOCALAPPDATA%\YunReal\city_qa_shots\instance_variation\` (`variation_on.png` / `variation_off.png` / `on_off_sheet.png` / `pathd_tiles.png`).

한계와 못 맞춘 항목은 [IMPOSSIBLE.md](IMPOSSIBLE.md)에 적었습니다.
