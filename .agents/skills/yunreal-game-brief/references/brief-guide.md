# 브리프 작성·카메라 결정·빌드 가이드

## 질문 1라운드 (7문항)

사용자가 이미 답한 것은 묻지 않는다. 남은 것만 한 메시지에 번호로 묻고, 각 문항에 기본값을 붙여 "모르면 기본값으로 갑니다"라고 쓴다. 답이 오면 더 묻지 않는다.

1. 한 문장 피치(누가, 어디서, 무엇을)
2. 장소: 실내(방·복도) / 실외(섬·숲·사막…) — 기본: 피치에서 추정
3. 플레이어가 반복하는 행동(문 열기·밸브 돌리기·수집·서랍 뒤지기·케이블 연결 중 1~3개) — 기본: 수집 + 문
4. 분위기(시간대·날씨·빛) — 기본: 실내 중립 조명 / 실외 오후 맑음
5. 색 팔레트 단어 2~3개(`steel`·`rust`·`teal`·`sand`·`moss`·`stone`·`wood`·`ivory`·`crimson`·`amber`·`navy`·`concrete`·`brass`, 한국어 가능) — 기본: 장소별
6. 첫 슬라이스 크기(구역 2~4개) — 기본 3
7. 그림체와 시점: `photoreal`(실사) / `cel_shading`(만화) / `retro_3d`(옛 콘솔) / `pixel_art`(도트) / `sketch`(연필) / `watercolor`(수채화) / `1bit`(흑백 2색) / `wireframe`(선), 필요하면 "쿼터뷰(isometric)" — 기본: `photoreal`, 원근 시점. 슬라이스 생성 뒤 `render.set_style_preset`·`camera.set_projection`으로 적용해 `scene.save`한다.

## 브리프 작성 규칙 (`design/brief.md`)

[`../game-brief.template.md`](../game-brief.template.md)를 복사해 채운다.

- `## In your words`에는 사용자의 말과 답을 **그대로** 옮긴다(요약·수정 금지). 이후 변경은 이 절과 대조한다.
- 사용자가 주지 않은 값은 끝에 `*(guessed)*`, "알아서 해"에 대한 답은 `*(provisional)*`를 붙인다. 표시 없는 값 = 사용자가 말한 값.
- 본문은 한 화면을 넘기지 않는다(`## Fun mechanics`·`## Forbidden checklist` 제외).
- `## Build hints`의 `- key: value` 줄: `archetype`(`interior`/`exterior`), `zones`(2~4), `objectives`(`door`, `valve`, `collect`, `drawer`, `terminal`), `mood`, `palette`, `seed`, 선택 키 `genre`·`mechanics`.

## 착수 전 점검 (《The Art of Game Design》 원리 반영)

브리프를 확정하고 슬라이스 빌드에 들어가기 전에 아래를 확인한다(상세: `game-fun-mechanics`의 `references/design-principles.md`).

- **Toy First**: 첫 구역에서 목표·점수 없이 30초 동안 이동·상호작용 조작 자체가 재미있는지 확인한다.
- **4대 요소·통합 테마**: 메커닉·스토리·미학·기술이 피치의 한 문장 경험과 어긋나지 않는지 점검한다.
- **우아함·흥미 곡선·퍼즐 4원칙**: 구역 2~4개 안에서 훅→상승→클라이맥스→여운이 이어지고, 도구 하나가 여러 역할을 하며, 퍼즐 목표·피드백이 즉시 읽히는지 확인한다.
- **착수 전 5필터**: 재미·차별성·범위/기술·명확성·완성 가능성 중 하나라도 막히면 브리프를 먼저 고친다.

## 카메라 결정 (브리프의 `Camera` 줄)

묻지 않고 추정해 `*(guessed)*`로 적되 아래 네 가지를 한 줄에 담는다(근거·수치: `yunreal-scene`).

- **구도**: 1인칭 / 어깨너머(`follow`) / 횡스크롤(`side` + 데드존) / 레일(`dolly`). 주인공은 3분할 선, 리드룸은 등 뒤의 약 2배, 헤드룸 5~10%.
- **렌즈**: 탐험 24~35 mm, 대화 50~85 mm. 한 구역에서 렌즈를 바꾸면 이유를 적는다.
- **대화 축**: 180도 법칙 기준 한쪽을 정하고, 문·창·목표물은 카메라 반대편에 둔다. 대사 전환은 J/L컷 기본.
- **흔들림 상한**: 타격 trauma 0.2~0.6. 멀미 방지 설정(흔들림 0%, 수평선 고정)에서도 정보가 빠지지 않게 소리·화면 표시를 병행한다.

## 빌드와 범위·한계

- 실행: `. .\scripts\vulkan_env.ps1; python -P scripts/brief_to_slice.py --brief design/brief.md --out <슬라이스 폴더> [--seed-defect]`
  - `--out`은 저장소 안 폴더 또는 `yunreal.project.json`이 있는 외부 게임 프로젝트 안 폴더.
  - 엔진 MCP만 사용(`scene.save` → `scene.load` → `material.write` → `scene.patch` → `scene.save`).
  - 걷기 점검(`sim.step` + `autoWalkSec`) → `<out>/gate.json` → `scripts/quality_gate.py` → 실패 시 `scripts/refine_loop.py` → `<out>/report.json` (`design/`가 있는 프로젝트는 `qa/gates/<out 이름>/gate.json`·`report.json`, 튜닝은 `design/tuning/fun_tuning.json`).
  - `--seed-defect`는 결함 주입 복구 확인용(저장하지 않음).
- 첫 슬라이스는 **그레이박스**다(기본 도형 + 팔레트 재질 + 조명·날씨 + `samples/upsilon/scripts/fp_interact.ts` 복사본 + `Interactable`).
- 선정한 재미 메커닉·승패 규칙·UI·적 AI는 자동 구현되지 않으며, 다음 단계 `scripts/`가 `design/tuning/fun_tuning.json`과 브리프 수용 기준을 따라 구현한다.
- 에이전트 다수·스튜디오 역할 체계 대신 이 스킬과 `scripts/slice_plan.py`·`scripts/brief_to_slice.py`로 완결한다.
