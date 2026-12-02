#include "cmd_project.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace yr::cli {

// Glaze reflection needs externally named types (not anonymous-namespace).
struct ProjectManifest {
    std::string version = "1.0";
    std::string name;
    std::string engine_root;
    std::string default_scene = "scenes/main.yun.scene.json";
    int width = 1280;
    int height = 720;
    bool rt_gi = false;
    bool rt_gi_half_res = false;
};

struct NewProjectReport {
    bool ok = true;
    std::string name;
    std::string project_dir;
    std::string manifest;
    std::string default_scene;
};

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kManifestName = "yunreal.project.json";
constexpr std::string_view kEngineMarker = "shaders/rdg/default_pbr.yun.rdg.json";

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
          "material": "../materials/ground.yun.mat.json",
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
          "material": "../materials/hero.yun.mat.json",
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

constexpr std::string_view kAgentsMd = R"MD(# @NAME@ — YunReal 외부 게임 프로젝트

이 폴더는 YunReal 엔진(`@ENGINE@`)과 분리된 게임 프로젝트입니다.
엔진 소스는 수정하지 말고 이 폴더의 씬·머티리얼·스크립트만 편집하십시오.

## 구성

- `yunreal.project.json` — 프로젝트 매니페스트 (엔진 경로, 기본 씬, 해상도, RT-GI 기본값)
- `scenes/main.yun.scene.json` — 기본 씬 (`schemas/yun.scene.schema.json` 준수)
- `materials/*.yun.mat.json` — 머티리얼
- `scripts/main.ts` — TypeScript 게임플레이 (`@yunreal/sdk`, WASD 이동)
- `assets/` — 임포트한 애셋(prefab 등)

## 실행 (엔진 루트에서)

```powershell
# 플레이어
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player -Project <이 폴더>
# 에디터
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App editor -Project <이 폴더>
# 헤드리스 검증
yunreal_player --project <이 폴더> --headless --frames 5
```

## MCP (AI 에이전트 연동)

`yunreal_player --project <이 폴더> --mcp` 로 JSON-RPC 2.0 MCP 서버를 띄웁니다.
씬 로드·검사·셰이더 재컴파일·스크린샷·체크포인트/롤백·플레이테스트 도구를 사용할 수 있습니다.

## 패키징 (엔진 루트에서)

```powershell
powershell -ExecutionPolicy Bypass -File scripts/package.ps1 -Project <이 폴더>
```

결과: `dist\@NAME@\@NAME@.exe` — 폴더째 복사해 더블클릭으로 실행합니다.
)MD";

[[nodiscard]] std::string to_utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] bool is_engine_root(const fs::path& dir) {
    std::error_code ec;
    return fs::is_regular_file(dir / std::string(kEngineMarker), ec) && !ec;
}

[[nodiscard]] fs::path find_engine_root() {
    std::vector<fs::path> starts;
#ifdef _WIN32
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        starts.push_back(fs::path(buf).parent_path());
    }
#endif
    std::error_code ec;
    starts.push_back(fs::current_path(ec));
    for (auto cur : starts) {
        for (int depth = 0; depth < 12 && !cur.empty(); ++depth) {
            if (is_engine_root(cur)) {
                return cur;
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
    }
    return {};
}

[[nodiscard]] bool is_safe_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

[[nodiscard]] bool is_safe_name(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), is_safe_char);
}

[[nodiscard]] std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) {
        s.replace(pos, from.size(), to);
    }
    return s;
}

// Binary mode: no BOM, no CRLF translation.
[[nodiscard]] bool write_file(const fs::path& path, std::string_view content) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    return ofs.good();
}

int fail(std::string_view msg) {
    std::string esc;
    (void)glz::write_json(msg, esc);
    std::cerr << "Error: " << msg << '\n';
    std::cout << "{\"ok\":false,\"error\":" << esc << "}\n";
    return 1;
}

constexpr std::string_view kOpenEditorBat =
    "@echo off\r\n"
    "setlocal\r\n"
    "set \"ENGINE=@ENGINE_WIN@\"\r\n"
    "set \"PROJ=%~dp0\"\r\n"
    "if \"%PROJ:~-1%\"==\"\\\" set \"PROJ=%PROJ:~0,-1%\"\r\n"
    "set \"PRESET=windows-msvc-release\"\r\n"
    "if not exist \"%ENGINE%\\build\\windows-msvc-release\\apps\\yunreal_editor\\yunreal_editor.exe\" set \"PRESET=windows-msvc-debug\"\r\n"
    "powershell -ExecutionPolicy Bypass -File \"%ENGINE%\\scripts\\run.ps1\" -App editor -Preset %PRESET% -Project \"%PROJ%\"\r\n"
    "if errorlevel 1 pause\r\n";

constexpr std::string_view kPlayGameBat =
    "@echo off\r\n"
    "setlocal\r\n"
    "set \"ENGINE=@ENGINE_WIN@\"\r\n"
    "set \"PROJ=%~dp0\"\r\n"
    "if \"%PROJ:~-1%\"==\"\\\" set \"PROJ=%PROJ:~0,-1%\"\r\n"
    "set \"PRESET=windows-msvc-release\"\r\n"
    "if not exist \"%ENGINE%\\build\\windows-msvc-release\\apps\\yunreal_player\\yunreal_player.exe\" set \"PRESET=windows-msvc-debug\"\r\n"
    "powershell -ExecutionPolicy Bypass -File \"%ENGINE%\\scripts\\run.ps1\" -App player -Preset %PRESET% -Project \"%PROJ%\"\r\n"
    "if errorlevel 1 pause\r\n";

constexpr std::string_view kPackageGameBat =
    "@echo off\r\n"
    "setlocal\r\n"
    "set \"ENGINE=@ENGINE_WIN@\"\r\n"
    "set \"PROJ=%~dp0\"\r\n"
    "if \"%PROJ:~-1%\"==\"\\\" set \"PROJ=%PROJ:~0,-1%\"\r\n"
    "powershell -ExecutionPolicy Bypass -File \"%ENGINE%\\scripts\\package.ps1\" -Project \"%PROJ%\"\r\n"
    "pause\r\n";

} // namespace

int handle_project(std::span<std::string_view> args) {
    constexpr std::string_view kUsage =
        "usage: yunreal_cli project new <dir> [--name <name>] [--engine-root <path>]";
    if (args.empty() || args[0] != "new") {
        return fail(kUsage);
    }
    std::string dir_arg;
    std::string name_arg;
    std::string engine_arg;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = args[i];
        if (a == "--name" || a == "--engine-root") {
            if (i + 1 >= args.size()) {
                return fail(std::string(a) + " requires a value.");
            }
            (a == "--name" ? name_arg : engine_arg) = std::string(args[++i]);
        } else if (!a.starts_with("--") && dir_arg.empty()) {
            dir_arg = std::string(a);
        } else {
            return fail("unknown argument for project new: " + std::string(a));
        }
    }
    if (dir_arg.empty()) {
        return fail(kUsage);
    }

    std::error_code ec;
    // argv is in the ANSI code page on Windows, so use the narrow path constructor.
    const fs::path dir = fs::absolute(fs::path(dir_arg), ec).lexically_normal();
    if (ec) {
        return fail("cannot resolve project directory: " + dir_arg);
    }
    const fs::path manifest_path = dir / std::string(kManifestName);
    if (fs::exists(manifest_path, ec)) {
        return fail("project already exists (refusing to overwrite): " + to_utf8(manifest_path));
    }

    if (fs::is_directory(dir, ec) && !fs::is_empty(dir, ec)) {
        return fail("target directory is not empty: " + to_utf8(dir));
    }

    std::string name = name_arg;
    if (name_arg.empty()) {
        for (const char c : dir.filename().string()) {
            if (is_safe_char(c)) {
                name.push_back(c);
            }
        }
        if (name.empty()) {
            name = "YunRealGame";
        }
    } else if (!is_safe_name(name)) {
        return fail("--name must match [A-Za-z0-9_-]+: " + name);
    }

    fs::path engine_root = engine_arg.empty() ? find_engine_root() : fs::path(engine_arg);
    if (engine_root.empty()) {
        return fail("engine root not found; pass --engine-root <path>.");
    }
    engine_root = fs::absolute(engine_root, ec).lexically_normal();
    if (!is_engine_root(engine_root)) {
        return fail("not a YunReal engine root (missing " + std::string(kEngineMarker) +
                    "): " + to_utf8(engine_root));
    }
    const std::string engine_utf8 = to_utf8(engine_root);
    std::string engine_win = engine_utf8;
    std::replace(engine_win.begin(), engine_win.end(), '/', '\\');

    ProjectManifest manifest{.name = name, .engine_root = engine_utf8};
    std::string manifest_json;
    if (glz::write<glz::opts{.prettify = true}>(manifest, manifest_json)) {
        return fail("failed to serialize manifest.");
    }
    manifest_json.push_back('\n');

    const bool ok =
        write_file(manifest_path, manifest_json) &&
        write_file(dir / "scenes/main.yun.scene.json", kSceneJson) &&
        write_file(dir / "materials/ground.yun.mat.json", kGroundMat) &&
        write_file(dir / "materials/hero.yun.mat.json", kHeroMat) &&
        write_file(dir / "scripts/main.ts", kMainTs) &&
        write_file(dir / "tsconfig.json",
                   replace_all(std::string(kTsconfig), "@ENGINE@", engine_utf8)) &&
        write_file(dir / "AGENTS.md",
                   replace_all(replace_all(std::string(kAgentsMd), "@NAME@", name), "@ENGINE@",
                               engine_utf8)) &&
        write_file(dir / "OpenEditor.bat",
                   replace_all(std::string(kOpenEditorBat), "@ENGINE_WIN@", engine_win)) &&
        write_file(dir / "PlayGame.bat",
                   replace_all(std::string(kPlayGameBat), "@ENGINE_WIN@", engine_win)) &&
        write_file(dir / "PackageGame.bat",
                   replace_all(std::string(kPackageGameBat), "@ENGINE_WIN@", engine_win));
    fs::create_directories(dir / "assets", ec);
    if (!ok || ec) {
        return fail("failed to write project files under " + to_utf8(dir));
    }

    const NewProjectReport report{.name = name,
                                  .project_dir = to_utf8(dir),
                                  .manifest = to_utf8(manifest_path),
                                  .default_scene = manifest.default_scene};
    std::string out;
    (void)glz::write_json(report, out);
    std::cout << out << '\n';
    return 0;
}

constexpr std::string_view kOpenEditorBat =
    "@echo off\r\n"
    "setlocal\r\n"
    "set \"ENGINE=@ENGINE_WIN@\"\r\n"
    "set \"PROJ=%~dp0\"\r\n"
    "if \"%PROJ:~-1%\"==\"\\\" set \"PROJ=%PROJ:~0,-1%\"\r\n"
    "set \"PRESET=windows-msvc-release\"\r\n"
    "if not exist \"%ENGINE%\\build\\windows-msvc-release\\apps\\yunreal_editor\\yunreal_editor.exe\" set \"PRESET=windows-msvc-debug\"\r\n"
    "powershell -ExecutionPolicy Bypass -File \"%ENGINE%\\scripts\\run.ps1\" -App editor -Preset %PRESET% -Project \"%PROJ%\"\r\n"
    "if errorlevel 1 pause\r\n";

constexpr std::string_view kPlayGameBat =
    "@echo off\r\n"
    "setlocal\r\n"
    "set \"ENGINE=@ENGINE_WIN@\"\r\n"
    "set \"PROJ=%~dp0\"\r\n"
    "if \"%PROJ:~-1%\"==\"\\\" set \"PROJ=%PROJ:~0,-1%\"\r\n"
    "set \"PRESET=windows-msvc-release\"\r\n"
    "if not exist \"%ENGINE%\\build\\windows-msvc-release\\apps\\yunreal_player\\yunreal_player.exe\" set \"PRESET=windows-msvc-debug\"\r\n"
    "powershell -ExecutionPolicy Bypass -File \"%ENGINE%\\scripts\\run.ps1\" -App player -Preset %PRESET% -Project \"%PROJ%\"\r\n"
    "if errorlevel 1 pause\r\n";

constexpr std::string_view kPackageGameBat =
    "@echo off\r\n"
    "setlocal\r\n"
    "set \"ENGINE=@ENGINE_WIN@\"\r\n"
    "set \"PROJ=%~dp0\"\r\n"
    "if \"%PROJ:~-1%\"==\"\\\" set \"PROJ=%PROJ:~0,-1%\"\r\n"
    "powershell -ExecutionPolicy Bypass -File \"%ENGINE%\\scripts\\package.ps1\" -Project \"%PROJ%\"\r\n"
    "pause\r\n";

} // namespace yr::cli
