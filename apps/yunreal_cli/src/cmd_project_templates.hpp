#pragma once

// File templates of `yunreal_cli project new` / `project sync`. @NAME@ = project name,
// @ENGINE@ = engine root with forward slashes.

#include <string_view>

namespace yr::cli::templates {

constexpr std::string_view kSceneJson = R"JSON({
  "version": "1.0",
  "settings": {
    "fixed_dt": 0.016666667,
    "seed": 42,
    "render_graph": "shaders/rdg/default_pbr.yun.rdg.json",
    "gravity": [0.0, -9.81, 0.0]
  },
  "entities": [
    {
      "id": "main_camera",
      "name": "MainCamera",
      "tags": ["camera", "listener"],
      "components": {
        "Transform": {
          "position": [0.0, 4.0, 9.0],
          "rotation_euler_deg": [-20.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "Camera": {
          "fov_deg": 52.0,
          "near_plane": 0.1,
          "far_plane": 250.0,
          "primary": true
        },
        "AudioListener": {
          "active": true,
          "master_volume": 1.0
        }
      }
    },
    {
      "id": "sun_main",
      "name": "SunLight",
      "tags": ["lighting", "sun"],
      "components": {
        "Transform": {
          "position": [0.0, 14.0, 0.0],
          "rotation_euler_deg": [-48.0, 32.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "DirectionalLight": {
          "color": [1.0, 0.96, 0.9],
          "intensity_lux": 95000.0,
          "cast_shadows": true
        }
      }
    },
    {
      "id": "sky_env",
      "name": "SkyEnvironment",
      "tags": ["environment", "postfx"],
      "components": {
        "SkyAtmosphere": {
          "sun_intensity": 22.0,
          "rayleigh_scattering": [0.0000058, 0.0000135, 0.0000331],
          "mie_scattering": 0.000003996,
          "mie_anisotropy": 0.8,
          "planet_radius_km": 6360.0,
          "atmosphere_height_km": 60.0,
          "ozone_density": 1.0
        },
        "PostProcessVolume": {
          "bloom_enabled": true,
          "bloom_intensity": 0.12,
          "bloom_threshold": 1.0,
          "taa_enabled": true,
          "exposure_ev": 0.0,
          "volumetric_fog_enabled": false,
          "fog_density": 0.014,
          "fog_anisotropy": 0.62,
          "gtao_radius": 1.2,
          "gtao_intensity": 1.0
        }
      }
    },
    {
      "id": "ground",
      "name": "Ground",
      "tags": ["static", "ground"],
      "components": {
        "Transform": {
          "position": [0.0, -0.2, 0.0],
          "rotation_euler_deg": [0.0, 0.0, 0.0],
          "scale": [20.0, 0.4, 20.0]
        },
        "MeshRenderer": {
          "mesh": "procedural://cube",
          "material": "../art/materials/ground.yun.mat.json",
          "cast_shadows": false,
          "visible": true
        }
      }
    },
    {
      "id": "hero_box",
      "name": "HeroBox",
      "tags": ["hero"],
      "components": {
        "Transform": {
          "position": [0.0, 0.5, 0.0],
          "rotation_euler_deg": [0.0, 25.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "MeshRenderer": {
          "mesh": "procedural://cube",
          "material": "../art/materials/hero.yun.mat.json",
          "cast_shadows": true,
          "visible": true
        },
        "ScriptComponent": {
          "module_path": "scripts/main.ts",
          "props_json": "{\"speed\":4.0}",
          "enabled": true
        }
      }
    }
  ]
}
)JSON";

constexpr std::string_view kGroundMat = R"JSON({
  "version": "1.0",
  "shader": "pbr_forward",
  "alpha_mode": "opaque",
  "double_sided": false,
  "scalars": { "metallic": 0.05, "roughness": 0.8 },
  "vectors": { "base_color": [0.22, 0.25, 0.30, 1.0] }
}
)JSON";

constexpr std::string_view kHeroMat = R"JSON({
  "version": "1.0",
  "shader": "pbr_forward",
  "alpha_mode": "opaque",
  "double_sided": false,
  "scalars": { "metallic": 0.1, "roughness": 0.35 },
  "vectors": { "base_color": [0.9, 0.35, 0.15, 1.0] }
}
)JSON";

constexpr std::string_view kMainTs = R"TS(import type { ScriptContext } from "@yunreal/sdk";

export interface MainProps {
    speed?: number;
}

// WASD / arrow keys move hero_box on the XZ plane.
export function onUpdate(ctx: ScriptContext<MainProps>, dt: number, props: MainProps): void {
    const speed = typeof props?.speed === "number" ? props.speed : 4.0;
    let dx = 0;
    let dz = 0;
    if (ctx.isKeyDown("w") || ctx.isKeyDown("up")) dz -= 1;
    if (ctx.isKeyDown("s") || ctx.isKeyDown("down")) dz += 1;
    if (ctx.isKeyDown("a") || ctx.isKeyDown("left")) dx -= 1;
    if (ctx.isKeyDown("d") || ctx.isKeyDown("right")) dx += 1;
    if (dx === 0 && dz === 0) return;
    const t = ctx.getTransform();
    ctx.setTransform({
        ...t,
        position: [t.position[0] + dx * speed * dt, t.position[1], t.position[2] + dz * speed * dt],
    });
}
)TS";

constexpr std::string_view kTsconfig = R"JSON({
  "compilerOptions": {
    "target": "ES2023",
    "module": "ESNext",
    "moduleResolution": "bundler",
    "strict": true,
    "noEmit": true,
    "skipLibCheck": true,
    "baseUrl": ".",
    "paths": {
      "@yunreal/sdk": ["@ENGINE@/sdk/ts/yunreal.d.ts"]
    }
  },
  "include": ["scripts/**/*.ts"]
}
)JSON";

// Game flow: title, pause, settings and ending screens come from --frontend-ui.
constexpr std::string_view kPlayLuau = R"LUA(-- Game flow script of @NAME@. PlayGame.bat runs it with --play and --frontend-ui
-- (title, save slots, pause, settings, ending). Movement is in scripts/main.ts; texts are in
-- play.strings.json. Saving this file while the game runs reloads it.

local function define(yr)
    yr.define("movement", { -- the gameplay input context of the frontend
        { name = "finish", bindings = { "key:f", "pad:x" } },
    })
end

return {
    init = function(state, yr)
        define(yr)
        state.done = false
    end,
    restored = function(state, yr)
        define(yr)
    end,
    update = function(yr, batch, state, dt)
        yr.hud("help", "WASD / arrows: move    F: finish    Esc: pause", 24, 24, 22, 1.0, 1.0, 1.0)
        if not state.done and yr.pressed("finish") then
            state.done = true
            yr.call("game.ending", { id = "done" })
        end
    end,
}
)LUA";

constexpr std::string_view kPlayStrings = R"JSON({
  "fallback": "en",
  "locales": {
    "ko": {
      "game.title": "@NAME@",
      "game.subtitle": "",
      "hud.objective": "@NAME@",
      "ending.done.header": "끝",
      "ending.done.summary": "@NAME@"
    },
    "en": {
      "game.title": "@NAME@",
      "game.subtitle": "",
      "hud.objective": "@NAME@",
      "ending.done.header": "The End",
      "ending.done.summary": "@NAME@"
    }
  }
}
)JSON";

constexpr std::string_view kAgentsMd = R"MD(# @NAME@ — YunReal 외부 게임 프로젝트

이 폴더는 YunReal 엔진(`@ENGINE@`)과 분리된 게임 프로젝트입니다.
엔진 소스는 수정하지 말고 이 폴더의 씬·머티리얼·스크립트만 편집하십시오.

## 구성

- `yunreal.project.json` — 프로젝트 매니페스트 (엔진 경로, `default_scene`, `active_scene`, 해상도, RT-GI 기본값)
- `design/` — `brief.md`, `core-loop.md`, `world-story.md`, `ui-spec.md`, `changes.md`, `tuning/*.json`
- `art/` — `look-dev.md`, `assets/`(임포트한 애셋), `materials/*.yun.mat.json`
- `scenes/` — 씬 (`schemas/yun.scene.schema.json` 준수). 실행되는 씬은 `active_scene`(없으면 `default_scene`)
- `scripts/main.ts` — TypeScript 게임플레이 (`@yunreal/sdk`, WASD 이동)
- `scripts/play.luau`, `play.strings.json` — 게임 흐름(타이틀·일시정지·엔딩)과 화면 문구
- `qa/` — `gates/`(품질 게이트 설정·보고), `playtests/`(플레이 기록)
- `.claude/skills`, `.agents/skills` — 엔진 스킬 폴더로 가는 링크(junction), `.mcp.json` — 엔진·game-assets·opengame-gcd MCP 설정

## 작업 단계와 스킬 찾기

작업은 plan → art → dev → qa 순서입니다. 각 단계를 시작할 때 `@ENGINE@/skills/INDEX.json`을 읽고
`stage` 값이 지금 단계(`plan`|`art`|`dev`|`qa`)인 스킬만 골라 읽습니다. 색인이 없으면 `.claude/skills`의 설명으로 고릅니다.

| stage | 하는 일 | 주로 쓰는 곳 |
|---|---|---|
| plan | 브리프·핵심 루프·스토리·UI 기획 | `design/` |
| art | 룩, 애셋, 머티리얼 | `art/` |
| dev | 첫 슬라이스, 게임 스크립트 | `scenes/`, `scripts/` |
| qa | 품질 게이트, 플레이 테스트 | `qa/` |

## 첫 슬라이스 (brief_to_slice)

`design/brief.md`를 채운 뒤 **엔진 루트(@ENGINE@)에서** 실행합니다(릴리스 플레이어와 GPU 필요).

```powershell
. .\scripts\vulkan_env.ps1
python -P scripts/brief_to_slice.py --brief <이 폴더>/design/brief.md --out <이 폴더>/scenes/slice01
```

씬은 `--out`에, 수치는 `design/tuning/fun_tuning.json`, 게이트 설정·보고는 `qa/gates/slice01/`에 쓰고
매니페스트의 `active_scene`을 새 씬으로 바꿉니다. 그래서 `PlayGame.bat`이 바로 그 씬을 실행합니다.

## 진행 중 기획 수정 규칙

- **수치 변경**: `design/tuning/*.json`만 고칩니다.
- **규칙·레벨 변경**: 해당하는 `design/*.md` 파일 하나를 고치고 `design/changes.md`에 영향 범위를 한 줄 적은 뒤, 그 부분만 수정합니다.
- 전체를 다시 생성하지 않습니다.

## 실행

이 폴더의 `PlayGame.bat`, `OpenEditor.bat`, `PackageGame.bat`(결과: `dist/@NAME@/`)를 더블클릭합니다.
실행 옵션은 엔진의 `scripts/run.ps1`에만 있으므로 엔진을 갱신하면 이 프로젝트에도 반영됩니다.

```powershell
# 엔진 루트(@ENGINE@)에서
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -Launch play -Project <이 폴더>
yunreal_player --project <이 폴더> --headless --frames 5
```

엔진 폴더를 옮겼다면 새 엔진 폴더에서 한 번 실행합니다.

```powershell
.\yunreal.cmd sync-project --engine . --project <이 폴더>
```

## 주의: 링크를 먼저 끊고 삭제

`.claude/skills`와 `.agents/skills`는 엔진 폴더를 가리킵니다. 이 폴더를 재귀 삭제(`Remove-Item -Recurse`, `rm -rf`,
`git clean -x`)하기 전에 `cmd /c rmdir .claude\skills`와 `cmd /c rmdir .agents\skills`로 링크만 먼저 끊으십시오.

## MCP (AI 에이전트 연동)

이 폴더에서 AI 에이전트를 열면 `.mcp.json`의 `yunreal` 서버(엔진 `scripts/yunreal_mcp.bat`)가 연결됩니다.
엔진 스킬의 `scripts/...` 경로는 엔진 루트 기준입니다(`@ENGINE@/scripts/...`).

## 게임 재미 메커닉

새 게임 기획은 `yunreal-game-brief` 스킬로 `design/brief.md`를 쓴 뒤 아래 명령을 실행합니다(`game-fun-mechanics` 스킬).
장르별 핵심 메커닉 3~5개, 금지 체크리스트, 초기 수치 `fun_tuning.json`이 만들어집니다.

```powershell
python -P @ENGINE@/scripts/game_fun.py --brief <이 폴더>/design/brief.md --out <이 폴더>/design/tuning
```

## 스토리

시나리오·퀘스트·NPC 대사·분기·컷신은 `story-narrative-spec` 스킬을 따릅니다.
`design/world-story.md`에서 시작해 `design/STORY_RULES.md`·`design/CHARACTERS.md`를 두고, 비트 시트를 먼저 쓴 뒤 검수 게이트 4개를 통과시킵니다.

## 에셋 (game-assets MCP)

`.mcp.json`의 `game-assets` 서버(`uvx game-assets==0.65.0`, MIT)는 `uv`가 있어야 켜집니다. 없어도 `yunreal` 서버는 동작합니다.

- 흐름: game-assets 검색·다운로드 → YunReal Asset Conditioner(`asset.import` → `asset.condition`) → YunReal MCP 배치. 룩은 실사(realistic) 권장.
- 기본은 CC0만 씁니다. CC-BY는 소유자 승인 후 `credit=true`로 켜고 `game-assets.json`·`ASSET_CREDITS.md`를 커밋해 게임 크레딧에 표시합니다.
- Sketchfab·Objaverse·SimReady·ABO 에셋은 상표·저작권을 눈으로 확인하고, 의심되면 쓰지 않습니다.
- 작업이 끝나면 `~/.game-assets/cache`를 지웁니다.
- 자세한 규칙: `yunreal-asset-mesh` 스킬.

## 캐릭터 (opengame-gcd MCP)

- 환경·소품·텍스처: `game-assets` / 리깅된 NPC·적군·메카·프로토타입 캐릭터: `opengame-gcd` → Character Conditioner / 실사 주인공: GNM 파이프라인(엔진에 아직 없음).
- 현재 `character.condition`은 GCD GLB를 직접 받지 않습니다. `asset.import`·`anim.import`를 쓰고, 라이선스 값을 다른 SPDX로 꾸미지 않습니다.
- 받은 파일과 변환본은 `art/assets/opengame_gcd/`에만 둡니다. 게임 빌드에 넣어 배포·판매할 수 있지만, 파일 자체는 커밋·업로드·공유하지 않고 에셋 팩·템플릿·라이브러리에 넣지 않습니다(표기 의무 없음).
- 커밋 전 검사: `python -P @ENGINE@/scripts/check_opengame_gcd.py .`
)MD";

constexpr std::string_view kGitignore = "# build and package output\n"
                                        "dist/\n"
                                        "out/\n"
                                        "build/\n"
                                        "imgui.ini\n"
                                        "# OpenGame GCD characters: ship in the game, never redistribute the files\n"
                                        "opengame_gcd/\n"
                                        "# engine link and machine-local engine settings (yunreal sync-project)\n"
                                        ".claude/skills\n"
                                        ".agents/skills\n"
                                        ".mcp.json\n"
                                        "yunreal.local.json\n";

struct ProjectFile {
    const char* path;
    std::string_view text;
};

// Planning / art / QA starting points. brief.md keeps the headings brief_to_slice.py reads;
// fun_tuning.json stays "{}" until game_fun.py fills it.
constexpr ProjectFile kDocFiles[] = {
    {"design/brief.md", "# Game Brief: @NAME@\n\n## In your words\n\n## First minute\n\n## Core loop\n\n"
                        "## Goal & fail state\n\n## Fun mechanics\n\n## Forbidden checklist\n\n## Slice scope\n\n"
                        "## Avoid\n\n## Build hints\n"},
    {"design/core-loop.md", "# 핵심 루프\n"},
    {"design/world-story.md", "# 세계관·스토리\n"},
    {"design/ui-spec.md", "# UI 사양\n"},
    {"design/changes.md", "# 변경 기록\n\n<!-- 날짜 · 고친 파일 · 영향 범위 (한 줄) -->\n"},
    {"design/tuning/fun_tuning.json", "{}\n"},
    {"art/look-dev.md", "# 룩 개발 (@NAME@)\n\n"
                        "## 1. 룩 목표\n\n"
                        "- 시간대·날씨:\n"
                        "- 핵심 색감·명암 대비:\n"
                        "- 레퍼런스 메모:\n\n"
                        "## 2. 룩 프리셋 조회 및 적용\n\n"
                        "엔진 내장 8종 + 실사·시네마틱 팩 17종(검증 4·미검증 13)을 조회한 뒤 `look.list_presets` → `scene.apply_look_preset`으로 적용합니다.\n\n"
                        "```powershell\n"
                        "python -P @ENGINE@/tools/look_presets/look_query.py find 계곡 황금빛\n"
                        "python -P @ENGINE@/tools/look_presets/look_query.py show golden_valley_haze\n"
                        "```\n\n"
                        "- 기본 팩 경로: `@ENGINE@/tools/look_presets/cinematic_looks.pack.json` (`look_pack_path`는 씬 폴더 기준 상대 경로로 지정)\n"
                        "- 대표 출발 프리셋:\n"
                        "  - 내장: `studio_pbr`, `cinematic_agx`, `daylight_exterior`, `cine_golden_hour`, `cine_storm`\n"
                        "  - 렌더 검증: `hard_sunlight_day`(양호), `golden_valley_haze`(우수), `bleach_bypass`(우수), `monochrome_pushed_35mm`(조건부 양호)\n"
                        "  - 자연광·대기(미검증): `dappled_canopy_day`, `glacial_backlight`, `natural_documentary`, `aerial_haze_tele`, `thunderhead_dusk`, `towering_cumulus_day`\n"
                        "  - 실내·특수(미검증): `noir_chiaroscuro`, `single_practical_warm`, `dark_rim_studio`, `nordic_window_day`, `underwater_teal`, `macro_shallow_studio`, `high_key_overcast`\n\n"
                        "## 3. 세부 조정 및 검수 체크리스트\n\n"
                        "- [ ] `render.capture_aov` (`frames >= 48`)로 `lit`·`albedo`·`normal` 캡처 후 노출·암부 클리핑 확인\n"
                        "- [ ] `PostProcessVolume` (`exposure_ev`, `fog_density`, `tonemap_contrast`, `tonemap_saturation`, `white_balance`) 미세 보정\n"
                        "- [ ] 선택한 프리셋의 `미지원` 항목(예: 고보 투영, 스트립 에어리어 라이트 등)을 씬 지오메트리·광원으로 대체했는지 확인\n"
                        "- [ ] 비초점 영역 볼류메트릭·그림자 비용을 줄여 60fps(15 ms) 예산 준수\n"},
    {"art/assets/.gitkeep", ""},
    {"qa/gates/.gitkeep", ""},
    {"qa/playtests/.gitkeep", ""},
};

/// Marker line of the generated .bat files; `project sync` rewrites only files it generated.
constexpr std::string_view kBatMarker = "rem yunreal-thin-wrapper";

// The .bat files hold no paths and only ASCII: cmd reads them in the OEM code page. The engine root
// comes from yunreal.project.json and every launch option from the engine's scripts/run.ps1.
// @ACTION@ = play | editor | package.
constexpr std::string_view kWrapperBat =
    "@echo off\r\n"
    "rem yunreal-thin-wrapper\r\n"
    "setlocal\r\n"
    "set \"YR_PROJECT=%~dp0.\"\r\n"
    "powershell -NoProfile -ExecutionPolicy Bypass -Command \"$ErrorActionPreference='Stop'; "
    "$p=[IO.Path]::GetFullPath($env:YR_PROJECT); "
    "$e=(Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $p 'yunreal.project.json') | ConvertFrom-Json).engine_root; "
    "$r=Join-Path $e 'scripts\\run.ps1'; "
    "if (-not (Test-Path -LiteralPath $r)) { Write-Host ('YunReal engine not found: ' + $e); "
    "Write-Host 'If the engine moved, run in this folder: <new engine>\\yunreal.cmd sync-project --engine <new engine>'; exit 1 }; "
    "& $r -Launch @ACTION@ -Project $p; exit $LASTEXITCODE\"\r\n";

constexpr std::string_view kPauseOnError = "if not \"%errorlevel%\"==\"0\" pause\r\n";
constexpr std::string_view kPauseAlways = "pause\r\n";

} // namespace yr::cli::templates
