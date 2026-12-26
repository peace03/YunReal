# 경로 D 공용 에셋 (perf_gate `pathd_d12_*`)

**위치**: `%LOCALAPPDATA%\YunReal\shared_assets\path_d` (PC당 한 벌, 커밋 금지, 232개 파일 975,800,747바이트)

> **에이전트는 이 폴더를 지우거나 고치지 않습니다.** 작업이 끝날 때의 정리 대상이 아닙니다.

## 작업공간에서 쓰기

저장소 루트에서 복사합니다(약 1초). 복사본은 모두 git 제외이며 작업이 끝나면 지워도 됩니다.

```powershell
robocopy "$env:LOCALAPPDATA\YunReal\shared_assets\path_d" docs\experiments\prompt_to_scene /E
```

- 복사를 권장합니다. 가져오기·MCP 단계는 이 폴더들에 파일을 쓰므로, 정션으로 연결하면 공용본이 바뀝니다.
- 그래도 정션을 썼다면 재귀 삭제 **전에** `cmd /c rmdir <정션>`으로 정션만 먼저 제거합니다. 그러지 않으면 공용본이 지워질 수 있습니다.

## 복원 (공용 폴더가 없을 때만)

저장소 루트의 PowerShell에서 실행합니다. 다운로드한 파일은 데이터로만 다룹니다.

```powershell
$D = "docs/experiments/prompt_to_scene/scene_d"
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
foreach ($l in "assets.urls.txt", "assets_d4.urls.txt", "assets_d10.urls.txt") {
  powershell -ExecutionPolicy Bypass -File $D/tools/fetch_assets.ps1 -List $l   # md5 검증
}
python -P docs/experiments/prompt_to_scene/scene_b/tools/gen_assets.py
New-Item -ItemType Directory -Force $D/terrain, $D/out | Out-Null
fsutil file createnew $D/terrain/flat_1025.r16 2101250
powershell -ExecutionPolicy Bypass -File docs/experiments/cheap_fake_rendering/tools/prepare_path_d.ps1   # 가져오기 + D4, D5 메시
. .\scripts\vulkan_env.ps1
$prev = "d4"
foreach ($n in "d5","d7","d8","d9","d10","d11","d12") {
  python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_$n.json" --scene "$D/forest_cabin_$prev.yun.scene.json" --log "$D/out/scene_${n}_stderr.log"
  $prev = $n
}
git checkout -- docs/experiments/prompt_to_scene   # 단계가 다시 저장한 추적 파일 되돌리기
```

그다음 `forest_cabin_d12.yun.scene.json`이 참조하는 것만 공용 폴더로 옮깁니다.

- `scene_b/meshes`
- `scene_d/assets`, `scene_d/materials`, `scene_d/meshes`, `scene_d/terrain`
- `scene_d/_dl/` 아래 `box_profile_metal_sheet`, `dead_tree_trunk`, `dead_tree_trunk_02`, `dry_branches_medium_01`, `fir_tree_01`, `forest_leaves_04`, `gravel`, `mud_forest`, `old_planks_02`, `planks_brown_10`, `rock_face`, `shrub_03`, `tree_stump_01`, `tree_stump_02`, `wooden_bucket_01`, `wooden_crate_01`

나머지(`_dl`의 다른 폴더, `out/`, `scene_b`의 `textures`·`terrain`·`materials`)는 지웁니다. 가져오기에만 쓰는 원본과 중간 산출물입니다. 따라서 공용본은 D12 장면용이며, D~D11 장면이나 재가져오기에는 위 절차 전체가 필요합니다.

## 확인

`perf_gate`는 에셋이 빠져도 대체 구체로 그린 채 통과할 수 있습니다. `build/perf_gate/*.log`에 `placeholder sphere`가 **0건**인지 함께 확인합니다.

```powershell
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --only pathd_d12_player,pathd_d12_review_cam --runs 1
```

## 2026-12-26 복원 결과

- 받기 목록 3개(163줄) 모두 md5 일치. 없어진 파일이나 바뀐 원본은 없었습니다.
- 생성물(가져오기·MCP 결과)은 원래 PC 사본의 해시 기록이 없어 바이트 단위 비교는 하지 못했습니다.
- 공용본을 복사한 트리에서 1080p 1회, 대체 구체 0건, 검증 오류 0.

| 장면 | p50 (ms) | p99 (ms) | heap p99 | 최근 기록 p50 (I1 / G4a) |
| :--- | ---: | ---: | ---: | :--- |
| `pathd_d12_player` | 12.98 | 14.51 | 5,511 | 13.22 / 13.21 |
| `pathd_d12_review_cam` | 12.88 | 14.62 | 5,511 | 13.24 / 13.29 |

- 새 빌드의 첫 실행에서는 `player`의 첫 사용 `max_ms`가 105.55로 한도 100을 넘었습니다(p50 12.86, 나머지 통과). 바로 다시 실행한 위 결과는 종료 코드 0입니다. 원인은 따로 확인하지 않았습니다.
- MS1 3장면(`coast`·`canyon`·`meadow`)은 `stage3` 에셋이 필요하며 이 공용본에 없습니다.
