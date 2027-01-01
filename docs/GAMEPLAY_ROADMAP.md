# 게임플레이 로드맵 — 재미 메커닉 3계층

- 상태: **등록** (오너 결정). 이 문서의 3계층 항목은 **아직 구현하지 않았습니다.** 아래 인터페이스는 초안이며 착수할 때 확정합니다.
- 1·2계층(완료): `game-fun-mechanics` 스킬(20종·장르 매트릭스), `scripts/game_fun.py`(브리프에 선정·금지 체크리스트·`fun_tuning.json`).
- 선행 흐름: Phase D(내러티브·텔레메트리 D1-d, 포렌식 타임라인 D1-c, AI 디렉터 항목 196)와 Phase G(입력 G1-a, 흐름·세이브 G1-b, 트리거 G2-c, 애니메이션 노티파이 G3-a, 버스 믹서 G3-b) 위에 쌓습니다. 기록은 `docs/experiments/phase_d1*`, `phase_g*`에 있습니다.

## 0. 공통 원칙

1. 앞 항목의 완료 기준을 통과한 뒤 다음 항목을 시작합니다.
2. 모두 **기본 꺼짐**이고, 끄면 이전과 같은 동작·화면이어야 합니다.
3. 시간은 고정 스텝 수(`u32`)로 셉니다. `yr::FixedStepClock`(`yunreal/core/fixed_step.hpp`, 60 Hz), `time_scale` 0이면 멈춥니다.
4. 순수 로직은 `yr_core`만 참조하는 새 Layer 2 모듈 `engine/gameplay`(가칭 `yr_gameplay`)에 두고, ECS·물리·스크립트 연결은 Layer 4(`yr_runtime`)에 둡니다.
5. 스크립트 노출은 TypeScript `ScriptContext`와 Luau `yr.call` 허용 목록(`apps/yunreal_player/src/player_play.cpp`) 둘 다 확인합니다.
6. 튜닝 값은 `fun_tuning.json`의 `mechanics[].params` 이름을 그대로 씁니다.

## 1. InstantRetry — 1초 미만 재시작

- 있는 것: `yr::ecs::make_scene_delta`/`apply_scene_delta`, `yr::flow::DeltaSaveSlotManager`, MCP `scene.checkpoint`·`scene.rollback`(장면 JSON 32개), `LuauSystem::state_json`/`restore_state`.
- 빈 곳: 위 경로는 장면 JSON을 직렬화·재활성화합니다(G1.5에서 저장 멈춤 47 ms, 장면 교체 214~223 ms). 게임 스크립트에서 부를 수 없고, 물리 속도·접촉·난수 상태는 담지 않습니다.

```cpp
struct RetrySnapshot { std::vector<std::byte> bytes; u64 sim_step = 0; u64 rng_state = 0; };
class InstantRetry {   // Layer 4: ECS dynamic components, physics bodies, script state
public:
    Result<void> capture();          // at level start / checkpoint
    Result<void> restore();          // next fixed-step boundary, no scene load
};
```

- 연계: 영속 저장은 기존 델타 세이브를 그대로 쓰고, 이 스냅샷은 메모리 전용입니다. 스냅샷 대상은 델타의 "변경·추가·삭제 엔티티" 구분을 따릅니다. 복원 뒤 `FixedStepClock::reset()`.
- 완료 기준: 복원 p99 < 16 ms(요구 상한 1 s), 복원 뒤 같은 입력의 상태 해시 일치, `tools/long_qa` consistency 통과.

## 2. TelegraphStateMachine + PerfectWindow

- 있는 것: `engine/combat`의 `AbilityDef`(`startup_ticks`·`active_ticks`·`recovery_ticks`, `tick_rate = 60`, `HitDef::hitstop_ticks`, `state_hash`), `InputActionSystem`(스텝마다 읽고 `end_step()`), Phase G3-a 애니메이션 노티파이.
- 빈 곳: `yr_combat`은 게임 스크립트에 연결되어 있지 않고, 입력 시점을 남기는 입력 버퍼와 퍼펙트 판정이 없습니다(`InputLatch`는 프레임 사이 누락 방지용).

```cpp
enum class TelegraphPhase : u8 { Idle, Windup, Strike, Recover };
struct TelegraphDef { u32 windup = 36, strike = 6, recover = 48; std::string cue; };
struct PerfectWindowDef { u32 perfect_steps = 6, normal_steps = 18; f32 reward_mult = 3.0f; };
enum class Judgement : u8 { Miss, Normal, Perfect };
TelegraphPhase step(TelegraphState& state, const TelegraphDef& def);      // pure, one fixed step
Judgement judge(u64 press_step, u64 strike_step, const PerfectWindowDef& def);
class InputBuffer { public: void push(u64 step); std::optional<u64> consume(u64 from, u64 to); };
```

- 연계: 전투가 있는 게임은 `AbilityDef`의 틱을 그대로 `TelegraphDef`로 읽고 상태 머신을 두 벌 만들지 않습니다. 판정 창은 80~120 ms = 5~7 스텝(기본 6).
- 완료 기준: 단계 전환·창 경계 ±1 스텝 단위 시험, 고유 `cue` 없는 공격 정의는 린트 실패.

## 3. TagReactionMatrix — 전역 상호작용·시너지

- 있는 것: 장면 엔티티 `tags`, `TriggerVolume`의 `require_tags`/`exclude_tags`, `engine/combat`의 `TagId`(최대 128)·`EffectDef`(`grants`·`blocked_by`), TS `overlapSphere`.
- 빈 곳: (원인 태그, 대상 태그) → 결과 규칙표와 시너지 곱 계산이 없습니다. 게임 스크립트에서 태그를 조회할 수 없습니다.

```cpp
struct TagReaction { std::string source, target, effect; std::vector<std::string> add, remove; f32 mult = 1.0f; };
struct TagReactionTable { u32 schema_version = 1; f32 total_mult_max = 4.0f; std::vector<TagReaction> rules; };
Result<TagReactionTable> load_tag_reactions(const std::filesystem::path& json);
std::span<const TagReaction> match(TagMask source, TagMask target) const;  // deterministic order
f32 synergy_multiplier(TagMask owned) const;                               // clamped product
```

- 연계: 접촉·트리거 이벤트를 입력으로 받고, 전투 액터에는 `EffectDef`를 적용합니다. 한 스텝의 연쇄 횟수에 상한을 둡니다.
- 완료 기준: 원소 5종·규칙 6개 예제, 같은 입력이면 같은 적용 순서, 무한 연쇄 없음.

## 4. TensionDirector — 긴장 피크와 휴식

- 있는 것: `AiDirector`(`dormant → build_up → peak → relax`, `peak_hold_s`, `relax_s = 18`, `tension`), 버스 믹서 스냅숏 `explore`·`tension`·`pause`(MCP `audio.mixer`, `audio.music`).
- 빈 곳: `AiDirector`는 `AiStalker` 접근·추적만 입력으로 받습니다. 스폰·전투를 막는 게임용 게이트와 음악 연결이 없습니다.

```cpp
struct TensionConfig { f32 peak_threshold = 0.75f, rise_per_s = 0.2f, decay_per_s = 0.04f; u32 rest_min = 1200, rest = 1500, rest_max = 1800; };
struct TensionEvent { TensionEventKind kind; f32 weight; };                   // damage, kill, chase, discovery
TensionPhase step(TensionState& s, const TensionConfig& c, std::span<const TensionEvent> events);
bool spawns_allowed(const TensionState& s);                                    // false while resting
```

- 연계: 새 디렉터를 따로 만들지 않고 `AiDirector`의 단계 로직을 순수 코어로 옮겨 입력원을 일반화합니다. 단계가 바뀌면 믹서 스냅숏을 전환합니다. 휴식 기본 25 s(20~30 s).
- 완료 기준: 기존 `AiDirector` 장면 상태 해시 불변, 피크 뒤 20~30 s 동안 스폰 0.

## 5. GhostRecorder + ProgressTracker

- 있는 것: `GreyboxTelemetry`(기본 10 Hz 위치 JSONL, `runtime_telemetry.cpp`), `ForensicTimeline`(D1-c), `ctx.save`(1 MiB), `UserStore` 원자적 쓰기.
- 빈 곳: 회전 포함 20 Hz 녹화·보간 재생, 반투명 고스트 표시, 진행률·최고 기록, 실패 화면 바(UI는 `hudText` 수준).

```cpp
struct GhostSample { Vec3 position; f32 yaw_deg; };                 // every 3 fixed steps (20 Hz)
struct GhostTrack { u32 schema_version = 1; std::string course_id; u32 interval_steps = 3; std::vector<GhostSample> samples; };
class GhostRecorder { public: void step(const Vec3&, f32 yaw_deg); GhostTrack finish(); };
GhostSample sample(const GhostTrack&, u64 step);                    // lerp
struct Progress { f32 current = 0.0f, best = 0.0f; };               // 0..1
```

- 연계: 녹화는 텔레메트리의 고정 주기 훅을 재사용하고, 저장은 `UserStore`, 재시작은 1번 InstantRetry와 함께 0 스텝부터 다시 맞춥니다. 고스트에는 콜라이더를 두지 않습니다.
- 완료 기준: 5분 트랙(6,000 샘플) 저장·재생, 녹화 중 스텝당 힙 할당 0, 진행률이 실제 값과 일치.

## 6. CombatFeelPrimitives — 액터 국소 히트스톱·질량별 넉백·방향성 셰이크/파티클·막타 슬로모션

- 있는 것: `engine/combat`의 `HitDef::hitstop_ticks`·넉백(C++ 내부, 스크립트 미연결), `camera.impulse`·`camera.comfort`(멀미 방지 접근성), `screen_fx.set`, `audio.mixer`(SoundCue 덕킹), `VfxEffect`(`VfxRecipe`), `setTimeScale`.
- 빈 곳: 게임 스크립트에서 액터 단위로 히트스톱을 걸고(카메라·배경 유지, 회피 중 제외), 질량별 넉백·포물선·벽 충돌 감지, `camera.comfort` 연동 방향성 셰이크, 힘 벡터 원뿔 방향성 파티클, 마지막 적/보스 막타 전용 200 ms 슬로모션을 한 규격(`design/tuning/combat_feel.json`)으로 구동하는 통합 프리미티브가 없습니다.

```cpp
struct LocalHitStop { u32 steps = 4; bool skip_if_dodging = true; };                     // 30..90 ms @ 60 Hz
struct WeightedKnockback { Vec3 impulse; f32 mass_kg = 70.0f; f32 arc_height_m = 0.35f; };
struct DirectionalImpact { Vec3 dir; f32 shake_trauma = 0.35f; u32 shake_decay_steps = 9; f32 cone_deg = 35.0f; };
struct KillConfirmDef { u32 slowmo_steps = 12; f32 time_scale = 0.25f; f32 bgm_duck_db = -4.0f; };
void apply_combat_feel(CombatFeelContext& ctx, Entity attacker, Entity victim,
                       const LocalHitStop&, const WeightedKnockback&, const DirectionalImpact&);
void trigger_kill_confirm(CombatFeelContext& ctx, Entity victim, bool is_last_or_boss, const KillConfirmDef&);
```

- 연계: `yunreal-combat-feel` 스킬과 `design/tuning/combat_feel.json` 키 이름을 그대로 사용합니다. `camera.comfort` 흔들림 0% 설정 시 진동을 건너뛰고, 2번 `TelegraphStateMachine + PerfectWindow`의 `InputBuffer`(120 ms)와 함께 동작합니다.
- 완료 기준: 국소 히트스톱 중 카메라·배경 정상 갱신, 회피 중 히트스톱 0건, 질량별 넉백 거리 비례·벽 충돌 이벤트 발생, 일반 잡몹 처치 시 슬로모션 0건, 기본 꺼짐 비트 동일.

# 별도 트랙 (등록만, 구현 금지)

아래 두 항목은 재미 메커닉 3계층과 무관한 오너 등록 항목입니다. 0절의 순서 규칙을 적용하지 않고 각자의 착수 조건을 따릅니다. **착수 조건 전에는 구현하지 않습니다.**

## T1. Shader/Physics Formula Distiller

- 착수 조건(모두 충족): 실사 인물 옵션 1→3 형상 비교가 끝나고, 2단계 성능 최적화(접사 17.4~28.0 ms → 12 ms 이하)와 물 파문·커스틱스(wobble-fx) 작업을 시작하는 시점. 접사 ms 값은 오너 제시 수치이며 착수할 때 다시 재서 기준선으로 고정합니다. 물 파문·커스틱스는 wobble-fx(MIT) 이식본이 이미 있습니다(`docs/experiments/interactive_water/LOG.md`). 착수 시점의 후속 작업을 가리킵니다.
- 방식: 오프라인 Python으로만 수행합니다(런타임·빌드 의존성 추가 없음). 허용 라이선스(Apache-2.0·MIT)의 기호 회귀 도구를 쓰고, 도입할 때 코드와 의존성의 라이선스를 각각 확인합니다.
  1. 핫 셰이더·물리 커널의 입출력 기준표를 만듭니다.
  2. 닫힌 근사식을 탐색합니다.
  3. 채택 식에 입력 클램핑과 NaN/Inf 가드를 넣습니다.
  4. 기존 캡처 대비 PSNR·최대 픽셀 차를 기록하고, 9장면 회귀 0px를 검증합니다(기능을 끈 기본 경로는 비트 동일).
- 킬 게이트: 대상 커널의 측정 개선폭이 20% 미만이면 중단하고 원래 식을 유지합니다.

## T2. Jolt Articulated Asset Self-Check

- 착수 조건: 상호작용 씬(문·서랍·상자·밸브·레버, Detroit: Become Human·SOMA 스타일) 제작 단계에 들어갈 때.
- 저장소 현재 상태(2027-01-01 확인): Jolt Physics **v5.6.0**(`cmake/Dependencies.cmake`, `THIRD_PARTY_LICENSES.md`, MIT). `yr_physics`에 `ConstraintKind::Hinge`·`Slider`(한계·마찰·위치 모터)가 있고, `Interactable`은 `door`·`drawer`·`valve`·`cable_plug`를 지원합니다. **상자 뚜껑·레버 전용 종류와 자동 판정기는 없습니다.**
- 방식:
  1. 에셋을 본체와 가동부로 분리하고 엔진의 힌지·슬라이더 관절을 겁니다.
  2. 헤드리스로 Jolt 60스텝을 돌려 열림(목표 각·거리 도달), 접촉(침투), 걸림(한계 전에 정지), 손 도달 높이를 자동 판정합니다. 정지 상태의 배치 검사는 MCP `scene_spatial_query`를 씁니다.
  3. 실패하면 Critic 에이전트가 관절·배치를 고치고 다시 판정합니다.
- 킬 게이트: 에셋당 수정은 최대 3회(기본 2회)입니다. 상한 안에 통과하지 못하면 자동 수정을 멈추고 사람 검토로 넘깁니다. 상호작용 에셋의 절반 이상이 사람 검토로 넘어가면 이 자동화를 중단합니다.
