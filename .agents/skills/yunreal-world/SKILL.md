---
name: yunreal-world
description: YunReal 월드·게임플레이 — 지형 생성(클립맵·32레이어 컨트롤 맵), 복셀 덧씌움 볼륨(동굴·파괴), 날씨(맑음·비·안개·폭풍), 식생 산포, 내비게이션·AI 에이전트, 문·밸브 상호작용, 서사·포렌식. Use for terrain, voxels, weather, foliage, navigation, AI agents, interaction and narrative.
---

# yunreal-world — 지형·날씨·게임플레이

## 언제

지형을 만들거나 파거나, 날씨를 바꾸거나, 식생을 깔거나, NPC 길찾기·상호작용·서사 흐름을 다룰 때.

## 절차

1. 지형: `terrain.generate`(하이트맵·스플랫·레이어). 32레이어는 `Terrain.control_map`(빈 값 = 기존 8레이어 경로).
2. 복셀: 장면 복셀 볼륨 + `voxel.edit`(구 더하기/빼기, 워커 재메시) → `voxel.status`(메인 스레드 ms, 최악 프레임). **덧씌움 볼륨으로 쓴다**: 높이장 클립맵이 기본 지면이고 복셀은 동굴·파괴 구역에만(E3 IMPOSSIBLE 1: 단독 지면은 Δp50 +1.35 ms).
3. 날씨: `weather.set {"state":"rain","transition_s":0}` → `weather.get`. 날씨 입자 파이프라인은 `weather.set` 때 미리 만든다.
4. 식생·소품: `scene.scatter_grounded`(마스크·밀도), 단일 배치는 `scene.place_grounded`. 배치 후 `scene_spatial_query`로 뜸·관통·가림 검증.
   풀 룩: `grass.set {"preset":"autumn_gold","params":{"width_m":0.02}}` → `grass.get`(프리셋 `meadow`·`autumn_gold`·`dry_steppe`·`swamp_reed`). 렌즈 물방울(기본 꺼짐): `camera.lens {"enabled":true}` + `weather.set` 비, 이벤트는 `camera.splash {"kind":"water"|"dust"}`.
5. 내비·AI: `nav.path`, `ai.status`·`ai.noise`. 시뮬 플레이 테스트: `sim.playtest`, `sim.step`.
6. 상호작용: `interact.input`(잡기·드래그·던지기, `steps`로 헤드리스 구동) → `interact.status`(이벤트), `physics.stats`.
7. 서사·포렌식: `narrative.status`·`narrative.act`·`narrative.hint`·`narrative.export_ink`, `forensics.scan`·`forensics.break`·`forensics.timeline`·`forensics.status`.

## NPC·군중의 보폭-속도 동기화 (발 미끄러짐 방지)

- 걷기·달리기 클립은 만들어진 속도가 있습니다: `클립 속도(m/s) = 한 사이클 이동 거리 / 사이클 시간`. 이동하는 NPC는 `재생 배율 = 실제 이동 속도 / 클립 속도`로 맞추고, 속도를 바꿀 때 재생 배율도 같이 바꿉니다. 정지하면 idle로 전환합니다.
- `VatCrowd`는 `playback`이 그 배율입니다. 군중 전체에 하나만 적용되므로 속도가 다른 무리는 `VatCrowd`를 나눕니다.
- `VatCrowd` 인스턴스는 스스로 이동하지 않습니다. 걷기 클립을 쓰려면 엔티티를 같은 속도(`클립 속도 × playback`)로 옮기고, 제자리 군중에는 idle 계열 클립을 씁니다.
- 배율이 0.7~1.3 밖이면 배율로 버티지 말고 걷기/조깅/달리기 클립을 바꿉니다. 발 미끄러짐 판정은 `yunreal-character-anim`의 모션 QA.

## 주의

- 지형 G-버퍼는 기존 2.0 ms 시험 실패가 있다(제외 대상). 컨트롤 맵은 +0.2 ms 이내.
- 복셀 첫 세트 업로드는 한 프레임 6 ms까지 갈 수 있다(로딩 중 1회).

## 연계

- 레벨 시야선·콜라이더 검사와 자동 보정: `yunreal-quality-loop`. 빗소리·바람 소리: `yunreal-audio`.
