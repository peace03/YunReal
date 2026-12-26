---
name: yunreal-render-look
description: YunReal 렌더 결과를 보고 다듬는다 — AOV 캡처, 골든 이미지 비교(FLIP), 리뷰 팩, 룩 프리셋, 카메라 구도 QA·디렉터·렌즈(초점거리·조리개·포커스 풀), 셰이더 재컴파일, 재질 쓰기. Use for captures, screenshots, look / exposure / lighting tuning, camera framing and golden-image comparison.
---

# yunreal-render-look — 캡처·룩·카메라

## 언제

화면이 어떻게 보이는지 확인하거나(캡처), 톤·노출·조명 분위기를 맞추거나, 카메라 구도를 점검하거나, 변경 전후가 픽셀 단위로 같은지 확인할 때.

## 절차

1. 캡처: `render.capture_aov {"width":1920,"height":1080,"aovs":["lit"],"frames":48,"output_dir":...,"camera_entity":...}`. AOV는 `lit`·`albedo`·`normal`·`depth` 등. 캡처는 git 제외 폴더(`out/`)에 두고 보고에는 **절대 경로**를 적는다.
2. 비교: `render.compare_golden`(NVIDIA FLIP) 또는 E4 `bit_identity.py` 방식의 픽셀 차(0픽셀 = 비트 동일).
3. 리뷰: `render.capture_review_pack`(여러 시점 + 보고서 JSON). 그다음 `python -P scripts/contact_sheet.py --report <output_dir>/review_report.json`으로 시트 한 장을 만들어 1~2턴에 봅니다(절차는 `yunreal-quality-loop`의 "컨택트 시트로 리뷰").
4. 룩: `look.list_presets` → `scene.apply_look_preset`. 세부 값은 `PostProcessVolume`(노출 `exposure_ev`, 블룸, 안개, GTAO, 톤매핑)을 `scene.patch`로.
   형상 비교: `render.capture_aov {"aovs":["clay","wireframe","lit"]}` → `yunreal_cli compare-html clay.png lit.png --out page.html`(오프라인 슬라이더 페이지).
   그림체: `render.get_style_preset`(목록) → `render.set_style_preset {"preset":"cel_shading"}`, 쿼터뷰: `camera.set_projection {"mode":"isometric","target":...}`. 둘 다 `scene.save`로 장면에 남는다.
5. 구도: `camera.frame_qa`(`output_mode:"gate"`이면 1.8 KB 안의 pass/fail + 제안 패치), `camera.director`·`camera.status`·`camera.telemetry`. 렌즈는 `camera.optics {"focal_mm":85,"f_stop":1.8,"focus_entity":"Hero"}`(풀프레임, 응답에 화각·선명한 범위), 들고 찍은 질감·기울임은 `camera.rig {"move":"handheld","dutch_deg":4}`. 구도 문법(180도·3분할·헤드룸·리드룸·J/L컷)은 `yunreal-scene`의 "카메라 연출".
6. 셰이더: `shader.recompile`(Slang). 재질 파일: `material.write`.

## 주의

- 노트북 GPU는 클럭 상승 때문에 첫 수백 프레임이 느리다. 비교 캡처는 `frames` ≥ 48, 성능은 `yunreal-perf`.
- 다른 워커가 GPU를 쓰면 시간 측정은 흔들리지만 캡처 픽셀은 결정적이어야 한다. 같은 실행 두 번이 0픽셀이 아니면 비결정성 버그다.
- 노출 지표(검정·흰색 포화 비율)는 `scripts/quality_gate.py`가 캡처에서 잰다(→ `yunreal-quality-loop`).

## 연계

- 결함 자동 판정: `yunreal-quality-loop`. 장면 편집: `yunreal-scene`. 재질 텍스처 생성: `yunreal-vfx-material`.
