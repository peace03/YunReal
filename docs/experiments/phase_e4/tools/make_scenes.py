# Item 214 (Phase E4): measurement scenes for the Effekseer spike (same stage, 0 / 1 / 3 / 10 effects).
#   python -I docs/experiments/phase_e4/tools/make_scenes.py
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "scenes")
FX = {"fountain": "effects/e4_spark_fountain.efkefc", "ribbon": "effects/e4_ribbon_spiral.efkefc",
      "track": "effects/e4_track_comet.efkefc",
      "fountain_c": "effects/converted/e4_spark_fountain.yun.vfx.json",
      "ribbon_c": "effects/converted/e4_ribbon_spiral.yun.vfx.json",
      "track_c": "effects/converted/e4_track_comet.yun.vfx.json"}


def ent(eid, **components):
    return {"id": eid, "name": eid, "components": components}


def tr(pos, rot=(0, 0, 0), scale=(1, 1, 1)):
    return {"position": list(pos), "rotation_euler_deg": list(rot), "scale": list(scale)}


def stage():
    return [
        ent("front_cam", Transform=tr((0, 1.7, 6.5), (-8, 0, 0)),
            Camera={"fov_deg": 55, "near_plane": 0.1, "far_plane": 500, "primary": True}),
        ent("sun", Transform=tr((0, 10, 0), (-12, 150, 0)),
            DirectionalLight={"color": [1, 0.8, 0.65], "intensity_lux": 1500, "cast_shadows": True}),
        ent("sky", SkyAtmosphere={"sun_intensity": 1}),
        ent("ground", Transform=tr((0, -0.5, 0), scale=(40, 1, 40)),
            MeshRenderer={"mesh": "procedural://cube", "cast_shadows": True, "visible": True}),
        ent("wall", Transform=tr((0, 2, -4), scale=(14, 4, 0.5)),
            MeshRenderer={"mesh": "procedural://cube", "cast_shadows": True, "visible": True}),
        ent("pillar", Transform=tr((1.2, 0.75, 0.6), scale=(0.4, 1.5, 0.4)),
            MeshRenderer={"mesh": "procedural://cube", "cast_shadows": True, "visible": True}),
    ]


def fx(eid, kind, pos):
    return ent(eid, Transform=tr(pos), VfxEffect={"recipe": FX[kind], "tier": "high", "enabled": True})


SCENES = {
    "e4_none": [],
    "e4_one": [fx("fx_fountain", "fountain", (0, 0, 0))],
    "e4_trio": [fx("fx_fountain", "fountain", (-2.4, 0, 0)), fx("fx_ribbon", "ribbon", (0, 0.2, 0)),
                fx("fx_track", "track", (2.4, 1.2, 0))],
    # The same three effects through the partial converter (vfx.convert_efkefc) and the engine's VFX.
    "e4_trio_converted": [fx("fx_fountain", "fountain_c", (-2.4, 0, 0)), fx("fx_ribbon", "ribbon_c", (0, 0.2, 0)),
                          fx("fx_track", "track_c", (2.4, 1.2, 0))],
    "e4_ten": [fx(f"fx_fountain{i}", "fountain", (x, 0, -1.5)) for i, x in enumerate((-4.5, -1.5, 1.5, 4.5))]
    + [fx(f"fx_ribbon{i}", "ribbon", (x, 0.2, 0.5)) for i, x in enumerate((-3, 0, 3))]
    + [fx(f"fx_track{i}", "track", (x, 1.4, 2.0)) for i, x in enumerate((-3, 0, 3))],
}


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, effects in SCENES.items():
        scene = {"$schema": "../../../../schemas/yun.scene.schema.json", "version": "1.0",
                 "settings": {"fixed_dt": 0.016666668, "seed": 42, "gravity": [0, -9.81, 0]},
                 "entities": stage() + effects}
        with open(os.path.join(OUT, f"{name}.yun.scene.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(scene, f, indent=1)
            f.write("\n")
        print(name, len(effects))


if __name__ == "__main__":
    main()
