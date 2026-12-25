---
name: yunreal-game-brief
description: YunReal 새 게임의 시작점 — 아이디어 한 줄에서 질문 1라운드(7문항) → 1페이지 game-brief.md → 첫 3D 수직 슬라이스 자동 빌드(scripts/brief_to_slice.py, 엔진 MCP만) → 품질 게이트·개선 루프 점수 보고 → 브리프를 고쳐 다시 빌드. Use when the user pitches a new game idea, asks for a game brief / prototype / first vertical slice, or says "make me a game where ...".
---

# yunreal-game-brief — 아이디어 → 브리프 → 첫 수직 슬라이스

`yunreal-expert` 라우터 **앞단**이다. 아직 장면이 없고 "이런 게임을 만들고 싶다"에서 시작하면 이 스킬을 먼저 쓴다. 슬라이스가 생긴 뒤의 세부 작업(장면 편집·룩·성능·오디오)은 `yunreal-expert`로 도메인 스킬을 고른다.

## 언제

- "OO 같은 게임 만들어 줘", "게임 아이디어가 있는데", "프로토타입 / 수직 슬라이스 / 브리프부터".
- 기존 브리프를 고쳐 슬라이스를 다시 만들 때("방을 하나 더", "더 어둡게", "밸브 대신 수집").

## 절차

1. **질문은 한 번에, 한 라운드만.** 사용자가 이미 답한 것은 묻지 않는다. 남은 것만 한 메시지에 번호로 묻고, 각 문항에 기본값을 붙여 "모르면 기본값으로 갑니다"라고 쓴다. 답이 오면 더 묻지 않는다.
   1. 한 문장 피치(누가, 어디서, 무엇을)
   2. 장소: 실내(방·복도) / 실외(섬·숲·사막…) — 기본: 피치에서 추정
   3. 플레이어가 반복하는 행동(문 열기·밸브 돌리기·수집·서랍 뒤지기·케이블 연결 중 1~3개) — 기본: 수집 + 문
   4. 분위기(시간대·날씨·빛) — 기본: 실내 중립 조명 / 실외 오후 맑음
   5. 색 팔레트 단어 2~3개(steel·rust·teal·sand·moss·stone·wood·ivory·crimson·amber·navy·concrete·brass, 한국어 가능) — 기본: 장소별
   6. 첫 슬라이스 크기(구역 2~4개) — 기본 3
   7. 그림체와 시점: photoreal(실사) / cel_shading(만화) / retro_3d(옛 콘솔) / pixel_art(도트) / sketch(연필) / watercolor(수채화) / 1bit(흑백 2색) / wireframe(선), 필요하면 "쿼터뷰(isometric)" — 기본: photoreal, 원근 시점. 답은 브리프에 적고, 슬라이스가 생긴 뒤 `render.set_style_preset`·`camera.set_projection`으로 적용해 `scene.save`한다
2. **1페이지 브리프 작성**: [`game-brief.template.md`](game-brief.template.md)를 복사해 채운다. 규칙:
   - `## In your words`에는 사용자의 말과 답을 **그대로** 옮긴다(요약·수정 금지). 이후 변경은 이 절과 대조한다.
   - 사용자가 주지 않은 값은 채우되 끝에 `*(guessed)*`, "알아서 해"에 대한 답은 `*(provisional)*`를 붙인다. 표시 없는 값 = 사용자가 말한 값.
   - 한 화면을 넘기지 않는다. 두 문단이 필요하면 브리프가 아니라 설계 문서다.
   - `## Build hints`의 `- key: value` 줄은 빌더가 읽는다: `archetype`(interior/exterior), `zones`(2~4), `objectives`(door, valve, collect, drawer, terminal 중 쉼표 목록, 구역 순서대로 반복), `mood`(자유 문장: night·fog·rain·sunset·dark·warm·neon…), `palette`(위 단어), `seed`(정수). 비우면 본문 낱말에서 추정하고 보고서 `guessed`에 남긴다.
3. **빌드 + 판정 + 루프**(릴리스 플레이어 필요, `yunreal-perf` 함정 참고):
   `. .\scripts\vulkan_env.ps1; python -P scripts/brief_to_slice.py --brief <brief.md> --out <슬라이스 폴더> [--seed-defect]`
   - `--out`은 저장소 안 폴더, 또는 `yunreal.project.json`이 있는 외부 게임 프로젝트 안 폴더다. 프로젝트 세션에서는 이 명령을 엔진 루트에서 실행하고 `--out <프로젝트 폴더>/slices/<이름>`처럼 절대 경로를 준다. 그 밖의 폴더는 거부한다.
   - 장면 파일은 엔진만 쓴다(`scene.save` → `scene.load` → `material.write` → `scene.patch` → `scene.save`). 손으로 장면 JSON을 쓰지 않는다.
   - 걷기 점검(`sim.step` + `autoWalkSec`) → 게이트 설정 `<out>/gate.json` 자동 작성(구역 카메라 → 목표 시야선, 첫·끝 구역 캡처) → `scripts/quality_gate.py` → 실패면 `scripts/refine_loop.py`, 채택한 보정은 장면에 저장.
   - `--seed-defect`는 목표 물체 콜라이더 제거 + 마지막 시야선 가림 상자를 넣어 루프가 이 슬라이스에서 실제로 고치는지 따로 보인다(저장하지 않음).
   - 결과: `<out>/report.json`(단계별 초, 처음·최종 점수, 실패 항목, 보정, 걷기 거리).
4. **보고**: 점수(처음 → 최종), 걸린 시간, 캡처 2장, 추정한 값 목록을 보여 주고 "브리프에서 바꿀 것"을 하나만 묻는다. 답을 `In your words` 아래 `After play:` 줄로 붙이고, Build hints를 고쳐 3단계를 다시 돈다.

## 범위와 한계

- 첫 슬라이스는 **그레이박스**다: 기본 도형 + 팔레트 재질 + 조명·하늘·날씨·안개 + 1인칭 이동·잡기(`samples/upsilon/scripts/fp_interact.ts` 복사본) + 상호작용 물체(`Interactable` door·valve·drawer·cable_plug·prop). 사실적 에셋은 `yunreal-asset-mesh`, 지형은 `yunreal-world`, 룩은 `yunreal-render-look`으로 이어 간다.
- 승패 규칙·UI·적 AI는 만들지 않는다(브리프의 `Goal & fail state`는 다음 단계 스크립트의 수용 기준으로 남긴다).
- 에이전트 수십 개·스튜디오 역할 체계는 쓰지 않는다. 이 스킬 하나 + 스크립트 두 개(`scripts/slice_plan.py`, `scripts/brief_to_slice.py`)가 전부다.

## 연계

- 스토리·퀘스트·NPC 대사·분기·컷신: `story-narrative-spec`(비트 시트 선작성 + 검수 게이트 4개).
- 무료 에셋 가져오기(game-assets MCP, CC0 기본): `yunreal-asset-mesh`.
- 슬라이스 이후 작업: `yunreal-expert`(도메인 라우터). 점수·보정 규칙 세부: `yunreal-quality-loop`. 장면 편집: `yunreal-scene`. 예산·프레임: `yunreal-perf`.
- TTS·립싱크 같은 선택 모델은 `yunreal setup --packs <id>`로 받는다(`packs/packs.json`, `yunreal-audio`).
