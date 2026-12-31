---
name: yunreal-expert
description: YunReal 엔진 작업의 첫 진입점(라우터). 장면·렌더·성능·에셋·캐릭터·오디오·VFX·월드·품질 게이트 중 어느 도메인 스킬을 쓸지 고르고, 엔진 MCP(`yunreal_player --mcp`) 사용 규칙을 알려 준다. Use for any YunReal engine / game scene / MCP tool request before picking a domain skill.
---

# yunreal-expert — 도메인 라우터

YunReal 엔진(C++23, Vulkan/NVRHI, Flecs ECS, MCP 브리지)에서 일을 시작할 때 이 스킬로 도메인을 고른 뒤 해당 스킬을 연다. 한 요청이 여러 도메인에 걸치면 **주 결과물**의 도메인을 고르고, 나머지는 그 스킬의 "연계" 절을 따른다.

## 라우팅 표

판정 규칙: 요청 문장에 아래 키워드가 가장 많이 들어간 행을 고른다. 동점이면 표의 위쪽 행을 고른다. 한글 키워드는 부분 일치, 영어 키워드는 단어 앞 경계 일치(`rig`는 `trigger`에 걸리지 않는다)이며 대소문자를 가리지 않는다(`scripts/skill_route_eval.py`가 이 표를 그대로 읽는다).

| 스킬 | 이럴 때 | 키워드 |
| :--- | :--- | :--- |
| `yunreal-game-brief` | 아직 장면이 없는 새 게임: 아이디어 → 질문 1라운드 → 1페이지 브리프 → 첫 수직 슬라이스 빌드·게이트 | 게임 아이디어, game idea, 게임을 만들고, 게임 만들, make a game, new game, 새 게임, 브리프, brief, 기획, 피치, pitch, 프로토타입, prototype, greybox, 그레이박스, 수직 슬라이스, vertical slice, 첫 슬라이스, playable version, 플레이 가능한 |
| `yunreal-quality-loop` | 장면을 점수로 판정하고 결함을 자동으로 고치는 반복 | quality gate, 품질 게이트, refine, 개선 루프, 자동 보정, 점수, score, 결함, defect, 시야선, sightline, 콜라이더 누락, missing collider, 판정, long_qa, 장기 게이트, long-horizon, 회귀 게이트 |
| `yunreal-perf` | 프레임 시간·히치·힙 할당·예산 | 성능, perf, 프레임 시간, frame time, p50, p99, 히치, hitch, 예산, budget, profile, 프로파일, 느려, slow, fps, perf_gate, prewarm, 파이프라인 생성 |
| `yunreal-audio` | 소리 재생·절차 사운드·음성 합성·효과음 생성·WAV 검사 | 오디오, audio, 소리, sound, 사운드, 음성, voice, tts, 낭독, 대사, 효과음, sfx, wav, 발소리, footstep, 앰비언스, ambience, 리버브, reverb, 클리핑, clipping |
| `yunreal-vfx-material` | 파티클·이펙트·재질 그래프·텍스처 베이크 | vfx, 이펙트, effect, 파티클, particle, effekseer, efkefc, 불꽃, 연기, smoke, 재질 그래프, material graph, 녹슨, rust, 긁힘, 마모, 텍스처 베이크, bake, 노이즈 텍스처 |
| `yunreal-character-anim` | 캐릭터 리그·애니메이션 클립·모션 QA·의복 | 캐릭터, character, 애니메이션, animation, anim, 리그, rig, 스키닝, skinning, bone, 모션, motion, 걷기, walk, 의복, 치마, cloth, 발 미끄러짐, foot slide, ozz, 불쾌한 골짜기, uncanny |
| `yunreal-asset-mesh` | 외부 에셋 가져오기·메시 생성·LOD·압축·린트 | 에셋, asset, import, 가져오기, glb, gltf, 메시, mesh, lod, 폴리곤, triangle, 압축, meshlet, conditioner, 다양체, manifold, 메시 린트, 생성 메시, trellis |
| `yunreal-world` | 지형·복셀·날씨·물·식생 배치·내비·AI·상호작용·서사 | 지형, terrain, 복셀, voxel, 동굴, 날씨, weather, 빗, rain, 안개, fog, 바람, wind, 수면, water, 바다, 식생, foliage, 나무, tree, scatter, 내비, nav, 길찾기, ai 에이전트, door, 상호작용, interact, 서사, narrative, 퀘스트 |
| `yunreal-render-look` | 캡처·룩 프리셋·카메라 구도·골든 비교·셰이더 | 렌더, render, 캡처, capture, 스크린샷, screenshot, 룩, look, 톤, 노출, exposure, 조명, light, 그림자, shadow, 카메라, camera, 구도, framing, 렌즈, lens, 골든, golden, 셰이더, shader, 리뷰 팩 |
| `yunreal-scene` | 장면 파일·엔티티·컴포넌트 편집·저장·되돌리기 | 장면, scene, 엔티티, entity, 컴포넌트, component, 배치, place, 패치, patch, 저장, save, 로드, load, 체크포인트, checkpoint, 롤백, rollback, 프리팹, prefab, json |

## 앞단: 새 게임이면 브리프부터

장면도 브리프도 없이 "이런 게임을 만들고 싶다"로 시작하면 도메인 스킬보다 `yunreal-game-brief`를 먼저 쓴다: 질문 1라운드 → `game-brief.md` 1페이지 → `scripts/brief_to_slice.py`가 엔진 MCP로 그레이박스 수직 슬라이스를 만들고 품질 게이트·개선 루프로 점수를 낸다. 슬라이스가 생긴 뒤의 일(장면 편집·룩·성능·오디오…)은 아래 표로 고른다. 재미 장치(콤보·위험과 보상·긴장 조절 등)의 선정과 수치는 `game-fun-mechanics` 스킬을 따른다. 선택 모델(TTS 등)은 `yunreal setup --packs <id>`(`packs/packs.json`)로 받는다.

## 공통 규칙(모든 도메인)

1. **엔진 MCP로 일한다.** `yunreal_player --mcp --scene <장면>`을 띄우고 JSON-RPC(`tools/call`)로 도구를 부른다. 도구 목록은 `tools.index` → `tools.domain` → `tools.describe`로 찾는다. 장면 데이터를 손으로 만드는 파이썬 가공은 피하고 `scene.patch`·전용 도구를 쓴다.
2. **고치기 전에 `scene.checkpoint`, 실패하면 `scene.rollback`.** 여러 단계는 `batch.run`(조건부 DAG)으로 묶는다.
3. **기본 꺼짐·비트 동일.** 새 기능은 옵션으로 켜고, 끈 상태가 이전 릴리스와 0픽셀이어야 한다(`render.capture_aov` 대조).
4. **가드레일**: 경로 D D12 1080p p50 ≤ 15.0 ms, 검증 오류 0, `scripts/perf_gate.py` 통과, `/W4 /WX` 경고 0.
5. **라이선스**: GPL 금지, 별도 라이선스 샘플 에셋 복사 금지, 새 의존성은 `THIRD_PARTY_LICENSES.md` + `python scripts/check_third_party_licenses.py`.
6. 문서·보고는 한국어, 코드·식별자는 영어(`AGENTS.md`).

## 장기 품질 게이트(v2, `tools/long_qa/`)

정지 화면 리뷰(`yunreal-quality-loop`의 `scripts/quality_gate.py`)를 통과한 장면을 **60초 동안 실제로 굴려** 네 축을 판정하는 회귀 게이트. 이동·상호작용·충돌·저장/로드·카메라 회전을 시나리오대로 재생한다. 렌더·물리·애니메이션·상호작용·저장 코드를 바꿨거나 AI가 만든 장면을 넘기기 전에 돌린다.

```powershell
. .\scripts\vulkan_env.ps1                                   # release 플레이어 필요
python -P tools/long_qa/run.py --self-test                    # 판정 로직만, GPU 없이
python -P tools/long_qa/run.py --scenario tools/long_qa/scenarios/upsilon_core.json --out build/long_qa/up
python -P tools/long_qa/run.py --scenario <시나리오> --matrix --clean-runs 5   # 결함 주입 검출 + 오탐률
python -P tools/long_qa/report.py --matrix <out>/matrix.json --run up=<out>/clean1/gate.json --out <dir>
```

종료 코드 0 통과 / 1 실패 / 2 실행 불가. 결과 `<out>/gate.json`(검사별 행, 프레임 지표, 물리 추이). 한 검사라도 실패하면 그 축과 게이트가 실패한다.

| 축 | 판정 |
| :--- | :--- |
| visual | 관찰 카메라를 0 / 30 / 60 s에 캡처: 검은 프레임·하이라이트 클리핑·죽은 타일·마젠타·잡음 타일, 정적 시점은 0 s와 블록 차이, Vulkan 검증 오류 0 |
| consistency | 카메라를 돌렸다 되돌린 뒤와 `scene.save_delta`→`load_delta` 뒤의 배치·방향·상호작용 값(+`status_fields`)·화면이 같음 |
| physics | 60 s 연속 표본: NaN, 속도 폭주, 바닥 터널링, 경계 이탈 0 |
| action | 각 입력의 의도한 결과(이동 거리·yaw·문/밸브 값·이벤트)만 일어남(다른 동적 바디는 그대로) |

새 장면은 `tools/long_qa/scenarios/*.json`을 복사해 만든다. 입력은 `do`: `keys`(재생 키, `samples/upsilon/scripts/fp_interact.ts`의 `r`/`f` 피치 포함) · `interact`(`interact.input`) · `drive`(`character.drive`) · `look`(`camera.look`) · `tool` · `rotate_return` · `save` · `load` · `wait`. `SkinnedCharacter`·`CameraDirector` 장면은 `"render_tick": true`가 필요하다(프레임을 렌더해야 움직인다). 결함은 `faults`에 `axis`(실패해야 하는 축)와 함께 적는다. 실패가 진짜 결함인지 시나리오 기대값 오류인지 캡처와 `gate.json`으로 먼저 확인하고, 기대값을 느슨하게 해서 덮지 않는다. 한계: `docs/experiments/phase_i5/IMPOSSIBLE.md`.

## 도메인이 애매할 때

- "왜 느린가" + "고쳐라" → `yunreal-perf`로 원인을 잰 뒤 `yunreal-quality-loop`로 자동 보정.
- 에셋을 가져와 캐릭터에 입힘 → 주 결과물이 캐릭터면 `yunreal-character-anim`.
- 비 오는 장면의 빗소리 → 소리가 결과물이면 `yunreal-audio`, 비 효과 자체면 `yunreal-world`(`weather.set`).
