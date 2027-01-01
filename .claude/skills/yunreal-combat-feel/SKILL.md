---
name: yunreal-combat-feel
stage: [dev, art]
triggers: [타격감, 전투, 히트스톱, 넉백, 피격, 손맛, combat feel]
summary: 전투·액션 장르 전용 타격감 12종 정량 기준·구현 절차·금지 게이트
references: [references/combat-feel-12.md]
description: YunReal 전투·액션 장르 전용 타격감(Combat Feel) 12종 정량 수치·3단계 구현법·금지 게이트(Hit Stop, Screen Shake, Knockback, Flash, Damage Numbers, Anticipation, Follow-Through, Sound Layers, Particles, Kill Confirm, Coyote/Input Buffer, Enemy Tells). Use only for combat or action games when tuning hit feel, hitstop, knockback, or enemy tells.
---

# yunreal-combat-feel — 전투 타격감 12종 (전투·액션 전용)

전투·액션 장르(`action`)에서만 로드한다. 12종 정량 수치·3단계 구현법·금지 게이트·엔진 지원 상태는 [`references/combat-feel-12.md`](references/combat-feel-12.md)를 읽는다.

## 언제

- 전투·액션 게임의 타격감·히트스톱·넉백·피격 연출·예비/후속 동작·사운드 레이어·적 예고·입력 반응성을 설계·튜닝할 때.
- 비전투·탐색 장르에서는 로드하지 않는다.

## 절차

1. **프리셋 생성**: `python -P scripts/game_fun.py --brief design/brief.md`를 실행하면 `action` 장르에서만 `design/tuning/combat_feel.json`이 생성된다(비전투 장르 미생성).
2. **데이터 구동·60 Hz 고정 스텝**: 모든 수치는 `design/tuning/combat_feel.json`에서 읽고 코드에 하드코딩하지 않는다. 시간은 60 Hz 스텝(`1 s = 60 스텝`)으로 센다.
3. **기존 규격 통일(중복 금지)**:
   - Coyote Time(`100 ms`)·Input Buffer(`120 ms`): 기존 `CharacterController`(`coyote_time=0.10 s`, `jump_buffer=0.10 s`)와 대조해 전투 씬에서 통일하고, 공격/회피 버퍼는 미구현이므로 스크립트로 구현한다.
   - Enemy Tells(강공격 `300 ms` 전 시각+청각 예고, 음소거 테스트): `game-fun-mechanics`의 `telegraphed_danger`를 따른다.
4. **엔진 지원 확인 후 구현**: `camera.impulse`·`camera.comfort`, `screen_fx.set`, `audio.mixer`·SoundCue, `VfxEffect`, `setTimeScale`을 연결하고, 미구현 기능(`CombatFeelPrimitives`: 액터 국소 히트스톱·질량별 넉백·풀링 데미지 숫자 등)은 게임 스크립트(`scripts/`)로 직접 구현한다.
5. **검증**: 음소거 판독 테스트(시각만으로 예고·피격 구분)와 멀미 방지 설정(`camera.comfort` 흔들림 0%) 테스트를 통과한다.

## 금지 게이트

- 전체 화면 정지(전역 `setTimeScale(0)`)로 히트스톱을 흉내 내거나 회피 중 히트스톱을 걸지 않는다.
- 플레이어 피격과 적 피격 플래시를 혼용하거나 전체 화면 흰 플래시를 쓰지 않는다.
- 잡몹 매 킬 슬로모션, 동일 거리 넉백, 즉발 공격, 선형 정지, 전방위 파티클, 단일 사운드 반복, 상시 화면 진동을 금지한다.
- 엔진에 없는 `CombatFeelPrimitives` API를 있는 것처럼 호출하지 않는다.

## 연계

- 재미 메커닉·적 예고: `game-fun-mechanics`. 사운드 레이어·덕킹: `yunreal-audio`. 방향성 파티클·셰이더: `yunreal-vfx-material`. 카메라·흔들림·접근성: `yunreal-scene`. 2차 지연·클립: `yunreal-character-anim`. 15 ms 예산: `yunreal-perf`.
