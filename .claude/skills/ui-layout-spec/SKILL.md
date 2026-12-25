---
name: ui-layout-spec
description: >-
  Deterministic UI layout, spacing, grid, typography, and focus rules distilled
  from 6 official design systems (Apple HIG, Material Design 3, Microsoft
  Fluent 2, IBM Carbon, Atlassian, Ant Design). Use whenever designing,
  building, or reviewing any UI — Unity uGUI/UI Toolkit (Elemental-Legion),
  RmlUi/HTML/CSS (YunReal), Dear ImGui overlays/inspectors, desktop apps, or
  web dashboards/reports.
---

# UI Layout Spec (6-System Distilled)

Never eyeball margins, font sizes, or alignment. Pick **one primary + one secondary** system from the table below for the surface you are building, then enforce its exact spacing, grid, target-size, and contrast rules. Read `references/systems.md` only when you need detailed specs from a specific system.

## 1. Surface-to-System Matrix (Pick One Row)

| Surface | Primary + Secondary | Core Unit & Grid | Key Priorities |
|---|---|---|---|
| **Game HUD / Lobby / Deck / Menu** *(Unity uGUI/UI Toolkit, RmlUi)* | **Apple HIG** + **Fluent 2** | `4px` base (`8px` rhythm), `5%` screen safe area (TV/16:9), `12-col` overlay grid | Clear focal hierarchy, `>= 44–48px` hit targets, unambiguous focus ring for mouse/touch/gamepad, zero text clipping across locales |
| **In-Game Tool / Inspector / Overlay** *(Dear ImGui, Editor panels)* | **IBM Carbon** + **Fluent 2** | `2px` micro / `4px` base (`8px` section), fixed label-column alignment | High information density without overlap, explicit panel margins (`8–12px`), clear section dividers, non-overlapping status/error banners |
| **Desktop App** *(Windows / Tauri / Electron)* | **Fluent 2** + **Material 3** | `4px` base, `12–16px` card padding, `Compact / Medium / Expanded` window breakpoints | Native desktop feel, `24–32px` page padding, predictable keyboard tab order |
| **Web Dashboard / Settings / Report** *(HTML/CSS/React)* | **Ant Design** + **Atlassian** | `24-col` responsive grid (`16px` or `24px` gutter), `8px` spacing scale | Scannable form alignment, consistent card/table rhythm, responsive reflow at `600 / 840 / 1200px` |

## 2. Universal Spacing & Rhythm Tokens (4px / 8px Base)

Use only tokens from this scale — no arbitrary `7px`, `13px`, `19px`, or `22px`:

| Token | Value | Use |
|---|---|---|
| `space-050` | `2px` | Micro hairline/badge offset *(Carbon dense tools only)* |
| `space-100` | `4px` | Icon-to-label gap (tight), inline chip padding |
| `space-200` | `8px` | Icon-to-label gap (standard), related control gap, ImGui item spacing |
| `space-300` | `12px` | Compact card/panel inner padding, form row gap |
| `space-400` | `16px` | Standard card padding, grid gutter, unrelated control group gap |
| `space-600` | `24px` | Section separation, modal/dialog padding, wide gutter |
| `space-800` | `32px` | Major page/panel margin, screen-edge inset (desktop) |
| `space-1200` | `48px` | Hero / top-level screen breathing room |

**Proximity rule (Atlassian / HIG):** Inner padding of a container must be **greater than or equal to** the gap between sibling elements inside it, and **smaller than** the gap separating distinct sections (`item_gap <= container_padding < section_gap`).

## 3. Sizing, Typography & Alignment Rules

- **Minimum interactive target:**
  - Touch / Mobile / Gamepad primary button: **`48×48px`** (Apple HIG `44pt` / M3 `48dp`), minimum `8px` gap between adjacent targets.
  - Desktop mouse / dense tool control: **`32px`** height standard (`24–28px` compact ImGui/Carbon only).
- **Typography hierarchy (max 3–4 active levels per screen):**
  - Body: `14–16px` (desktop/web), `18–22px` at 1080p (game HUD/menu); line-height `1.35–1.5`.
  - Caption / Meta: `12–13px` (never `< 11px`).
  - Section title: `18–20px` bold; Screen/Modal title: `24–32px` bold.
  - Line length: `45–75` characters max for readable text blocks (avoid full-width paragraphs).
- **Alignment & Grid:**
  - Left-align text, labels, and lists; right-align numeric table columns (use tabular numerals for HP, gold, damage, timers, FPS).
  - Never mix random column widths — snap panels and cards to a `12-col` (game/desktop) or `24-col` (dashboard/settings) grid.
- **Game UI specifics (Unity uGUI / RmlUi):**
  - Anchor HUD clusters to screen corners/edges with **`5%` safe-area margin** (`96px` horiz / `54px` vert at 1080p) and `Scale With Screen Size` (reference `1920×1080`, `match = 0.5`).
  - Keep center `40%` viewport unobstructed during gameplay.
  - Design for **+30% text expansion** (Korean/German/English localization) so labels never clip or wrap onto sibling widgets.

## 4. Hard Anti-Patterns (Fail Review If Present)

1. Arbitrary non-scale pixel values (`5px`, `11px`, `15px`, `23px`).
2. `item_gap > container_padding` (broken visual grouping).
3. Overlapping panels, status banners, or clipped text at `1280×720`, `1920×1080`, or ultrawide.
4. Center-aligning multi-line descriptions, forms, or key-value rows.
5. Missing visible focus/selected state (`2px` high-contrast ring + `2px` offset) on keyboard/gamepad-navigable screens.
6. Low-contrast text (`< 4.5:1` normal text, `< 3:1` large text / UI borders).

## 5. References

For full per-system specs (breakpoints, exact token tables, and official doc URLs), read `references/systems.md`.
