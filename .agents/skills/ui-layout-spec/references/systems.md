# Official Design System Layout References

Consult only the 1–2 systems selected from the Surface-to-System Matrix in `SKILL.md`.

---

## 1. Apple Human Interface Guidelines (HIG)
- **URL:** `https://developer.apple.com/design/human-interface-guidelines/layout`
- **Core principles:** Visual hierarchy through whitespace, grouping by proximity, respecting Safe Areas, never crowding edges.
- **Key numbers:**
  - Minimum hit target: `44×44pt` (iOS/touch), `28–32pt` (desktop mouse).
  - Standard margins: `16–20pt` (compact), `24–32pt` (regular/desktop), `5%` TV/game safe zone.
  - Group separation: clearly larger whitespace between groups than within groups; avoid unnecessary divider lines when spacing already groups items.
- **Best for:** Game menus, HUD visual hierarchy, modals, clean consumer apps.

## 2. Google Material Design 3 (M3)
- **URL:** `https://m3.material.io/foundations/layout/overview`
- **Core principles:** `4dp` micro / `8dp` primary grid, canonical adaptive panes across window size classes.
- **Window size classes & margins:**
  - **Compact (`< 600dp`):** 4 columns, `16dp` margin, single pane, bottom nav.
  - **Medium (`600–839dp`):** 8 columns, `24dp` margin, nav rail.
  - **Expanded (`840–1199dp`):** 12 columns, `24dp` margin, supporting pane / 2-pane split.
  - **Large / Extra-Large (`>= 1200dp`):** 12 columns, `24dp` margin, max readable pane width capped so content never stretches edge-to-edge.
- **Touch targets:** `48×48dp` minimum with `>= 8dp` spacing.
- **Best for:** Responsive desktop/mobile layouts, multi-resolution game UI scaling.

## 3. Microsoft Fluent 2
- **URL:** `https://fluent2.microsoft.design/layout`
- **Core principles:** `4px` base spacing ramp, predictable Windows desktop ergonomics, strong keyboard focus visuals.
- **Spacing ramp:** `0, 2, 4, 6, 8, 10, 12, 16, 20, 24, 32, 40, 48px` (prefer `4 / 8 / 12 / 16 / 24 / 32px` for consistency).
- **Controls & Focus:**
  - Standard button height `32px` (desktop), `40px` (large/touch); horizontal padding `12–16px`; icon-text gap `6–8px`.
  - Focus indicator: `2px` outer stroke with `1–2px` inner contrast stroke so focus is visible on both light and dark backgrounds.
- **Best for:** Windows desktop apps (`malca`), game settings/lobby panels, RmlUi CSS `var()` tokens.

## 4. IBM Carbon Design System
- **URL:** `https://carbondesignsystem.com/elements/spacing/overview/`
- **Core principles:** Ultra-precise `2px` mini-unit (`01`=`2px`, `02`=`4px`, `03`=`8px`, `04`=`12px`, `05`=`16px`, `06`=`24px`, `07`=`32px`, `08`=`40px`, `09`=`48px`), built for complex high-density engineering UIs.
- **Grid:** `16-column` grid (`0px` condensed, `16px` narrow, `32px` wide gutter).
- **Density rules:** Keep dense toolbars/inspectors aligned on strict baselines; separate label column and value column cleanly; reserve `2px` only for micro-badges and tight hairline gaps.
- **Best for:** Dear ImGui overlays, subsystem inspectors, debuggers, telemetry dashboards.

## 5. Atlassian Design System
- **URL:** `https://atlassian.design/foundations/spacing/`
- **Core principles:** Semantic spacing tokens (`space.050`=`4px`, `space.100`=`8px`, `space.150`=`12px`, `space.200`=`16px`, `space.300`=`24px`, `space.400`=`32px`) enforced uniformly across large multi-screen apps.
- **Form & Card rules:**
  - Label-to-input gap: `4px` (`space.050`).
  - Field-to-field gap: `16px` (`space.200`).
  - Section-to-section gap: `24–32px` (`space.300`–`space.400`).
  - Primary action button aligned consistently (right-aligned in dialogs, left-aligned in page forms).
- **Best for:** Settings screens, multi-panel lobby/inventory forms, consistent large apps.

## 6. Ant Design
- **URL:** `https://ant.design/docs/spec/layout`
- **Core principles:** `24-column` responsive grid (`xs <576`, `sm >=576`, `md >=768`, `lg >=992`, `xl >=1200`, `xxl >=1600`), `8px` base unit (`8 / 16 / 24 / 32px`).
- **Gutter rule:** Fixed `16px` or `24px` gutters (`8n` rule) while column widths flex.
- **Best for:** Admin panels, data tables, stat/unit comparison screens, HTML reports.
