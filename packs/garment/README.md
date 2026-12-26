# pack:garment — GarmentCode 재봉 패턴 의복

캐릭터 메시를 실측해 2D 재봉 패턴을 만들고, 사각형 메시(UV·봉제선·앵커)로 바꿔 엔진의 XPBD 의복 솔버에 입힙니다. 원단(면 저지·데님) PBR 텍스처도 직접 굽습니다. **가중치는 없습니다.**

```powershell
python scripts/yunreal.py setup --packs garment
$py = "$env:LOCALAPPDATA\YunReal\models\garmentcode\env\Scripts\python.exe"
# 1. 실측 → 패턴 → 메시
& $py -P packs/garment/tools/garment_gen.py --character samples/skyline42/characters/skyline_android.glb `
    --design pants --material garments/pants.yun.mat.json --out samples/skyline42/garments/pants.garment.json
# 2. 원단 텍스처와 .yun.mat.json (GarmentCode 불필요, numpy + Pillow)
& $py -P packs/garment/tools/fabric_bake.py --garment samples/skyline42/garments/pants.garment.json `
    --fabric denim --out-dir samples/skyline42/garments
# 3. 엔진에서 보기
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player -Preset windows-msvc-release -- --scene samples/skyline42/skyline42_i1b_garment.yun.scene.json
```

- `--design`: `tshirt`, `tshirt_skirt`(원피스, 기본), `skirt`, `pants`. `--set path=value`로 설계 값, `--edge-cm`로 메시 간격(기본 2.5), `--pattern`으로 기존 `*_specification.json`.
- 출력: `.garment.json`(엔진 입력), `.obj`, `.pattern.json`.
- `--fabric`: `denim`, `jersey`. `--color r,g,b`로 바탕색 변경. 결과물은 절차 생성이고 CC0입니다.
- 엔진: `SkinnedCharacter.garments`에 장면 기준 경로를 안쪽 옷부터 쉼표로 적습니다. MCP `character.drive {"garments": "..."}`로 갈아입히고, 빈 문자열이면 벗습니다(기본값, 비용 0).
- C++: `parse_sewn_pattern` → `build_sewn_garment` → `make_xpbd_garment` / `update_sewn_display` (`yunreal/animation/garment.hpp`).

## 치수를 재는 방법 (`body_measure.py`)

메시를 수평면으로 잘라 줄자처럼 볼록 둘레를 잽니다(가슴·허리·엉덩이·허벅지, 앞뒤 몫 분리). 어깨 끝·목 밑·겨드랑이·가랑이·자연 허리는 메시와 관절에서 찾고, GarmentCode `body_measurements` 키에 1:1로 넣습니다. 둘레에는 피부에서 0.5 cm 띄운 몫(+3.1 cm)이, 옷에는 `EASE`의 여유분이 더해집니다.

## 체형이 바뀌면 다시 맞추기 (`garment_refit.py`)

신체 치수 JSON(`schemas/yun.body_measurements.schema.json`)이 바뀌면 기존 `.garment.json`의 패턴을 새 몸에 맞춰 **다시 제도**합니다. 옷을 늘리는 것이 아니라 여유분·기장 규칙·봉제선이 설계 그대로인 새 패턴이 나옵니다. 오프라인 제작·베이크용입니다.

```powershell
# 몸 메시에서 치수 재기 (다른 트랙이 같은 스키마로 내보낸 JSON을 써도 됩니다)
& $py -P packs/garment/tools/garment_refit.py --character body.glb --write-measurements body.json
# 다시 맞추기: 입력이 그대로면 아무것도 쓰지 않습니다
& $py -P packs/garment/tools/garment_refit.py --character body.glb --measurements body.json `
    --garment samples/skyline42/garments/pants.garment.json samples/skyline42/garments/tshirt.garment.json --out-dir out
```

- `--check`: 낡은 출력이 있으면 종료 코드 3, 파일은 쓰지 않습니다. `--watch`: 입력이 바뀔 때마다 다시 맞춥니다.
- GLB가 이미 그 체형이면 스키마에 없는 세부 치수도 그 메시에서 잽니다. GLB가 아직 기본 체형이면 스키마의 8개 치수 비율로 세부 치수를 환산합니다(정확도 차이: `docs/experiments/phase_j3/LOG.md`).
- 기본 체형 치수로 다시 맞추면 저장소의 기존 의복과 같은 파일이 나옵니다.

## 앵커 (`reach_m`)

정점마다 드레이프된 피부 지점에서 떨어질 수 있는 거리(m)입니다. 허리선 0(고정), 허리 밴드 0.012, 어깨 솔기 0.008~0.05, 나머지 -1(자유).

업스트림 시뮬레이터(Warp 포크)·CGAL·CairoSVG·SMPL 기반 몸 메시는 설치하지 않습니다. 측정·한계: `docs/experiments/phase_i1b/`.
