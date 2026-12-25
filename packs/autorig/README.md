# pack:autorig — UniRig 자동 리깅

정적 메시에 스켈레톤과 스킨 가중치를 만듭니다. **오프라인 저작 전용**이며 게임 실행 중에는 아무것도 돌지 않습니다.

```powershell
python scripts/yunreal.py setup --packs autorig          # 가중치 5.8 GB + venv (모델 캐시)
$u = "$env:LOCALAPPDATA\YunReal\models\unirig"
& "$u\env\Scripts\python.exe" -P packs/autorig/tools/autorig.py --mesh in.glb --out out/name `
    --license CC0-1.0 --author "..." --basis "..."
python scripts/yunreal.py setup --clean-cache autorig    # 삭제
```

| 출력 | 내용 |
|---|---|
| `name.glb` | 스킨이 붙은 GLB (어떤 형태든) |
| `name.report.json` | 관절·부모·시간·VRAM |
| `name.source.json` | T/A 포즈 휴머노이드만. MCP `character.condition` 입력 → idle / walk / stop / reach 클립 |

- 입력: glTF / OBJ, Y 위, +Z 정면. NVIDIA GPU 필요(8 GB에서 확인, 골격 단계 예약 최대 6.0 GB).
- 입력 메시의 라이선스는 직접 지정합니다. 컨디셔너가 SPDX 허용 목록으로 거릅니다.
- 업스트림의 GPL 부분(`src/model/michelangelo`, `bpy`)은 받지 않습니다. 인코더는 `tools/mesh_encoder.py`(자체 구현), 복셀화는 numpy로 대체했습니다. 따라서 업스트림과 결과가 완전히 같지는 않습니다.
- 자가 검사(GPU 불필요): `& "$u\env\Scripts\python.exe" -P packs/autorig/tools/test_autorig.py`
- 측정과 한계: `docs/experiments/phase_i1/LOG.md`, `IMPOSSIBLE.md`.
