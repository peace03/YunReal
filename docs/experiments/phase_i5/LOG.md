# Phase I-5: 품질 게이트 v2 (장기 4축 QA)

정지 화면 리뷰를 넘어, 장면을 **60초 동안 실제로 굴려** 시각·일관성·물리·행동 네 축을 자동으로 판정하는 회귀 게이트입니다. 엔진은 MCP로만 몹니다. 코드는 `tools/long_qa/`, 안내는 `yunreal-expert` 스킬의 "장기 품질 게이트" 절(`.claude/skills/yunreal-expert/SKILL.md`, 미러 `.agents/skills/yunreal-expert/SKILL.md`)입니다.

## 써 보기

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
. .\scripts\vulkan_env.ps1
python -P tools/long_qa/run.py --self-test
python -P tools/long_qa/run.py --scenario tools/long_qa/scenarios/upsilon_core.json --out build/long_qa/up
python -P tools/long_qa/run.py --scenario tools/long_qa/scenarios/upsilon_core.json --matrix --clean-runs 10
```

## 구성

| 시나리오 | 장면 | 행동 |
|---|---|---|
| `upsilon_core.json` | 샘플 슬라이스 `samples/upsilon` | 걷기·벽에 막힘·문 잡기/열기·밸브 돌리기·던지기·회전·저장/로드 |
| `ai_slice_engine_room.json` | AI 생성 슬라이스(Phase F2-b `flooding_engine_room`) | 걷기·밸브·문·회전·저장/로드 |
| `skyline42.json` | `samples/skyline42/skyline42_d1d` | 캐릭터 구동·카메라 회전·유리 파괴·저장/로드 |

세 장면 모두 시작 때 시험용 상자 5개를 떨어뜨려 충돌을 만듭니다(파일은 고치지 않고 라이브 월드에만). 판정 방식은 스킬 문서의 표를 보십시오. 한 검사라도 실패하면 게이트가 실패합니다.

## 게이트가 찾은 엔진 결함과 수정

`scene.save_delta` → `scene.load_delta` 뒤 **문·밸브·서랍의 상태가 사라졌습니다.** 로드 후 조인트가 저장된 자세를 "0"으로 다시 잡아, 다음 스텝에서 `Interactable.value`가 0이 됩니다. 리밋도 함께 밀려, 열린 문이 더 열리고 닫히지 않게 됩니다.

수정 전 엔진(`origin/main` `6bf1a5b`)에서 게이트 결과:

| 장면 | 실패 (`consistency_load_settled_interaction_state`) |
|---|---|
| upsilon | 문 1.71 → 0 (done True → False), 밸브 0.40 → 0 |
| AI 슬라이스 | 밸브 0.65 → 0 |

수정(`engine/physics_interact`): 메커니즘을 만들 때 저장된 `value`·`done`을 조인트 기준 오프셋과 리밋에 반영합니다. 저장값이 0이면(작성된 장면 전부) 이전과 같습니다. 시험 1건을 추가했습니다(`test_physics_interact.cpp`, 서랍 0.3 m 저장 후 값·리밋 유지).

`samples/upsilon/scripts/fp_interact.ts`에는 키보드 피치 `r`/`f`를 더했습니다(재생 입력에는 마우스가 없음). 누르지 않으면 동작이 같습니다.

## 결과

RTX 3070 Laptop, 릴리스 플레이어, `origin/main` `ee07f69` 위에 리베이스한 빌드. 원본 수치는 `results/*_matrix.json`, 그래프는 `shots/`와 `i5_*`.

### 반복 정상 실행과 결함 주입

| 장면 | 정상 실행 (오탐) | 주입 결함 (검출) | 대조(무해한 패치) | 실행 시간 중앙값 (범위) | 검사 수 (시각/일관성/물리/행동) |
|---|---|---|---|---|---|
| upsilon | 10/10 통과 (0건) | 14/14 | 통과 | 17.2 s (16.6–18.8) | 75/20/5/54 |
| AI 슬라이스 | 10/10 통과 (0건) | 8/8 | – | 13.9 s (13.5–14.4) | 75/20/5/46 |
| Skyline 42 | 5/5 통과 (0건) | 8/8 | – | 76.2 s (72.4–78.2) | 76/22/5/22 |

결함별 점수는 `shots/matrix.jpg`, 정상과 결함 화면 비교는 `shots/fault_compare.jpg`입니다. 결함 30건 모두 의도한 축에서 실패했습니다. 시각 검출 감도는 [IMPOSSIBLE.md](IMPOSSIBLE.md)에 있습니다.

### 0 픽셀

엔진 수정 전후 빌드(`origin/main` `6bf1a5b` 대비)의 `t0`·저장 시점 캡처를 비교했습니다. AI 슬라이스는 0, upsilon `t0`도 0입니다. upsilon 저장 시점의 Player 화면(최대 1/255, 26픽셀)과 Skyline `t0`(최대 1/255, 9픽셀 이하)의 차이는 같은 빌드를 두 번 돌렸을 때의 편차(최대 1/255, 11픽셀 이하)와 같은 크기이지만, 26픽셀은 그 범위를 넘습니다. 게이트 자체는 엔진 런타임 코드를 바꾸지 않으므로 켜지 않으면 런타임 비용이 없습니다.

### 검증

| 항목 | 결과 |
|---|---|
| 전체 debug 시험 (`5cd4889` 위 리베이스 트리) | 1208건 중 타이밍 실패 1(#1048, 오디오 디스패치 1.076 ms > 1.0 ms, 다른 워커 부하 중. 단독 3회 통과), 건너뜀 4(Steam Audio 3, VFX flipbook 1) |
| 최종 푸시 트리 (`252528d` 위) | 전체 시험은 다시 돌리지 않음(코디네이터 승인). release·debug 빌드, 게이트 3개 장면 통과, 이 변경과 새 커밋에 닿는 시험 185건 통과 |
| 지형 G-Buffer 타이밍(알려진 제외 대상) | 이번에는 통과 |
| 경고 | 저장소 코드 `/W4 /WX` 경고 0 (release·debug 빌드) |
| Vulkan 검증 오류 | 게이트 실행과 perf_gate에서 0 |
| 라이선스·SBOM | 새 의존성 없음. `check_third_party_licenses`·`check_packs`는 전체 시험에 포함되어 통과 |
| 스킬 | `skills_sync --check` 변경 0, `skill_route_eval` 28/30(기존 오분류 2건 그대로) |

직전 리베이스(`ec0a0bd`) 실행에서는 `runtime facial / coro MCP tools without a GPU` 1건이 실패했고 단독 재실행과 이번 전체 실행에서는 통과했습니다(간헐 실패, 원인 미조사). `skills_lint`는 `yunreal-vfx-material` 스킬의 기존 지적 2건(`dissolve.progress`, `fluid.intensity`, Phase I-4 문서)을 냅니다. 이 작업에서 고치지 않았습니다.

### perf_gate (경로 D D12 1080p, 공식 에셋, `--runs 3`)

| 측정 | 조건 | `pathd_d12_player` p50 / p99 / max | 판정 |
|---|---|---|---|
| 1차 | 재빌드 직후 첫 실행(콜드) | 13.22 / 14.56 / 22.55 ms, `first_use` max 140.1 ms | **FAIL** (`first_use` > 100 ms) |
| 2차 | 다른 워커의 부하 | p50이 최대 140 ms까지 오염, 중단 | 버림 |
| 3차 | `gpu_exclusive.lock` 보유, 웜 캐시 | 13.18 / 14.15 / 14.93 ms | PASS (5개 경로 모두) |

3차의 `pathd_d12_review_cam`은 13.23 ms입니다(`results/perf_gate_locked.txt`). 3차 시작 시 다른 워커의 컴파일이 남은 채로 6분 대기 상한에 걸려 측정을 시작했고, 첫 회에 백그라운드 부하 22%가 기록되었습니다. **콜드 `first_use` 140 ms 초과는 3차 PASS로 해소된 것이 아닙니다.** 콜드 상태로 다시 재지 않았습니다.

## 게이트를 만들며 고친 것

- 처음의 "평탄한 타일" 검사는 벽을 가까이서 본 회색상자 화면을 손상으로 판정했습니다(오탐). 검정·흰색·고채도 단색 타일만 세도록 좁혔습니다.
- 던지는 프레임에 잡기 입력을 함께 보내 던진 직후 다시 잡는 실행기 버그를 고쳤습니다.
- Skyline 매트릭스가 `dropped_drive`를 놓쳐, 결함 적용 전에 행동 종류를 읽던 실행기 버그를 고쳤습니다. 존재하지 않는 행동을 가리키는 결함은 이제 오류입니다.

## WorldAtlas

구성(시각·일관성·물리·제어의 네 축과 긴 시퀀스·되돌아보기)만 참고했습니다. 측정 대상이 달라 동등하지 않습니다. 자세한 내용은 [IMPOSSIBLE.md](IMPOSSIBLE.md).

## 캡처

`%LOCALAPPDATA%\YunReal\phase_i_shots\i5_*` (소유자가 삭제를 승인할 때까지 보관), 대표 JPG는 `shots/`.
