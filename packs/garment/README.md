# pack:garment — GarmentCode 재봉 패턴 의복

2D 재봉 패턴(JSON 파라미터)을 사각형 메시(UV·봉제선)로 만들고, 엔진의 XPBD 의복 솔버에 올립니다. **가중치는 없습니다.**

```powershell
python scripts/yunreal.py setup --packs garment
$g = "$env:LOCALAPPDATA\YunReal\models\garmentcode"
& "$g\env\Scripts\python.exe" -P packs/garment/tools/garment_gen.py `
    --character samples/skyline42/characters/skyline_android.glb --design tshirt_skirt --out out/outfit.garment.json
```

- `--design`: `tshirt`, `tshirt_skirt`(기본), `skirt`, `pants`. `--set path=value`로 설계 값 변경, `--edge-cm`로 메시 해상도 변경, `--pattern`으로 기존 `*_specification.json` 메시화.
- 출력: `.garment.json`(엔진 입력), `.obj`, `.pattern.json`. 몸 치수는 캐릭터 GLB에서 잽니다.
- 엔진: `parse_sewn_pattern` → `build_sewn_garment` → `make_xpbd_garment` (`yunreal/animation/garment.hpp`). C++ API만 있고 MCP 도구·장면 컴포넌트는 없습니다.
- 업스트림 시뮬레이터(Warp 포크)·CGAL·CairoSVG·SMPL 기반 몸 메시는 설치하지 않습니다.
- 한계(몸 뚫림·신장·비용): `docs/experiments/phase_i1/IMPOSSIBLE.md`.
