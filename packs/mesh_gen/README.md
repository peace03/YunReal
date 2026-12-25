# pack:mesh-gen — TRELLIS 이미지 → 3D (8 GB GPU)

배경이 투명한 이미지 한 장을 텍스처 GLB로 만듭니다. **오프라인 저작 전용**입니다.

```powershell
python scripts/yunreal.py setup --packs mesh-gen          # 가중치 3.9 GB + venv
$m = "$env:LOCALAPPDATA\YunReal\models\trellis-image-large"
& "$m\env\Scripts\python.exe" -P packs/mesh_gen/tools/image_to_3d.py --image in.png --out out/thing.glb
build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe trellis import out/thing.glb --out assets/thing --max-triangles 30000
```

- 옵션: `--white-bg`(단색 배경 제거), `--seed`, `--steps`, `--triangles`, `--texture-size`, `--vram-cap-mib`(기본 7400; 넘치면 시스템 메모리로 새지 않고 실패).
- 모델은 한 번에 하나만 GPU에 올리고, FlexiCubes 추출은 CPU에서 합니다.
- 출력은 base color + 상수 roughness/metallic입니다. TRELLIS 1은 PBR 맵을 예측하지 않습니다.
- 업스트림의 연구용 렌더러(nvdiffrast 등)와 LGPL `easydict`는 설치하지 않습니다.
- 비상업 코드(DINOv2의 Cell-DINO·X-Ray DINO, TRELLIS의 Inria Gaussian)는 sparse checkout에서 제외합니다. 그래서 DINOv2는 `torch.hub.load` 대신 `dinov2.hub.backbones`를 직접 import합니다.
- 측정값: `docs/experiments/phase_i1/LOG.md`.
