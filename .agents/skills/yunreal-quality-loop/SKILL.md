---
name: yunreal-quality-loop
stage: [qa]
triggers: [quality gate, 품질 게이트, reference score, reference-score, 레퍼런스 점수, ref_score_capture, refine, 개선 루프, 자동 보정, 점수, score, 결함, defect, 시야선, sightline, 콜라이더, collider, 콜라이더 누락, missing collider, 판정, long_qa, 장기 게이트, long-horizon, 회귀 게이트, 점검, 플레이테스트, playtest, 재검증, re-verify, checks]
summary: 장면 품질 게이트(0~100)·자동 개선 루프·그레이박스 리스크 검증·플레이테스트 5질문
references: [references/qa-and-playtest.md, references/reference-score-loop.md, references/photo-match.md, references/nanolize-guard.md]
description: YunReal 장면 품질 게이트와 자동 개선 루프 — 캡처·프로파일·시야선·콜라이더·노출·검증 오류 0~100 점수 판정(scripts/quality_gate.py), scene.patch 자동 보정(scripts/refine_loop.py), 리스크 우선 그레이박스·플레이테스트 5질문. Use when a scene must be scored, gated, playtested, or automatically fixed.
---

# yunreal-quality-loop — 품질 게이트·개선 루프·플레이테스트

컨택트 시트·1:1 타일 크롭·개선 루프 상세 표·플레이테스트 5질문 양식은 [`references/qa-and-playtest.md`](references/qa-and-playtest.md)를 읽는다.

이미지 레퍼런스와 캐릭터·소품·배경·룩데브를 비교할 때는 [레퍼런스 점수 개선 절차](references/reference-score-loop.md)를 따른다. 카메라 선고정, 부위별 90점 및 나란히 비교, 한 부위씩 수정과 불합격 롤백, 정체 보고, `NEXT.md` 세션 인계를 적용한다.
사진 한 장에서 렌즈·수평·태양각을 역산해 카메라·조명을 먼저 맞추려면 [사진 정합](references/photo-match.md)을 따른다.
워커 제출 전 정적 점검·기준선 회귀 차단·실패 단언 압축은 [`references/nanolize-guard.md`](references/nanolize-guard.md)를 따른다.

## 언제

- 장면 품질 점수 판정, 결함(콜라이더 누락·시야 가림·예산 초과·노출 붕괴) 자동 보정, 사람 리뷰 전 사전 게이트, 플레이테스트 기록 및 기획 역반영 시.

## 절차

1. **게이트 판정**: `scripts/quality_gates/<scene>.json`(예: `scripts/quality_gates/upsilon_core.json`) 작성 → 릴리스 플레이어로 실행:
   `. .\scripts\vulkan_env.ps1; python -P scripts/quality_gate.py --config <설정> --out qa/gates/<이름> --sheet`
   - 가중 점수(0~100): budget 30, sightline 25, colliders 20, exposure 15, validation 10. 판정 로직만 점검: `--self-test`.
   - 엔진 MCP(`render.profile_frame`, `level.sightline`, `scene.inspect`, `render.capture_aov`)만 사용.
2. **컨택트 시트 + 1:1 타일 크롭**: `<out>/sheet.jpg`로 구도·누락을 1턴에 확인하고, 첫 최종 프레임부터 `scripts/contact_sheet.py <frame.png> --tile-crop`으로 세부 결함을 검수한다.
3. **자동 개선 루프**: `python -P scripts/refine_loop.py --config <설정> --out qa/gates/<이름>_refine` (최대 3회, 매 단계 `scene.checkpoint`, 하락 시 `scene.rollback`, 종료 후 새 세션 재검증). 채택 보정은 `scene.patch` → `scene.save`.
4. **리스크 우선 루프·기반/장식 분리(《The Art of Game Design》 원리 반영)**:
   - 가장 불확실한 핵심 재미·기술 리스크부터 그레이박스로 검증한다.
   - **기반 기술**(조작·충돌·시야선·60 Hz·15 ms)이 안정화되기 전에 **장식 기술**(고비용 후처리·장식 에셋)을 투입하지 않는다.
5. **플레이테스트 5질문 기록·역반영**: Why / Who / Where / What / How를 `qa/playtests/`에 기록하고, 도출된 수정 결정은 `design/changes.md`에 역반영한다.

## 금지 게이트

- GPU 경합 상태에서 예산을 판정하거나, 기대값을 느슨하게 낮춰 실패를 덮지 않는다.
- 기반 기술 게이트 미통과 상태에서 장식 기술 폴리시를 진행하지 않는다.
- 플레이테스트 결과를 구두로만 넘기고 `qa/playtests/`·`design/changes.md`에 남기지 않는 것을 금지한다.

## 연계

- 성능 원인 분석: `yunreal-perf`. 노출·리뷰 팩: `yunreal-render-look`. 시야선·내비: `yunreal-world`. 장면 편집: `yunreal-scene`. 재미·브리프: `game-fun-mechanics`, `yunreal-game-brief`.
