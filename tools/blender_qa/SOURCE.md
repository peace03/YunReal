# 원본 출처

- 원본: [EL4CTEO/blender-skills](https://github.com/EL4CTEO/blender-skills/tree/b41afe28b202d88502666979493aaf093e3fccef)
- 가져온 커밋: `b41afe28b202d88502666979493aaf093e3fccef`
- 라이선스: [MIT](LICENSE) (Copyright (c) 2026 EL4CTEO)

## 선별 도입 내역

통째 복사하지 않고 YunReal 오프라인 에셋·캐릭터 사전 QA에 필요한 10개 스크립트와 최소 공통 헬퍼만 선별 도입했습니다.

- `qa_check.py` (원본 `skills/blender-asset-qa/scripts/qa_check.py`)
- `review_shots.py` (원본 `skills/blender-asset-qa/scripts/review_shots.py`) — GPU 경합 회피용 `--engine cycles-cpu`·`--samples` 옵션을 추가했습니다.
- `make_lods.py` (원본 `skills/blender-game-optimization/scripts/make_lods.py`)
- `mesh_stats.py` (원본 `skills/blender-game-optimization/scripts/mesh_stats.py`)
- `texel_density.py` (원본 `skills/blender-retopology-uv/scripts/texel_density.py`)
- `uv_pack.py` (원본 `skills/blender-retopology-uv/scripts/uv_pack.py`)
- `rig_check.py` (원본 `skills/blender-character-rigging/scripts/rig_check.py`) — `--fix` 시 `bind_mesh.cleanup` 외부 의존을 제거하고 동일 3단계 가중치 정리 함수를 인라인했습니다.
- `stress_poses.py` (원본 `skills/blender-character-rigging/scripts/stress_poses.py`)
- `loop_check.py` (원본 `skills/blender-animation/scripts/loop_check.py`)
- `retarget.py` (원본 `skills/blender-animation/scripts/retarget.py`)
- `_bpyx.py` (원본 `shared/_bpyx.py`) — 위 10개 스크립트가 실제로 사용하는 최소 헬퍼만 남기고 미사용 함수(`layer_materials`, `cycles_device`, `import_asset` 등)를 제외했습니다.
- `run_qa.py` — YunReal에서 헤드리스 실행 및 `@@JSON@@` 파싱을 담당하는 경량 래퍼(신규 작성).

## 라이선스 및 보안 점검

- 원본 루트 `LICENSE`가 MIT이며, 도입한 11개 파일에 별도 라이선스나 타 출처가 섞여 있지 않습니다(원본 `docs/comparison/fonts/OFL.txt`는 비교 웹 페이지용 폰트로 도입하지 않음).
- 도입한 10개 스크립트와 `_bpyx.py`는 네트워크 접속, 외부 프로세스 호출, OS 파일 삭제를 수행하지 않습니다.
- CLI에서 `--save <path>.blend`를 명시할 때만 `bpy.ops.wm.save_as_mainfile`로 지정 경로에 `.blend`를 저장(덮어쓰기)하며, `review_shots.py`는 `--out <path>.png`에 리뷰 PNG를 기록합니다.
