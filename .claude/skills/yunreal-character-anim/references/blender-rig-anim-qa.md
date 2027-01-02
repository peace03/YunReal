# Blender 캐릭터 리그·애니메이션 사전 QA (`tools/blender_qa/`)

원본 참고: `EL4CTEO/blender-skills` (`rig_check.py`, `stress_poses.py`, `loop_check.py`, `retarget.py`, `verify-delivery.md`, MIT).
YunReal의 `character.condition` → `rig.qa` → `anim.import` → `anim.qa` 앞단에서 `.blend` 원본의 스켈레톤·스키닝·루프·리타깃 결함을 미리 잡는 절차입니다.

## 1. 캐릭터 파이프라인 앞단 호출 순서

```powershell
# 1) 스켈레톤·스킨 가중치 검사 (--fix 로 4본 제한·미세 가중치 제거·정규화)
python -P tools/blender_qa/run_qa.py --tool rig_check --blend char.blend --require-pass -- --armature RIG --profile game
python -P tools/blender_qa/run_qa.py --tool rig_check --blend char.blend -- --armature RIG --fix --limit 4 --save out/char_fixed.blend

# 2) 극단 관절 포즈 생성 (스키닝 찢어짐·어깨/고관절 붕괴 확인; 종료 후 --clear 로 정리)
python -P tools/blender_qa/run_qa.py --tool stress_poses --blend char.blend -- --armature RIG --save out/stress.blend
python -P tools/blender_qa/run_qa.py --tool stress_poses --blend out/stress.blend -- --armature RIG --clear --save out/clean.blend

# 3) 루프 애니메이션 첫/끝 프레임 연속성 검사 및 보정 (--fix)
python -P tools/blender_qa/run_qa.py --tool loop_check --blend char.blend --require-pass -- --object RIG --action Walk
python -P tools/blender_qa/run_qa.py --tool loop_check --blend char.blend -- --object RIG --action Walk --fix --save out/walk_loop.blend

# 4) 소스→타깃 아마추어 본 리타깃
python -P tools/blender_qa/run_qa.py --tool retarget --blend mocap.blend -- --source SRC_RIG --target GAME_RIG --name Walk --save out/retargeted.blend
```

- `--profile`은 `game`(기본)·`unity`·`unreal`·`roblox` 중 선택할 수 있으며, YunReal 기본 검증은 `game`을 사용합니다.
- 위 사전 점검을 통과한 뒤 GLB/FBX로 내보내고, YunReal에서 `character.condition` → `rig.qa` → `anim.import` → `anim.qa`(발 미끄러짐·말단 오차 5 mm 이하)로 최종 판정합니다.

## 2. 캐릭터 납품 검증 체크리스트 (`verify-delivery` 핵심)

- **정지 포즈만 검사하지 않기**: 가중치가 뒤바뀐 리그는 레스트 포즈 검사를 통과할 수 있습니다. 관절이 굽혀지는 프레임과 표정 모프가 활성화된 프레임을 반드시 포함해 확인합니다.
- **스킨·모프·애니메이션 분리 확인**: 내보내기 과정에서 하나는 살아남고 다른 하나(예: 모디파이어 적용 시 셰이프키)가 소실될 수 있으므로 세 항목을 각각 검사합니다.
- **프레임레이트·클립·루트 모션**: `fps`, 클립 목록·프레임 구간, 키 오프셋, 루트 트랜스폼이 원본과 일치하는지 먼저 확인한 뒤 스키닝 오류를 의심합니다.

| 증상 | 먼저 확인할 항목 |
|---|---|
| 레스트 포즈 정상, 동작 시 변형·드리프트 | 클립 선택, FPS, 키 오프셋, 루트 트랜스폼, 최대 오차 프레임의 디폼 가중치 |
| 스킨 또는 표정 모프 누락 | 디폼 정점 그룹, Armature 모디파이어, 다른 모디파이어 적용으로 셰이프키 삭제 여부 |
| 루프 경계 튐 | 첫/끝 프레임 본 포즈 불일치, 루트 수평 이동 보정(`loop_check.py`) |
| 엔진 임포트 후 관절 이상 | `rig_check.py`의 본 롤 대칭·미적용 스케일·제약 베이크 여부 및 `anim.qa` 재확인 |
