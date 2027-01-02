---
name: yunreal-expert
stage: [plan, art, dev, qa]
triggers: [yunreal, 엔진, engine, mcp, 도메인, 라우터, router, 스킬, skill]
summary: YunReal 엔진 작업의 첫 진입점(라우터)과 전 도메인 공통 MCP·가드레일 규칙
references: [references/long-qa.md, references/cpp-batch-rules.md, references/skill-and-portfolio.md]
description: YunReal 엔진 작업의 첫 진입점(라우터). 장면·렌더·성능·에셋·캐릭터·오디오·VFX·월드·품질 게이트 중 어느 도메인 스킬을 쓸지 고르고 엔진 MCP 사용 규칙을 알려 준다. Use for any YunReal engine / game scene / MCP tool request before picking a domain skill.
---

# yunreal-expert — 도메인 라우터

YunReal 엔진(C++23, Vulkan/NVRHI, Flecs ECS, MCP 브리지) 작업 시작 시 이 표로 도메인 스킬을 고른다. 전체 기계 판독 색인은 `skills/INDEX.json`이며, 아래 표는 `python -P scripts/skills_sync.py`가 각 스킬 frontmatter에서 자동 생성한다. 장기 회귀 게이트(`tools/long_qa/`) 상세는 [`references/long-qa.md`](references/long-qa.md), 오프라인 C++ 배치·스트리밍 규칙은 [`references/cpp-batch-rules.md`](references/cpp-batch-rules.md)를 읽는다.

만든 기법을 스킬·이력·포트폴리오로 옮길 때는 [`references/skill-and-portfolio.md`](references/skill-and-portfolio.md)를 읽는다.

## 라우팅 표

판정 규칙: 요청에 아래 키워드가 가장 많이 들어간 행을 고른다(동점은 위쪽 행; 한글 부분 일치, 영어 단어 앞 경계 일치, 대소문자 무시 — `scripts/skill_route_eval.py`가 읽는다).

<!-- AUTO-ROUTER:START -->
| 스킬 | 이럴 때 | 키워드 |
| :--- | :--- | :--- |
| `game-fun-mechanics` | 재미 메커닉 20종 선별·튜닝 초기값·금지 게이트와 핵심 게임 디자인 원리 | 재미, fun, 메커닉, mechanic, 콤보, combo, 위험 보상, risk reward, 퍼펙트 타이밍, perfect timing, 시너지, synergy, 튜닝, tuning, fun_tuning, toy first, 흥미 곡선, 퍼즐, puzzle |
| `story-narrative-spec` | 게임 시나리오·퀘스트·NPC 대사·분기 DAG·컷신 비트 작성과 4개 검수 게이트 | 스토리, 시나리오, 퀘스트, 대사, 분기, 컷신, story, plot, quest, dialogue, narrative, 비트 시트, 복선, CHARACTERS, STORY_RULES |
| `ui-layout-spec` | 6개 공식 디자인 시스템 기반 UI 레이아웃·간격·그리드·타이포·포커스 결정론적 규칙 | ui, hud, 레이아웃, layout, 메뉴, menu, 인스펙터, inspector, imgui, rmlui, 타이포, typography, 포커스, focus, 그리드, grid, 간격, spacing |
| `yunreal-game-brief` | 아직 장면이 없는 새 게임: 질문 1라운드 → 1페이지 브리프 → 첫 수직 슬라이스 빌드·게이트 | 게임 아이디어, game idea, 게임을 만들고, 게임 만들, make a game, new game, 새 게임, 브리프, brief, 기획, 피치, pitch, 프로토타입, prototype, greybox, 그레이박스, 수직 슬라이스, vertical slice, 첫 슬라이스, playable version, 플레이 가능한 |
| `yunreal-perf` | 프레임 시간·히치·힙 할당·파이프라인 생성 프로파일링과 회귀 예산 판정 | 성능, perf, 프레임 시간, frame time, p50, p99, 히치, hitch, 예산, budget, profile, 프로파일, 느려, slow, fps, perf_gate, prewarm, 파이프라인 생성 |
| `yunreal-quality-loop` | 장면 품질 게이트(0~100)·자동 개선 루프·그레이박스 리스크 검증·플레이테스트 5질문 | quality gate, 품질 게이트, reference score, reference-score, 레퍼런스 점수, ref_score_capture, refine, 개선 루프, 자동 보정, 점수, score, 결함, defect, 시야선, sightline, 콜라이더, collider, 콜라이더 누락, missing collider, 판정, long_qa, 장기 게이트, long-horizon, 회귀 게이트, 점검, 플레이테스트, playtest, 재검증, re-verify, checks |
| `yunreal-asset-mesh` | 외부 에셋 가져오기·Conditioner·메시 생성·LOD·압축·다양체 린트와 무료 에셋 규칙 | 에셋, asset, import, 가져오기, glb, gltf, 메시, mesh, lod, 폴리곤, triangle, 압축, meshlet, conditioner, 다양체, manifold, 메시 린트, 생성 메시, trellis, game-assets, opengame-gcd, blender |
| `yunreal-audio` | 절차 사운드·음성 합성(TTS)·효과음/BGM 생성·SoundCue·WAV 품질 게이트 | 오디오, audio, 소리, sound, 사운드, 음성, voice, tts, 낭독, 대사, 효과음, sfx, wav, 발소리, footstep, 앰비언스, ambience, 리버브, reverb, 클리핑, clipping, bgm |
| `yunreal-character-anim` | 캐릭터 리그·클립·모션 QA·의복·머리카락·피부/얼굴·립싱크·코루틴/트랙 컷신 | 캐릭터, character, 애니메이션, animation, anim, 리그, rig, 스키닝, skinning, bone, 모션, motion, 걷기, walk, 의복, 치마, cloth, 발 미끄러짐, foot slide, ozz, 불쾌한 골짜기, uncanny, 립싱크, lipsync, 표정, facial, 컷신, sequence |
| `yunreal-combat-feel` | 전투·액션 장르 전용 타격감 12종 정량 기준·구현 절차·금지 게이트 | 타격감, 전투, 히트스톱, 넉백, 피격, 손맛, combat feel |
| `yunreal-render-look` | AOV 캡처·골든 비교·리뷰 팩·룩 프리셋·조명/시선 초점·카메라 구도 QA·셰이더 | 렌더, render, 캡처, capture, 스크린샷, screenshot, 룩, look, 톤, 노출, exposure, 조명, light, 그림자, shadow, 카메라, camera, 구도, framing, 렌즈, lens, 골든, golden, 셰이더, shader, 리뷰 팩 |
| `yunreal-vfx-material` | 엔진 GPU 파티클(VfxRecipe)·Effekseer 변환·절차 재질 그래프 베이크·노이즈·셰이더 효과 | vfx, 이펙트, effect, 파티클, particle, effekseer, efkefc, 불꽃, 연기, smoke, 재질 그래프, material graph, procedural material, 녹슨, rust, 긁힘, scratch, 마모, 텍스처 베이크, bake, 노이즈 텍스처, 디졸브, dissolve, 충격파, shockwave |
| `yunreal-scene` | 장면 파일·엔티티·컴포넌트 MCP 편집·지면 배치·체크포인트·카메라 연출·간접 통제 | 장면, scene, 엔티티, entity, 컴포넌트, component, 배치, place, 패치, patch, 저장, save, 로드, load, 체크포인트, checkpoint, 롤백, rollback, 프리팹, prefab, json |
| `yunreal-world` | 지형·복셀 덧씌움·날씨·식생 산포·내비/AI·상호작용·서사/포렌식과 환경 간접 통제 | 지형, terrain, 복셀, voxel, 동굴, 날씨, weather, 빗, rain, 안개, fog, 바람, wind, 수면, water, 바다, 식생, foliage, 나무, tree, scatter, 내비, nav, 길찾기, ai 에이전트, door, 상호작용, interact, 서사, narrative, 퀘스트 |
<!-- AUTO-ROUTER:END -->

## 새 게임 시작·도메인 경계

- 장면 없이 새 게임을 시작하면 `yunreal-game-brief` → `game-fun-mechanics` 순으로 시작한다. 선택 모델은 `yunreal setup --packs <id>`(`packs/packs.json`).
- "왜 느린가 + 고쳐라" → `yunreal-perf` 측정 후 `yunreal-quality-loop` 보정.
- 에셋을 캐릭터에 적용 → 주 결과물이 캐릭터면 `yunreal-character-anim`. 빗소리 자체는 `yunreal-audio`, 비 효과는 `yunreal-world`.

## 공통 규칙 (모든 도메인)

1. **엔진 MCP 우선**: `yunreal_player --mcp --scene <장면>` JSON-RPC(`tools.index` → `tools.domain` → `tools.describe`). 손으로 장면 JSON을 쓰지 않는다.
2. **안전 편집**: 수정 전 `scene.checkpoint`, 실패 시 `scene.rollback`, 다단계는 `batch.run`.
3. **기본 꺼짐·비트 동일**: 새 기능은 옵션으로 켜고 끈 상태는 이전 릴리스와 0픽셀(`render.capture_aov`).
4. **가드레일**: 경로 D D12 1080p p50 ≤ 15.0 ms, 검증 오류 0, `scripts/perf_gate.py` 통과, `/W4 /WX` 경고 0.
5. **라이선스·언어**: GPL 및 별도 라이선스 샘플 복사 금지(`THIRD_PARTY_LICENSES.md`, `scripts/check_third_party_licenses.py`). 문서·보고는 한국어, 코드·식별자는 영어(`AGENTS.md`).
