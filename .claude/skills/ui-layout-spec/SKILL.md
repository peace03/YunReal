---
name: ui-layout-spec
stage: [plan, art, dev]
triggers: [ui, hud, 레이아웃, layout, 메뉴, menu, 인스펙터, inspector, imgui, rmlui, 타이포, typography, 포커스, focus, 그리드, grid, 간격, spacing]
summary: 6개 공식 디자인 시스템 기반 UI 레이아웃·간격·그리드·타이포·포커스 결정론적 규칙
references: [references/tokens-and-rules.md, references/systems.md, references/depth-composition-6.md, references/hud-over-3d.md, references/design-slop-audit.md]
description: Deterministic UI layout, spacing, grid, typography, and focus rules distilled from 6 official design systems (Apple HIG, Material Design 3, Fluent 2, IBM Carbon, Atlassian, Ant Design). Use whenever designing, building, or reviewing any UI (RmlUi, ImGui, HUD, menus, dashboards).
---

# ui-layout-spec — 결정론적 UI 레이아웃 규칙

여백·글꼴 크기·정렬을 눈대중으로 잡지 않는다. 표면 유형에 맞는 **주 1개 + 보조 1개** 시스템을 고른 뒤 `design/ui-spec.md`에 기록하고 그대로 집행한다. 토큰·타이포·정렬 상세는 [`references/tokens-and-rules.md`](references/tokens-and-rules.md), 6개 시스템 원문 사양은 [`references/systems.md`](references/systems.md)를 읽는다.

HUD와 메뉴의 블러·그림자·겹침은 [UI 깊이감 체크리스트](references/depth-composition-6.md)를 따른다.

3D 위 HUD와 세계 안 표시는 [`references/hud-over-3d.md`](references/hud-over-3d.md), AI 슬롭 감사 게이트는 [`references/design-slop-audit.md`](references/design-slop-audit.md)를 읽는다.

## 언제

- 게임 HUD·로비·메뉴(RmlUi/HTML/CSS), 인게임 툴·인스펙터(Dear ImGui), 데스크톱 앱, 웹 대시보드/리포트를 설계·구현·리뷰할 때.

## 표면별 시스템 매트릭스 (1행 선택)

| 표면 | 주 + 보조 시스템 | 기본 단위·그리드 | 핵심 우선순위 |
| :--- | :--- | :--- | :--- |
| **게임 HUD·로비·메뉴** *(RmlUi, uGUI)* | **Apple HIG** + **Fluent 2** | `4px` 기본(`8px` 리듬), `5%` 안전 여백, `12-col` | 명확한 시선 계층, `>=44–48px` 타깃, 패드/키보드 포커스 링, 다국어 +30% 확장 |
| **인게임 툴·인스펙터** *(Dear ImGui)* | **IBM Carbon** + **Fluent 2** | `2px` 미세/`4px` 기본, 고정 라벨 열 | 겹침 없는 고밀도, 패널 여백 `8–12px`, 상태·오류 배너 분리 |
| **데스크톱 앱** *(Windows/Tauri)* | **Fluent 2** + **Material 3** | `4px` 기본, 카드 `12–16px`, 3단계 브레이크포인트 | 페이지 여백 `24–32px`, 예측 가능한 키보드 탭 순서 |
| **웹 대시보드·리포트** *(HTML/CSS)* | **Ant Design** + **Atlassian** | `24-col`(`16/24px` 거터), `8px` 스케일 | 스캔 가능한 폼 정렬, `600/840/1200px` 반응형 재배치 |

## 절차

1. 위 표에서 표면에 맞는 1행을 고르고 `design/ui-spec.md`에 그리드·토큰·해상도 기준(`1280×720`, `1920×1080`, 울트라와이드)을 적는다.
2. `4px/8px` 스케일 토큰만 사용해 `item_gap <= container_padding < section_gap` 근접성 규칙을 지킨다.
3. 게임 HUD는 중앙 `40%` 뷰포트를 비우고, `5%` 안전 여백(`1080p` 기준 `96×54px`)과 고정폭 숫자(`tabular-nums`)를 적용한다.
4. 구현 후 아래 금지 게이트 6개를 해상도별로 검증한다.

## 금지 게이트 (하나라도 있으면 리뷰 실패)

1. 비스케일 임의 픽셀값(`5px`, `11px`, `15px`, `23px` 등) 사용.
2. `item_gap > container_padding`으로 시각 그룹이 깨짐.
3. `1280×720`, `1920×1080`, 울트라와이드에서 패널 겹침·배너 충돌·텍스트 잘림.
4. 다중 줄 설명·폼·키-값 행의 가운데 정렬.
5. 키보드·게임패드 탐색 화면에 가시적 포커스 링(`2px` 고대비 + `2px` 오프셋) 누락.
6. 저대비 텍스트(일반 `< 4.5:1`, 큰 글자/UI 테두리 `< 3:1`).

## 연계

- 브리프·재미: `yunreal-game-brief`, `game-fun-mechanics`. 다이제틱 UI·간접 통제: `yunreal-scene`, `yunreal-render-look`. 화면 캡처 검수: `yunreal-quality-loop`.
