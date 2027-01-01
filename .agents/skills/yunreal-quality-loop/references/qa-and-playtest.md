# 품질 게이트·리뷰·개선 루프 및 플레이테스트 상세

## 1. 컨택트 시트 리뷰 (1~2턴) 및 1:1 타일 크롭

- **컨택트 시트**: 캡처를 한 장씩 열지 말고 라벨(카메라·시각)이 붙은 3×2 또는 4×2 시트(최대 8프레임)로 본다.
  - 게이트: `quality_gate.py ... --sheet` → `<out>/sheet.jpg`, 장기 게이트: `tools/long_qa/run.py ... --sheet` → `<dir>/sheet.jpg`.
  - 기존 보고서: `python -P scripts/contact_sheet.py --report <gate.json 또는 review_report.json>`, 임의 이미지: `python -P scripts/contact_sheet.py a.png b.png --out sheet.jpg`.
  - 1턴: 시트에서 칸 라벨별로 결함(검은 화면·가림·누락·시점 오류)을 모두 적는다. 2턴: 의심 칸만 원본 해상도로 확인한다.
- **1:1 타일 크롭 (첫 최종 프레임부터)**: 축소 시트에서는 텍스처 누락·흐림·이음새·계단이 안 보인다.
  ```
  python -P scripts/contact_sheet.py frame.png --tile-crop --out crops.png
  python -P scripts/contact_sheet.py frame.png --tile-crop --region 900,400 --region 0,0,800,200
  ```
  (`--region X,Y[,W,H]` 좌상단 기준, 1:1 무축소; 방식 출처: Prithvi-Web/cinematic-city-blender, MIT).

## 2. 자동 개선 루프 보정 규칙 (`scripts/refine_loop.py`)

`python -P scripts/refine_loop.py --config <설정> [--defect <결함.json>] --out <dir> [--max-iter 3]` → `<out>/refine.json`.

| 실패 항목 | 보정 규칙 |
| :--- | :--- |
| `colliders` | 부모가 그 메시 하나만 원점에 두면 부모에, 아니면 메시 엔티티에 static RigidBody + box Collider(반크기 = 월드 크기/2; 기본 도형 콜라이더는 스케일 무시) |
| `sightline` | `first_blocker`의 루트를 시선에 수직으로 (가림체 반폭 + 대상 반폭 + 여유)만큼 밀어냄. `immovable_tags`(greybox·structure)는 제외 |
| `budget` | 선택 패스 묶음(DDGI `rtl_ddgi*`, ReSTIR `rtl_restir*`, 볼류메트릭 안개, DoF, 모션 블러, 접촉 그림자) 중 가장 비싼 것을 절반 또는 끄기로 낮춤 |
| `exposure` | `exposure_ev`를 log2(목표 평균 / 측정 평균)만큼 조정(±2 EV 한도) |

- 정지·안전: 최대 3회, 통과 시 정지, 2회 연속 개선 없으면 정지. 매 단계 전 `scene.checkpoint`, 타 항목 하락 또는 총점 0.5점 초과 하락 시 `scene.rollback` 후 강한 규칙(끄기) 적용. 종료 후 **새 플레이어 세션**에서 재검증.
- 결함 시드: `docs/experiments/phase_e5/defects/*.json`. 채택 연산 반영은 `accepted_fixes`를 `scene.patch` → `scene.save` 후 diff 리뷰.
- 함정: 경합 없는 GPU 기준으로 예산 설정. DDGI 광선 수 변경 시 수렴 중 GPU ms가 일시 상승할 수 있어 루프가 롤백+끄기로 처리. 예술적 판단은 `yunreal-render-look` 리뷰 팩으로 넘김.

## 3. 리스크 우선 그레이박스·기반/장식 분리·플레이테스트 5질문 (《The Art of Game Design》 원리 반영)

- **리스크 우선 그레이박스 루프**: 가장 실패 위험이 큰 가설(핵심 조작 재미, AI 추격, 물리 퍼즐, 프레임 예산)을 그레이박스로 먼저 검증하고 통과한 뒤 다음 단계로 간다.
- **기반 기술 vs 장식 기술 분리**:
  - 기반 기술: 조작 반응, 충돌·시야선, 60 Hz 시뮬, 15 ms 기본 프레임, 저장/로드 안정성.
  - 장식 기술: 고해상도 텍스처, 볼류메트릭, 의복/머리카락 디테일, 후처리 연출.
  - 기반 기술이 게이트를 통과하기 전에는 장식 기술에 시간을 쓰지 않는다.
- **플레이테스트 5질문 (`qa/playtests/YYYYMMDD_<주제>.md`)**:
  1. **Why**: 이번 테스트로 검증할 가설 1~2개는 무엇인가?
  2. **Who**: 누가(개발자·내부·첫 플레이어) 테스트했는가?
  3. **Where**: 어느 장면·빌드·구간에서 진행했는가?
  4. **What**: 무엇을 관찰·측정했는가(막힌 지점, 소요 시간, 감정 반응, 실패 횟수)?
  5. **How**: 테스트 중 개입하지 않고 어떻게 기록했는가(캡처·로그·직후 인터뷰)?
- **역반영**: 플레이테스트에서 나온 수정 결정은 반드시 `design/changes.md`(날짜·원인·변경·영향 파일)에 기록하고 `design/brief.md` 또는 `design/tuning/fun_tuning.json`에 반영한다.
