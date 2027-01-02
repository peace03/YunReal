---
name: yunreal-render-look
stage: [art]
triggers: [렌더, render, 캡처, capture, 스크린샷, screenshot, 룩, look, 톤, 노출, exposure, 조명, light, 그림자, shadow, 카메라, camera, 구도, framing, 렌즈, lens, 골든, golden, 셰이더, shader, 리뷰 팩]
summary: AOV 캡처·골든 비교·리뷰 팩·룩 프리셋·조명/시선 초점·카메라 구도 QA·셰이더
references: [references/indirect-control-and-focus.md, references/depth-composition-6.md, references/lighting-fog-moods.md, references/cinematic-look-presets.md]
description: YunReal 렌더 결과를 보고 다듬는다 — AOV 캡처, 골든 이미지 비교(FLIP), 리뷰 팩, 룩 프리셋, 카메라 구도 QA·렌즈, 조명 간접 통제와 60fps 초점 집중, 셰이더 재컴파일. Use for captures, screenshots, look / exposure / lighting tuning, camera framing and golden-image comparison.
---

# yunreal-render-look — 캡처·룩·카메라

조명·색 간접 통제와 60fps 시선 초점 배분 규칙 상세는 [`references/indirect-control-and-focus.md`](references/indirect-control-and-focus.md)를 읽는다.

장면의 시차·흐림·그림자·원근·겹침을 점검할 때는 [깊이감 6대 어휘 체크리스트](references/depth-composition-6.md)를 사용한다.
태양 고도·색온도·안개 가시거리·야간/무드 기준값은 [`references/lighting-fog-moods.md`](references/lighting-fog-moods.md)를 참고한다.
실사·시네마틱 룩 프리셋 17종(검증 4·미검증 13)과 조회 도구(`tools/look_presets/look_query.py`)는 [`references/cinematic-look-presets.md`](references/cinematic-look-presets.md)를 본다.

## 언제

- 렌더 결과를 캡처·비교하거나, `art/look-dev.md` 기준으로 톤·노출·조명·그림체를 다듬거나, 카메라 구도를 점검할 때.

## 절차

1. **캡처**: `render.capture_aov {"width":1920,"height":1080,"aovs":["lit"],"frames":48,"output_dir":...,"camera_entity":...}`(`lit`·`albedo`·`normal`·`depth`·`clay`·`wireframe`). 출력은 git 제외 폴더(`out/`)에 두고 보고에 **절대 경로**를 적는다.
2. **비교·리뷰**: `render.compare_golden`(FLIP) 또는 0픽셀 비트 동일 대조. 다각도 리뷰는 `render.capture_review_pack` → `python -P scripts/contact_sheet.py --report <dir>/review_report.json`. 형상 슬라이더는 `yunreal_cli compare-html clay.png lit.png --out page.html`.
3. **룩·그림체**: `look.list_presets` → `scene.apply_look_preset`, 세부 값은 `PostProcessVolume`을 `scene.patch`로 조정. 그림체는 `render.get_style_preset` → `render.set_style_preset`, 쿼터뷰는 `camera.set_projection` 후 `scene.save`.
4. **간접 통제·초점 집중(《The Art of Game Design》 원리 반영)**:
   - 화살표 UI 대신 **명암·색온도·빛줄기**로 목표와 동선을 유도한다.
   - **시선 초점**(핵심 목표·인물)에 조명·그림자·디테일을 집중하고 비초점 영역 비용을 줄여 60fps(15 ms) 균형을 지킨다.
5. **구도·렌즈·셰이더**: `camera.frame_qa`(`output_mode:"gate"`), `camera.director`·`camera.status`·`camera.telemetry`, `camera.optics`·`camera.rig`. 셰이더는 `shader.recompile`, 재질은 `material.write`(`art/materials/`).

## 금지 게이트

- 비교 캡처를 `frames < 48`로 찍거나, 동일 실행 비결정성(0픽셀 불일치)을 무시하지 않는다.
- 비초점 배경에 고비용 그림자·볼류메트릭을 낭비해 15 ms 예산을 넘기지 않는다.

## 연계

- 결함 판정·노출 게이트: `yunreal-quality-loop`. 장면·카메라 연출 문법: `yunreal-scene`. 재질 텍스처 베이크: `yunreal-vfx-material`. 성능: `yunreal-perf`.
