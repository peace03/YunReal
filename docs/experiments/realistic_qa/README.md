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
| 끔 (경로 D D12 `review_cam`) | `albedo` 0, `lit` 15 px(±1/255). 아래 설명 |
| 켬/끔 차이 (강도 0.6, `lit`) | 639,140 px (판자·창·기둥) |
| GPU 비용 `pbr_gbuffer` (300프레임, 3회 중앙값) | 0.249 → 0.252 ms (+0.003 ms) |
| perf_gate 경로 D (3회) | PASS: `pathd_d12_player` p50 13.03 ms, `pathd_d12_review_cam` p50 12.87 ms (한도 15.0), 대체 구체 0 |
| Vulkan 검증 (레이어 로드 확인) | 오류 0 |
| 빌드 | release·debug 성공, 우리 코드의 경고 0 |

### 경로 D의 15 px

main의 `gbuffer.slang`에 **주석 3줄만** 더한 셰이더도 같은 15 px를 냅니다(변주 코드를 넣은 빌드의 끔 화면과 0 px 차이). 셰이더 캐시의 SPIR-V를 비교하면 기본 `vs_main`은 디버그 정보를 빼면 같고, `fs_main`은 상수 선언 순서와 ID 번호만 다릅니다. 따라서 이 차이는 파일 텍스트가 바뀌면 생기는 것이며 변주 기능의 연산 때문이 아닙니다.

변주 코드는 `#ifdef YR_INSTANCE_VARIATION` 안에만 있습니다. 런타임 분기나 Slang 제네릭으로 넣으면 기본 셰이더의 명령 수가 늘었고, 진입점에서 다른 진입점을 부르면 Slang 컴파일러가 접근 위반으로 종료했습니다.

### 디버그 시험

- 최종 코드(1a698bc 위): 변주·재질·PBR·인스턴싱·피부·머리카락 관련 104개 중 103개 통과. 실패 1개는 알려진 제외 대상 `Runtime: Terrain G-Buffer pass fits the 1080p budget`입니다. #798 머리카락 그룸 시험은 첫 실행에서 한 번 실패한 뒤 두 번 통과했습니다.
- 전체 묶음(1,271개)은 90c93c8(Phase K) 시점에 모두 통과했습니다. 542개는 그 rebase 전 빌드, 729개는 rebase 뒤 빌드입니다. `sdk/ts`의 `npm ci` 누락으로 실패한 38개는 설치 후 재실행에서 통과했고, #318 폭포 시험은 첫 실행 실패 후 재실행에서 통과했습니다. 1a698bc와 셰이더 permutation 변경 뒤에는 전체를 다시 돌리지 않았습니다.

캡처: `%LOCALAPPDATA%\YunReal\city_qa_shots\instance_variation\` (`variation_on.png` / `variation_off.png` / `on_off_sheet.png` / `pathd_tiles.png`).

한계와 못 맞춘 항목은 [IMPOSSIBLE.md](IMPOSSIBLE.md)에 적었습니다.
