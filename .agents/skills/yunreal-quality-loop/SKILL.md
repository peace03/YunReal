---
name: yunreal-quality-loop
description: YunReal 장면 품질 게이트와 자동 개선 루프 — 캡처·프로파일·시야선·콜라이더·노출·검증 오류를 0~100 점수 하나로 판정(scripts/quality_gate.py)하고, 실패 항목별 보정 규칙을 scene.patch로 적용해 다시 재는 루프(scripts/refine_loop.py). Use when a scene must be scored, gated, or automatically fixed (quality gate, refine loop, defects, sightline, missing collider, budget overrun).
---

# yunreal-quality-loop — 품질 게이트와 개선 루프

## 언제

"이 장면 품질을 판정해 줘", "자동으로 고쳐", 생성한 장면을 사람 리뷰 전에 거르기, 결함(콜라이더 누락·시야 가림·예산 초과·노출 붕괴)을 찾고 고치기.

## 게이트(판정만)

1. 장면별 설정을 만든다: `scripts/quality_gates/<scene>.json` — `scene`, `camera`, `budget{gpu_ms,p50_ms}`(경합 없는 기준 GPU ms × 약 1.5), `sightlines[]`(`level.sightline` 쌍: `from`·`target`·`look_at`·`min_visible`), `colliders{min_extent_m,min_thickness_m,exempt_tags,bounds}`, `captures[]`(카메라 엔티티), `exposure{max_black_frac,max_white_frac,target_mean_luma}`, `refine{immovable_tags,margin_m}`. 예: `scripts/quality_gates/upsilon_core.json`.
2. 릴리스 플레이어로 실행: `. .\scripts\vulkan_env.ps1; python -P scripts/quality_gate.py --config scripts/quality_gates/upsilon_core.json --out build/quality_gate`. 종료 코드 0 통과 / 1 실패 / 2 실행 불가, 결과는 `<out>/gate.json`.
3. 점수 = 가중 평균 × 100: budget 30, sightline 25, colliders 20, exposure 15, validation 10. 각 항목은 `pass`와 0~1 부분 점수, 실패 목록(`code`·`target`·`value`·`limit`, 시야선은 `first_blocker`)을 낸다.
4. 측정은 엔진 MCP 도구만 쓴다: `render.profile_frame`(긴 측정 1회 + 단일 프레임 7회 중앙값 GPU ms·패스별 ms), `level.sightline`, `scene.inspect`, `render.capture_aov`(lit). 판정 로직 점검은 `--self-test`.

## 컨택트 시트로 리뷰 (1~2턴)

캡처를 한 장씩 열지 말고, 라벨(카메라·시각)이 붙은 시트 한 장(3×2 또는 4×2, 최대 8프레임)을 읽습니다.

- 게이트에 `--sheet`를 붙입니다: `quality_gate.py ... --sheet` → `<out>/sheet.jpg`, `tools/long_qa/run.py ... --sheet` → `<실행 폴더>/sheet.jpg`(첫 시각과 마지막 시각).
- 이미 있는 결과: `python -P scripts/contact_sheet.py --report <gate.json 또는 review_report.json>`, 임의 이미지는 `python -P scripts/contact_sheet.py a.png b.png --out sheet.jpg`.
- 1턴: 시트를 읽고 칸 라벨을 들어 결함(검은 화면·가림·빠진 물체·시점 어긋남)을 전부 적습니다. 2턴: 의심되는 칸만 원본 해상도 캡처를 열어 확인합니다. 시트는 축소본이라 작은 결함(깜빡임·계단·얇은 틈)이 없다는 근거가 되지 않습니다.

## 1:1 타일 크롭 — 첫 프레임부터 검수

시트는 축소본이라 텍스처 누락·흐린 텍스처·이음새·계단 현상이 안 보입니다. **첫 최종 프레임이 나오면 바로** 원본 픽셀로 자른 시트를 읽습니다. 배치를 다 끝낸 뒤에 찾으면 고칠 것이 늘어납니다.

```
python -P scripts/contact_sheet.py frame.png --tile-crop --out crops.png          # 중앙 + 사분면 중심(각 640x360)
python -P scripts/contact_sheet.py frame.png --tile-crop --region 900,400 --region 0,0,800,200
```

- `--region X,Y[,W,H]`는 좌상단 좌표이며 여러 번 줄 수 있습니다. 축소하지 않습니다(1:1 크롭 방식 출처: Prithvi-Web/cinematic-city-blender, MIT).
- 순서: 전체 시트로 구도·누락 확인 → 타일 크롭으로 세부 확인 → 의심되는 좌표를 `--region`으로 다시 자릅니다.

## 개선 루프

`python -P scripts/refine_loop.py --config <설정> [--defect <결함.json>] --out <dir> [--max-iter 3]` → `<out>/refine.json`(반복별 점수·적용 연산·되돌림·최종 재검증).

| 실패 항목 | 보정 규칙 |
| :--- | :--- |
| colliders | 부모가 그 메시 하나만 원점에 두면 부모에, 아니면 메시 엔티티에 static RigidBody + box Collider(반크기 = 월드 크기/2; 기본 도형 콜라이더는 스케일을 무시) |
| sightline | `first_blocker`의 루트를 시선에 수직으로 (가림체 반폭 + 대상 반폭 + 여유)만큼 밀어냄. `immovable_tags`(greybox·structure)는 건드리지 않음 |
| budget | 선택 패스 묶음(DDGI `rtl_ddgi*`, ReSTIR `rtl_restir*`, 볼류메트릭 안개, DoF, 모션 블러, 접촉 그림자) 중 가장 비싼 것을 한 단계 낮춤: 절반 노브로 초과분을 덮을 것 같으면 절반, 아니면 끄기 |
| exposure | `exposure_ev`를 log2(목표 평균 / 측정 평균)만큼(±2 EV 한도) |

정지·안전 규칙: 최대 3회, 통과하면 정지, 2회 연속 점수 개선이 없으면 정지. 매 단계 전 `scene.checkpoint`, 다른 항목을 떨어뜨리거나 총점을 0.5점 넘게 떨어뜨린 단계는 `scene.rollback`하고 그 항목 규칙을 강한 쪽(끄기)으로 올린다. 끝나면 결함 + 채택 연산을 **새 플레이어 세션**에서 다시 판정한다.

결함 시드는 엔티티 주소 연산(`{"op","entity","path","value"}`, 새 엔티티는 `/entities/-` 추가)으로 쓴다: `docs/experiments/phase_e5/defects/*.json`. 라이브 월드 패치는 인덱스 경로(`/entities/<i>/...`)라서 스크립트가 `scene.inspect` 순서로 바꾼다.

## 함정

- 예산은 **경합 없는 GPU**에서 잰 기준으로 정한다. 다른 워커의 컴파일·시험이 돌면 p50이 수 ms 튄다 → 판정은 GPU 중앙값으로, p50은 15 ms 가드레일만 본다.
- DDGI 광선 수를 바꾸면 프로브가 다시 수렴하는 동안 GPU ms가 오히려 오를 수 있다(E5 LOG). 루프가 되돌림 + 끄기로 처리한다.
- 규칙은 결정적이고 보수적이다. 예술적 판단(색·구도 미감)은 `yunreal-render-look`의 리뷰 팩과 사람 승인으로 넘긴다.
- 자동 보정 결과를 장면 파일에 반영하려면 `refine.json`의 `accepted_fixes`를 `scene.patch` 후 `scene.save`로 저장하고 diff를 리뷰한다.

## 연계

- 원인 분석만: `yunreal-perf`(예산), `yunreal-render-look`(노출·구도), `yunreal-world`(`level.sightline`·내비). 장면 편집 일반: `yunreal-scene`.
