# Phase I-2: 선택형 전투·액션·RPG 장르 모듈 `engine/combat`

2026-12-25. RTX 3070 Laptop 8GB, Windows, MSVC `/W4 /WX`.

## 무엇을 만들었나

`engine/combat`(`yr_combat`, Layer 2)은 `yr_core`와 Glaze에만 의존합니다. CMake 옵션 `YR_ENABLE_COMBAT`(**기본 OFF**)를 켜야 컴파일됩니다. 런타임·렌더러·셰이더·앱은 이 모듈을 링크하지 않고, 이 작업에서 한 줄도 바뀌지 않았습니다.

| 요구 | 구현 |
|---|---|
| 이동 캡슐과 hurtbox/hitbox 분리 | 액터마다 이동 캡슐(벽·액터 충돌)과 별도의 hurtbox 캡슐(부위별 배율·레이어), 능력의 hitbox(검 호, 투사체)를 둡니다. |
| 터널링 방지 | 보수적 전진(conservative advancement) 스윕. 근접은 8° 이하 호 분할 뒤 분할마다 스윕, 이동 캡슐은 반지름 절반 이하로 substep, 벽 너머는 칼·총구 모두 차단합니다. |
| GAS 방식 | 계층 태그, 기본값과 수정자를 분리한 능력치, instant/duration/periodic 효과(refresh/stack), 쿨다운·비용·취소 창·태그 차단이 있는 능력. |
| 데미지 파이프라인 | i-frame(태그) → 데미지(공격력×부위 배율×100/(100+방어)) → 넉백 → 히트스톱(그 액터의 시계 전체 정지) → 효과 → VFX·데칼. |
| 풀 | 투사체 256, VFX 256, 데칼 128, 액터 64, 액터당 효과 16, 이벤트 링 512. 모두 인라인 배열입니다. |
| 밸런스 표 | [`samples/combat/combat_tables.json`](../../../samples/combat/combat_tables.json). 모르는 키·모르는 이름·범위를 벗어난 값은 로드 실패입니다. |

## 써 보기

```powershell
cmake --preset windows-msvc-debug -DYR_ENABLE_COMBAT=ON
cmake --build build/windows-msvc-debug --target yr_combat_demo yr_combat_tests
. .\scripts\vulkan_env.ps1
.\build\windows-msvc-debug\engine\combat\yr_combat_demo.exe            # 검사 결과 출력 + 캡처
.\build\windows-msvc-debug\engine\combat\yr_combat_demo.exe --no-render # GPU 없이 검사만
.\build\windows-msvc-debug\tests\unit\combat\yr_combat_tests.exe
```

캡처는 `%LOCALAPPDATA%\YunReal\phase_i_shots\i2_*.png`에 남습니다. `--out`, `--tables`로 바꿀 수 있습니다. 게임 코드에서는 `parse_tables` → `CombatWorld` 생성 → `add_actor` → 매 고정 tick `step()`을 부르고, `event()`로 결과를 읽습니다.

## 측정

**터널링** (`[combat][sweep]` 시험)

| 상황 | 실제 명중 | 스윕 판정 | 비교: 끝 자세만 판정 |
|---|---|---|---|
| 500 m/s 구형 투사체(60 Hz, tick당 8.3 m), 무작위 4,000발 | 802 | 802(오판 0) | 0 |
| 1 tick에 240°를 도는 검, 호 안 표적 | 164 | 164 | 4 |

**힙 할당**: 액터 32명 난전 10,000 tick(화살 10,033발, 이벤트 15,742건)에서 `step()`·`activate`·`apply_effect`·`spawn_projectile`의 힙 할당 **0회, 0바이트**. 같은 시험에서 `std::vector` 할당이 계수되는 것을 먼저 확인합니다.

**자동 시나리오** `yr_combat_demo`: 검사 실패 0, 캡처 7장, Vulkan 검증 오류 0. 명중·무적(피격 반응, 회피)·히트스톱(양쪽 6 tick 정지)·넉백(0.62 m)·벽 정지·능력(Rally, 약공격→강공격 취소, Dodge, Fireball)·화상.

**시험**: `origin/main`(`159348a`, Phase I-3 포함)에 리베이스한 트리에서 `-DYR_ENABLE_COMBAT=ON`으로 debug 전체 1,183개. 실패 0, 건너뜀 3(Steam Audio, 기존). 지형 G-Buffer 시간 시험도 통과했습니다. 이후 I-1·I-4·H-d가 들어온 `3772838` 위로 다시 리베이스해 전체를 재실행했습니다(`ctest -j 3`): 1,212개 중 실패 0, 건너뜀 4(Steam Audio 3, VFX flipbook 동일성 1). 푸시 직전에 들어온 `ec0a0bd`는 팩 도구·매니페스트·문서만 바꿔서 전체 재실행 대신 관련 시험 9개와 `check_packs.py`(발견 0)만 통과를 확인했습니다. `perf_gate`는 `159348a` 기준 트리에서 쟀습니다. 전투 시험은 18개입니다. 리베이스 전 첫 회차에서는 다른 워커의 GPU 시험과 겹쳐 렌더 시험 3개가 실패(세그폴트 2, 데칼 1)했고, 단독 재실행에서 3개 모두 통과했습니다.

**꺼짐 상태 비용**: `engine/runtime`·`engine/render`·셰이더·앱 변경 0줄. 기본 설정(OFF)의 release `yunreal_player` 빌드 명령에 `combat`이 나오지 않습니다(0건). 그래서 0픽셀 차이는 입력이 같다는 근거이며, 별도의 픽셀 해시 비교는 하지 않았습니다.

**perf_gate** (`pathd_ms1`, 3회, 1080p, release, 전투 OFF, 경로 D 에셋 복원 뒤 D12 참조 누락 0): **PASS**. 다른 GPU 작업이 없는 창에서 잠금 파일을 두고 쟀습니다(측정 중 표본 70개 모두 타 작업 0).

| 장면 | p50 ms | p99 ms |
|---|---|---|
| pathd_d12_player | 13.22 | 15.30 |
| pathd_d12_review_cam | 13.26 | 14.19 |
| ms1_coast_player | 4.38 | 6.00 |
| ms1_canyon_player | 1.96 | 2.86 |
| ms1_meadow_player | 2.57 | 3.69 |

정상 상태 파이프라인 생성 0, 검증 오류 0. MS1 3장면은 stage3 에셋이 없는 상태라 참고값이고, 판정 대상 공식 에셋은 경로 D입니다. 앞서 GPU가 다른 워커의 시험에 점유된 상태에서 잰 한 번은 FAIL(경로 D p50 21.5 ms)이었고 무효로 버렸습니다.

## 캡처

대표 이미지(`shots/`): 레이어 분리, 명중(히트스톱·i-frame), 강공격, 화염구.

| 파일 | 내용 |
|---|---|
| ![](shots/i2_01_layers.jpg) | hurtbox(녹색)와 이동 캡슐 고리(노랑) |
| ![](shots/i2_02_hit_hitstop.jpg) | 명중 순간: 스파크, 기절 표시, i-frame 보호막, 히트스톱 |
| ![](shots/i2_05_heavy_hit.jpg) | 강공격 명중 |
| ![](shots/i2_06_fireball.jpg) | 화염구 비행 |

## 의존성·라이선스

새 의존성은 없습니다. 이미 고지된 Glaze(MIT), GLM(MIT), 시험의 Catch2(BSL-1.0)만 씁니다. 에셋·모델·가중치를 추가하지 않았으므로 `packs/packs.json`은 그대로입니다. 알고리즘(Ericson의 선분 최근접점, 보수적 전진)은 직접 작성했습니다.
