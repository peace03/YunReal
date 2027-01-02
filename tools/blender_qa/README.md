# YunReal Blender 오프라인 QA 도구 (`tools/blender_qa/`)

YunReal의 `asset.condition`(Asset Conditioner) 및 `character.condition`·`rig.qa`·`anim.qa` 파이프라인 **앞단**에서 `.blend` 원본 에셋의 메시·UV·LOD·리그·루프·리타깃 결함을 헤드리스로 점검·정리하는 도구 모음입니다.

## 포함된 스크립트

| 스크립트 | 용도 |
|---|---|
| `qa_check.py` | 비다양체·열린 모서리·법선 뒤집힘·미적용 스케일·N-gon·UV·머티리얼 종합 QA |
| `review_shots.py` | 다각도 리뷰 시트 PNG 생성(`workbench` 또는 순수 CPU `cycles-cpu`) |
| `make_lods.py` | 데시메이트 기반 LOD 체인 생성 및 정점 정리 |
| `mesh_stats.py` | 트라이앵글·드로우콜·텍스처 메모리 예산(`mobile`/`roblox`/`web`/`vr`/`console`/`pc`) 집계 |
| `texel_density.py` | UV 텍셀 밀도(px/m) 측정 및 목표 밀도 균일화 |
| `uv_pack.py` | UV 언랩(심/스마트 프로젝트) 및 여백 패킹 |
| `rig_check.py` | 본 계층·대칭·롤·제약 및 스킨 가중치(최대 영향 수·정규화·비대칭) 검사(`--fix` 지원) |
| `stress_poses.py` | 스키닝 깨짐 확인용 극단 관절 포즈 타임라인 생성/제거 |
| `loop_check.py` | 애니메이션 첫/끝 프레임 연속성 및 루트 이동 보정 검사(`--fix` 지원) |
| `retarget.py` | 소스→타깃 아마추어 본 매핑 및 액션 리타깃 |
| `run_qa.py` | `blender --background --factory-startup --python-exit-code 1` 래퍼 및 `@@JSON@@` 파서 |

## 실행 방법

```powershell
# 래퍼로 실행 (권장)
python -P tools/blender_qa/run_qa.py --tool qa_check --blend asset.blend --require-pass -- --profile game
python -P tools/blender_qa/run_qa.py --tool review_shots --blend asset.blend -- --engine cycles-cpu --samples 8 --res 256 --out out/review.png

# Blender 직접 실행
blender --background --factory-startup --python-exit-code 1 asset.blend --python tools/blender_qa/rig_check.py -- --armature RIG --profile game
```

- Blender 실행 파일은 `--blender <경로>`, 환경 변수 `BLENDER_BIN`, `PATH`, 또는 Windows 기본 설치 경로에서 탐색합니다.
- GPU 경합을 피해야 하는 환경에서는 `review_shots.py`에 `--engine cycles-cpu --samples 4 --res 128`처럼 CPU 렌더 저해상도 옵션을 사용합니다.
- 상세 출처·라이선스·보안 점검 내역은 [`SOURCE.md`](SOURCE.md)와 [`LICENSE`](LICENSE)를 참고합니다.
