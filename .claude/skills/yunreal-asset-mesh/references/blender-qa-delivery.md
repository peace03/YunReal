# Blender 오프라인 QA 도구 및 납품 파일 검증 (`tools/blender_qa/`)

원본 참고: `EL4CTEO/blender-skills` (`verify-delivery.md` 및 자산 QA·최적화·UV 스크립트, MIT).
YunReal의 `asset.import` → `asset.condition`(Asset Conditioner) → `mesh.lint` 앞단에서 `.blend` 원본의 지오메트리·UV·LOD·예산 결함을 미리 걸러내는 절차입니다.

## 1. Asset Conditioner 앞단 호출 순서

`tools/blender_qa/run_qa.py` 래퍼는 `blender --background --factory-startup --python-exit-code 1`로 실행하고 `@@JSON@@` 결과를 파싱합니다.

```powershell
# 1) 종합 메시·UV·머티리얼 QA (비다양체·열린 모서리·스케일 미적용·N-gon 등)
python -P tools/blender_qa/run_qa.py --tool qa_check --blend asset.blend --require-pass -- --profile game

# 2) 폴리곤·드로우콜·텍스처 메모리 예산 집계 (mobile | roblox | web | vr | console | pc)
python -P tools/blender_qa/run_qa.py --tool mesh_stats --blend asset.blend -- --budget pc

# 3) UV 텍셀 밀도 측정/균일화 및 패킹
python -P tools/blender_qa/run_qa.py --tool texel_density --blend asset.blend -- --res 2048
python -P tools/blender_qa/run_qa.py --tool uv_pack --blend asset.blend -- --method smart --save out/packed.blend

# 4) LOD 체인 생성 (엔진 mesh.optimize 대신 오프라인 LOD가 필요할 때)
python -P tools/blender_qa/run_qa.py --tool make_lods --blend asset.blend -- --ratios 0.5 0.25 --save out/lods.blend

# 5) 다각도 리뷰 시트 PNG (GPU 경합 회피 시 cycles-cpu 저해상도 사용)
python -P tools/blender_qa/run_qa.py --tool review_shots --blend asset.blend -- --engine cycles-cpu --samples 4 --res 128 --out out/review.png
```

- 위 단계 통과 후 glTF/GLB로 내보내고, YunReal 엔진에서 `asset.import` → `asset.condition` → `mesh.lint` 순서로 최종 검증합니다.
- `--save <path>.blend`는 지정한 경로에 `.blend`를 덮어쓰므로 원본 보존을 위해 `out/` 등 별도 경로를 지정합니다.

## 2. 납품 파일 독립 검증 원칙 (`verify-delivery` 핵심)

- **원본 씬과 분리 검증**: 내보낸 GLB/FBX는 빈 세션(또는 엔진 `asset.import` + `asset.condition`)에서 다시 열어 독립적으로 치수·트라이앵글·재질·UV를 확인합니다.
- **치수·피벗**: 월드 바운딩 박스 XYZ(m)를 규격과 비교(허용 오차 기본 1% 또는 절대 하한 0.01 mm, 배치 중심 오차 2 mm 이내). 피벗과 전방/상방 축은 별도 확인합니다.
- **단일 타일 UV**: 모든 좌표가 유한하고 `[0, 1]` 범위 내이며 면적 0인 붕괴 삼각형이 없어야 합니다(타일링·트림 시트 제외).
- **재질 수**: 실제 면에 할당된 고유 머티리얼 수를 예산 내로 제한하고 미할당 슬롯을 정리합니다.
- **Blender 재임포트 통과 ≠ 엔진 통과**: Blender에서 통과해도 최종 판정은 반드시 YunReal `asset.import`·`asset.condition`·`mesh.lint`로 확정합니다.

## 3. 납품 결함 증상별 점검표

| 증상 | 먼저 확인할 항목 |
|---|---|
| 세 축이 모두 100배 차이 | 원본 단위 스케일, 내보내기 단위 메타데이터, 임포터 스케일 설정 |
| X/Y 뒤바뀜 또는 높이↔깊이 반전 | 전방/상방 축 변환(+Y up vs +Z up) 및 기준 좌표계 |
| 지오메트리 누락 또는 중복 | 내보내기 대상 목록, 숨겨진 LOD/컬렉션 가시성, 미적용 모디파이어 |
| 재질·텍스처 누락 | 면 할당 여부, 외부 텍스처 경로·임베드 여부, 색 공간(sRGB vs Linear) |
| Blender 재임포트 정상, 엔진만 이상 | glTF 확장·압축(meshoptimizer/Draco), 머티리얼 규약, 노멀 방향 |
