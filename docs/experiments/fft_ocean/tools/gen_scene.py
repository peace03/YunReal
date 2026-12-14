# FFT 먼바다 전후 비교용 시험 장면 생성기 (외부 에셋 없음, 결정적).
#   python -P docs/experiments/fft_ocean/tools/gen_scene.py
# 출력(docs/experiments/fft_ocean/):
#   terrain/beach.r16, terrain/sand.png, terrain/splat.png   완만한 모래 해변 + 수심 25 m까지 내려가는 해저
#   ocean_before.yun.scene.json   FFT 바다, 새 옵션 끔(이전 동작)
#   ocean_after.yun.scene.json    같은 장면 + wave_spectrum jonswap, detiling 1, shallow_depth_m 4
#   steps/capture_<before|after>.json, steps/profile_<before|after>.json   mcp_run.py 단계
import json
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
REL = "docs/experiments/fft_ocean"

N = 257
SPACING = 4.0
ORIGIN = (-512.0, 0.0, -824.0)  # sample (0, 0) world XZ; the shore runs along world z = 0
SCALE = 60.0
OFFSET = -30.0


def height(wx, wz):
    # Beach: 3% slope above the waterline, 4% then flattening seabed below, gentle sand bars.
    import math
    if wz >= 0.0:
        h = 0.6 + 0.03 * wz
    else:
        h = 0.6 + 0.04 * wz
        h = max(h, -25.0 + 3.0 * math.exp(wz / 120.0))
    h += 0.25 * math.sin(wx * 0.021 + 1.3) * math.sin(wz * 0.05) + 0.4 * math.sin(wx * 0.007)
    return max(min(h, 29.0), -29.5)


def png_rgba(path, w, h, pixel):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            raw += bytes(pixel(x, y))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    data += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)


def write_terrain():
    os.makedirs(os.path.join(ROOT, "terrain"), exist_ok=True)
    out = bytearray()
    for j in range(N):
        for i in range(N):
            h = height(ORIGIN[0] + i * SPACING, ORIGIN[2] + j * SPACING)
            out += struct.pack("<H", int(round((h - OFFSET) / SCALE * 65535.0)))
    with open(os.path.join(ROOT, "terrain", "beach.r16"), "wb") as f:
        f.write(out)

    def sand(x, y):
        n = ((x * 73856093) ^ (y * 19349663)) & 0xFF
        v = (n % 23) - 11
        return (min(255, 194 + v), min(255, 178 + v), min(255, 140 + v), 255)

    png_rgba(os.path.join(ROOT, "terrain", "sand.png"), 64, 64, sand)
    png_rgba(os.path.join(ROOT, "terrain", "splat.png"), 4, 4, lambda x, y: (255, 0, 0, 0))


def scene(after):
    water = {
        "sea_level_y": 0.0,
        "wave_mode": "fft",
        "wave_height_m": 1.0,
        "wave_length_m": 45.0,
        "wind_speed_mps": 8.0,
        "wind_dir_deg": 100.0,
        "wind_spread": 0.6,
        "choppiness": 0.8,
        "absorption_rgb": [0.42, 0.075, 0.03],
        "scatter_color": [0.0, 0.18, 0.22],
        "shore_foam_depth_m": 1.0,
        "crest_foam_threshold": 0.15,
        "reflection_mode": "ssr",
        "clipmap_levels": 8,
        "clipmap_cell_m": 0.4,
    }
    if after:
        water.update({"wave_spectrum": "jonswap", "fetch_km": 120.0, "detiling": 1.0, "shallow_depth_m": 4.0})
    return {
        "version": "1.0",
        "settings": {"fixed_dt": 1.0 / 60.0, "seed": 7, "gravity": [0.0, -9.81, 0.0]},
        "entities": [
            {"id": "beach_cam", "components": {
                "Transform": {"position": [0.0, 3.2, 4.0], "rotation_euler_deg": [-6.0, 0.0, 0.0]},
                "Camera": {"fov_deg": 60.0, "near_plane": 0.1, "far_plane": 6000.0, "primary": True}}},
            {"id": "high_cam", "components": {
                "Transform": {"position": [0.0, 45.0, 40.0], "rotation_euler_deg": [-12.0, 0.0, 0.0]},
                "Camera": {"fov_deg": 60.0, "near_plane": 0.1, "far_plane": 6000.0, "primary": False}}},
            {"id": "far_cam", "components": {
                "Transform": {"position": [0.0, 160.0, 60.0], "rotation_euler_deg": [-24.0, 20.0, 0.0]},
                "Camera": {"fov_deg": 60.0, "near_plane": 0.1, "far_plane": 6000.0, "primary": False}}},
            {"id": "sun", "components": {
                "Transform": {"rotation_euler_deg": [-28.0, 150.0, 0.0]},
                "DirectionalLight": {"color": [1.0, 0.9, 0.78], "intensity_lux": 60000.0, "cast_shadows": True,
                                     "shadow_max_distance": 120.0}}},
            {"id": "sky", "components": {
                "SkyAtmosphere": {"dynamic_sky": True, "sun_intensity": 22.0},
                "PostProcessVolume": {"taa_enabled": True, "bloom_intensity": 0.08, "exposure_ev": 0.0,
                                      "auto_exposure_enabled": False, "tonemap_look": 1}}},
            {"id": "beach", "components": {
                "Transform": {"position": [ORIGIN[0], 0.0, ORIGIN[2]]},
                "Terrain": {"heightmap": "terrain/beach.r16", "heightmap_width": N, "heightmap_height": N,
                            "sample_spacing_m": SPACING, "height_scale": SCALE, "height_offset": OFFSET,
                            "splatmaps": ["terrain/splat.png"],
                            "layers": [{"albedo": "terrain/sand.png", "tiling_m": 3.0}]}}},
            {"id": "ocean", "components": {"Transform": {"position": [0.0, 0.0, 0.0]}, "WaterSurface": water}},
        ],
    }


def steps(after, kind):
    name = "after" if after else "before"
    scene_path = f"{REL}/ocean_{name}.yun.scene.json"
    out = [{"tool": "scene.load", "args": {"scene_path": scene_path}}]
    if kind == "capture":
        for cam in ("beach_cam", "high_cam", "far_cam"):
            out.append({"tool": "render.capture_aov", "args": {
                "camera_entity": cam, "width": 1920, "height": 1080, "aovs": ["lit"], "frames": 32,
                "output_dir": f"{REL}/out/{name}_{cam}"}})
    else:
        # high_cam: water fills most of the 1080p frame (the worst case for the water fragment cost).
        out.append({"tool": "render.profile_frame", "args": {"frames": 60, "camera_entity": "high_cam"}})
        out.append({"tool": "render.profile_frame", "args": {"frames": 300, "camera_entity": "high_cam"}})
    return out


def main():
    write_terrain()
    os.makedirs(os.path.join(ROOT, "steps"), exist_ok=True)
    for after in (False, True):
        name = "after" if after else "before"
        with open(os.path.join(ROOT, f"ocean_{name}.yun.scene.json"), "w", encoding="utf-8") as f:
            json.dump(scene(after), f, indent=2)
        for kind in ("capture", "profile"):
            with open(os.path.join(ROOT, "steps", f"{kind}_{name}.json"), "w", encoding="utf-8") as f:
                json.dump(steps(after, kind), f, indent=1)
    print("ok")


if __name__ == "__main__":
    main()
