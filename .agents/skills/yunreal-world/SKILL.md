---
name: yunreal-world
stage: [dev]
triggers: [지형, terrain, 복셀, voxel, 동굴, 날씨, weather, 빗, rain, 안개, fog, 바람, wind, 수면, water, 바다, 식생, foliage, 나무, tree, scatter, 내비, nav, 길찾기, ai 에이전트, door, 상호작용, interact, 서사, narrative, 퀘스트]
summary: 지형·복셀 덧씌움·날씨·식생 산포·내비/AI·상호작용·서사/포렌식과 환경 간접 통제
references: [references/indirect-control-world.md, references/foliage-impostor-lod.md, references/weather-physical-values.md, references/environment-mystery.md]
description: YunReal 월드·게임플레이 — 지형 생성(클립맵·32레이어), 복셀 덧씌움(동굴·파괴), 날씨(맑음·비·안개·폭풍), 식생 산포, 내비·AI, 문·밸브 상호작용, 서사·포렌식. Use for terrain, voxels, weather, foliage, navigation, AI agents, interaction and narrative.
---

# yunreal-world — 지형·날씨·게임플레이

월드 간접 통제(환경 유도·압박/개방·60fps 초점)와 NPC/군중 보폭-속도 동기화 상세는 [`references/indirect-control-world.md`](references/indirect-control-world.md)를 읽는다.
원경 나무·소품의 전환 거리는 [`references/foliage-impostor-lod.md`](references/foliage-impostor-lod.md)에서 정한다.
강수·젖음·눈·안개 물리 기준값과 Blender→엔진 날씨 마스크 전달 원칙은 [`references/weather-physical-values.md`](references/weather-physical-values.md)를 참고한다.

환경 단서로 푸는 추리 설계는 [`references/environment-mystery.md`](references/environment-mystery.md)를 읽는다.

## 언제

- 지형·동굴(복셀)·날씨·식생·길찾기·AI·상호작용·서사/포렌식 런타임을 구성하거나 점검할 때.

## 절차

1. **지형**: `terrain.generate`(하이트맵·스플랫·레이어). 32레이어는 `Terrain.control_map`(빈 값 = 기존 8레이어, +0.2 ms 이내).
2. **복셀**: 높이장 클립맵을 기본 지면으로 두고, 복셀(`voxel.edit` → `voxel.status`)은 동굴·파괴 구역 **덧씌움 볼륨**으로만 쓴다.
3. **날씨·렌즈**: `weather.set {"state":"rain","transition_s":0}` → `weather.get`(입자 파이프라인 사전 생성). 렌즈 물방울은 `camera.lens`·`camera.splash`.
4. **식생·소품**: `scene.scatter_grounded`·`scene.place_grounded` → `scene_spatial_query`로 뜸·관통·가림 검증. 풀 룩은 `grass.set` → `grass.get`.
5. **내비·AI·플레이테스트**: `nav.path`, `ai.status`·`ai.noise`, `sim.playtest`·`sim.step`.
6. **상호작용·서사·포렌식**: `interact.input` → `interact.status`·`physics.stats`; `narrative.status`·`narrative.act`·`narrative.hint`·`narrative.export_ink`; `forensics.scan`·`forensics.break`·`forensics.timeline`·`forensics.status`.

## 환경 간접 통제·금지 게이트 (《The Art of Game Design》 원리 반영)

- 화살표 UI 대신 **지형 제약·랜드마크·스플랫/식생 색 대비·NPC 시선과 동선·공간 음향**으로 유도하고, 압박/개방과 진입 전환점을 만든다.
- 시선 초점 동선에 식생·디테일·음향을 집중하고 외곽을 단순화해 60fps(15 ms) 균형을 지킨다.
- 복셀을 단독 지면으로 쓰지 않는다(Δp50 +1.35 ms, E3 IMPOSSIBLE 1). 첫 세트 업로드는 로딩 중 1회(최대 6 ms).
- NPC·`VatCrowd` 재생 배율이 `0.7~1.3` 밖이면 클립을 교체해 발 미끄러짐을 막는다.

## 연계

- 시야선·콜라이더 게이트: `yunreal-quality-loop`. 빗소리·공간 음향: `yunreal-audio`. 서사 설계: `story-narrative-spec`. 장면 배치: `yunreal-scene`.
