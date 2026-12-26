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

측정 환경: RTX 3070 Laptop, 1920×1080, 2026-12-27.

| 항목 | 결과 |
| :--- | :--- |
| 끔 0px (검증 장면, origin/main 셰이더 대비 `lit`·`albedo`) | 다른 픽셀 0 |
| 끔 0px (경로 D D12 `review_cam`, 같은 비교) | 다른 픽셀 0 |
| 켬/끔 차이 (강도 0.6, `lit`) | 639,140 px (판자·창·기둥) |
| GPU 비용 `pbr_gbuffer` (300프레임, 3회 중앙값) | 0.245 → 0.248 ms (+0.003 ms). 다른 작업이 돌던 첫 측정은 0.219 → 0.236 ms |
| 전체 GPU | 2.275 → 2.324 ms, p50 2.771 → 2.772 ms |
| perf_gate 경로 D (3회) | PASS: `pathd_d12_player` p50 13.81 ms, `pathd_d12_review_cam` p50 12.97 ms (한도 15.0), 대체 구체 0 |
| Vulkan 검증 (레이어 로드 확인) | 오류 0 |

캡처: `%LOCALAPPDATA%\YunReal\city_qa_shots\instance_variation\` (`variation_on.png` / `variation_off.png` / `on_off_sheet.png` / `pathd_tiles.png`).

한계와 못 맞춘 항목은 [IMPOSSIBLE.md](IMPOSSIBLE.md)에 적었습니다.
