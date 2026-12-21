# Item 214 (Phase E4): the five procedural material graphs of the E4 measurements, authored here
# (no Material Maker example or community material is used). Writes yr.matgraph JSON files plus one
# graph in Material Maker's .ptex layout (format compatibility check) and an untiled control.
#   python -I docs/experiments/phase_e4/tools/make_graphs.py
# Noise nodes output 0.5 + 0.5 * noise (about 0..1). Output ports of "output": 0 albedo, 1 metallic, 2 roughness, 3 emission (ignored), 4 normal, 5 ao,
# 6 height, 7 opacity.
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "graphs")


def n(name, type_, **params):
    return {"name": name, "type": type_, "parameters": params}


def c(src, dst, port=0):
    return {"from": src, "from_port": 0, "to": dst, "to_port": port}


def graph(name, seed, nodes, conns, size=1024):
    return {"format": "yr.matgraph", "name": name, "seed": seed, "size": size, "nodes": nodes, "connections": conns}


def scratches():
    """긁힘: painted steel, scratches cut through the paint to bright metal (metallic, smoother)."""
    nodes = [
        n("paint_var", "noise", noise="opensimplex2", fractal="fbm", octaves=5, frequency=3, gain=0.5),
        n("pv01", "levels", in_min=0.25, in_max=0.75),
        n("paint", "colorize", gradient=[{"pos": 0.0, "color": "#2d4a63"}, {"pos": 1.0, "color": "#3e6180"}]),
        n("scr_a", "scratches", count=90, length=[0.05, 0.22], width=0.0016, angle=25, angle_jitter=30, strength=[0.5, 1.0], seed=1),
        n("scr_b", "scratches", count=60, length=[0.02, 0.10], width=0.0011, angle=0, angle_jitter=180, strength=[0.3, 0.8], seed=2),
        n("scr", "blend", mode="max"),
        n("metal", "constant", color="#a9abad"),
        n("albedo", "blend", mode="mix"),
        n("rough_var", "levels", in_min=0.2, in_max=0.8, out_min=0.42, out_max=0.6),
        n("rough", "blend", mode="mix"),
        n("rough_metal", "constant", value=0.22),
        n("height", "invert"),
        n("normal", "normal", strength=0.0025),
    ]
    conns = [c("paint_var", "pv01"), c("pv01", "paint"), c("scr_a", "scr", 0), c("scr_b", "scr", 1),
             c("paint", "albedo", 0), c("metal", "albedo", 1), c("scr", "albedo", 2),
             c("paint_var", "rough_var"), c("rough_var", "rough", 0), c("rough_metal", "rough", 1), c("scr", "rough", 2),
             c("scr", "height"), c("height", "normal"),
             c("albedo", "out", 0), c("scr", "out", 1), c("rough", "out", 2), c("normal", "out", 4), c("height", "out", 6)]
    nodes.append(n("out", "output", roughness=1.0, metallic=1.0))
    return graph("e4_scratched_paint", 11, nodes, conns)


def stains():
    """얼룩: concrete with water-stain rings and dark blotches."""
    nodes = [
        n("grain", "noise", noise="opensimplex2", fractal="fbm", octaves=6, frequency=8, gain=0.55),
        n("cells", "noise", noise="cellular", fractal="none", frequency=6, cellular_return="distance2_sub"),
        n("base_mix", "blend", mode="overlay", amount=0.5),
        n("base_h", "levels", in_min=0.2, in_max=0.8),
        n("base", "colorize", gradient=[{"pos": 0.0, "color": "#77746e"}, {"pos": 1.0, "color": "#a19d95"}]),
        n("rings", "spots", count=14, radius=[0.05, 0.16], softness=0.35, ring=0.75, strength=[0.7, 1.0], seed=3),
        n("blotch", "spots", count=24, radius=[0.03, 0.09], softness=0.9, ring=0.0, strength=[0.5, 0.9], seed=4),
        n("stain", "blend", mode="max"),
        n("stain_warp", "warp", strength=0.02),
        n("dark", "constant", color="#3a352e"),
        n("albedo", "blend", mode="mix", amount=0.9),
        n("rough", "levels", in_min=0.0, in_max=1.0, out_min=0.9, out_max=0.62),
        n("normal", "normal", strength=0.004),
        n("out", "output"),
    ]
    conns = [c("grain", "base_mix", 0), c("cells", "base_mix", 1), c("base_mix", "base_h"), c("base_h", "base"),
             c("rings", "stain", 0), c("blotch", "stain", 1), c("stain", "stain_warp", 0), c("grain", "stain_warp", 1),
             c("base", "albedo", 0), c("dark", "albedo", 1), c("stain_warp", "albedo", 2),
             c("stain_warp", "rough"), c("base_h", "normal"),
             c("albedo", "out", 0), c("rough", "out", 2), c("normal", "out", 4), c("base_h", "out", 6)]
    return graph("e4_stained_concrete", 12, nodes, conns)


def dust():
    """먼지: dark plastic with fine dust settled in low-frequency drifts."""
    nodes = [
        n("drift", "noise", noise="opensimplex2", fractal="fbm", octaves=3, frequency=2),
        n("fine", "noise", noise="value", fractal="fbm", octaves=4, frequency=48, gain=0.6),
        n("drift_m", "smoothstep", edge0=0.42, edge1=0.72),
        n("fine_m", "smoothstep", edge0=0.4, edge1=0.8),
        n("mask", "blend", mode="multiply"),
        n("plastic", "constant", color="#202224"),
        n("dust_col", "constant", color="#8a8276"),
        n("albedo", "blend", mode="mix", amount=0.85),
        n("rough", "levels", in_min=0.0, in_max=1.0, out_min=0.38, out_max=0.95),
        n("height", "levels", in_min=0.0, in_max=1.0, out_min=0.5, out_max=0.56),
        n("normal", "normal", strength=0.0015),
        n("out", "output"),
    ]
    conns = [c("drift", "drift_m"), c("fine", "fine_m"), c("drift_m", "mask", 0), c("fine_m", "mask", 1),
             c("plastic", "albedo", 0), c("dust_col", "albedo", 1), c("mask", "albedo", 2),
             c("mask", "rough"), c("mask", "height"), c("height", "normal"),
             c("albedo", "out", 0), c("rough", "out", 2), c("normal", "out", 4), c("height", "out", 6)]
    return graph("e4_dusty_plastic", 13, nodes, conns)


def edge_wear():
    """모서리 마모: paint worn through to steel along warped ridged bands (wear mask for edges)."""
    nodes = [
        n("ridge", "noise", noise="opensimplex2", fractal="ridged", octaves=4, frequency=3),
        n("chip", "noise", noise="cellular", fractal="none", frequency=12, cellular_return="distance"),
        n("warp_src", "noise", noise="perlin", fractal="fbm", octaves=3, frequency=5),
        n("wx", "levels", in_min=0.2, in_max=0.8),
        n("ridge_w", "warp", strength=0.04),
        n("wear_a", "smoothstep", edge0=0.62, edge1=0.78),
        n("chip_m", "smoothstep", edge0=0.55, edge1=0.35),
        n("wear", "blend", mode="multiply"),
        n("paint", "constant", color="#b8452f"),
        n("steel", "constant", color="#8c8e90"),
        n("albedo", "blend", mode="mix"),
        n("rough", "levels", in_min=0.0, in_max=1.0, out_min=0.55, out_max=0.3),
        n("height", "levels", in_min=0.0, in_max=1.0, out_min=0.55, out_max=0.45),
        n("normal", "normal", strength=0.02),
        n("out", "output", metallic=1.0),
    ]
    conns = [c("warp_src", "wx"), c("ridge", "ridge_w", 0), c("wx", "ridge_w", 1), c("ridge_w", "wear_a"),
             c("chip", "chip_m"), c("wear_a", "wear", 0), c("chip_m", "wear", 1),
             c("paint", "albedo", 0), c("steel", "albedo", 1), c("wear", "albedo", 2),
             c("wear", "rough"), c("wear", "height"), c("height", "normal"),
             c("albedo", "out", 0), c("wear", "out", 1), c("rough", "out", 2), c("normal", "out", 4), c("height", "out", 6)]
    return graph("e4_edge_wear", 14, nodes, conns)


def rust(tile=True):
    """녹: steel with warped rust patches, pitting spots and a rust colour gradient."""
    t = 1 if tile else 0
    nodes = [
        n("patch", "noise", noise="opensimplex2", fractal="fbm", octaves=6, frequency=3, gain=0.55, tile=t),
        n("detail", "noise", noise="opensimplex2", fractal="fbm", octaves=5, frequency=24, gain=0.5, tile=t, seed=5),
        n("dw", "levels", in_min=0.2, in_max=0.8),
        n("patch_w", "warp", strength=0.03),
        n("rust_m", "smoothstep", edge0=0.47, edge1=0.62),
        n("pits", "spots", count=160, radius=[0.004, 0.012], softness=0.6, strength=[0.5, 1.0], seed=6),
        n("mask", "blend", mode="max", amount=0.8),
        n("rust_col", "colorize", gradient=[{"pos": 0.0, "color": "#3b1d0e"}, {"pos": 0.55, "color": "#7a3a16"},
                                            {"pos": 1.0, "color": "#b5662a"}]),
        n("steel", "constant", color="#7d8084"),
        n("albedo", "blend", mode="mix"),
        n("metal", "invert"),
        n("rough", "levels", in_min=0.0, in_max=1.0, out_min=0.35, out_max=0.92),
        n("height", "levels", in_min=0.0, in_max=1.0, out_min=0.5, out_max=0.42),
        n("normal", "normal", strength=0.025),
        n("out", "output", metallic=1.0),
    ]
    conns = [c("detail", "dw"), c("patch", "patch_w", 0), c("dw", "patch_w", 1), c("patch_w", "rust_m"),
             c("rust_m", "mask", 0), c("pits", "mask", 1), c("dw", "rust_col"),
             c("steel", "albedo", 0), c("rust_col", "albedo", 1), c("mask", "albedo", 2),
             c("mask", "metal"), c("mask", "rough"), c("mask", "height"), c("height", "normal"),
             c("albedo", "out", 0), c("metal", "out", 1), c("rough", "out", 2), c("normal", "out", 4), c("height", "out", 6)]
    return graph("e4_rust" if tile else "e4_rust_untiled", 15, nodes, conns)


def ptex_rust():
    """The rust idea again in Material Maker's .ptex layout (node types / parameter names / ports)."""
    def mm(name, type_, x, params):
        return {"name": name, "type": type_, "node_position": {"x": x, "y": 0}, "parameters": params}

    def col(h):
        return {"r": int(h[1:3], 16) / 255, "g": int(h[3:5], 16) / 255, "b": int(h[5:7], 16) / 255, "a": 1, "type": "Color"}

    nodes = [
        mm("fbm2", "fbm2", 0, {"noise": 2, "scale_x": 3, "scale_y": 3, "folds": 0, "iterations": 6, "persistence": 0.55, "offset": 0}),
        mm("perlin", "perlin", 0, {"scale_x": 24, "scale_y": 24, "iterations": 5, "persistence": 0.5}),
        mm("tones_map", "tones_map", 200, {"in_min": 0.45, "in_max": 0.7, "out_min": 0, "out_max": 1}),
        mm("colorize", "colorize", 200, {"gradient": {"interpolation": 1, "points": [
            {"pos": 0, **col("#3b1d0e")}, {"pos": 0.55, **col("#7a3a16")}, {"pos": 1, **col("#b5662a")}], "type": "Gradient"}}),
        mm("uniform", "uniform", 200, {"color": col("#7d8084")}),
        mm("blend2", "blend2", 400, {"blend_type1": 0, "amount1": 1, "layers": 1}),
        mm("invert", "invert", 400, {}),
        mm("tones_map_2", "tones_map", 400, {"in_min": 0, "in_max": 1, "out_min": 0.35, "out_max": 0.92}),
        mm("normal_map2", "normal_map2", 400, {"param2": 0, "buffer": 1}),
        mm("Material", "material", 600, {"albedo_color": col("#ffffff"), "metallic": 1, "roughness": 1, "emission_energy": 1,
                                         "normal": 1, "ao": 1, "depth_scale": 0.5, "sss": 0}),
    ]
    conns = [
        {"from": "fbm2", "from_port": 0, "to": "tones_map", "to_port": 0},
        {"from": "perlin", "from_port": 0, "to": "colorize", "to_port": 0},
        {"from": "uniform", "from_port": 0, "to": "blend2", "to_port": 0},
        {"from": "colorize", "from_port": 0, "to": "blend2", "to_port": 1},
        {"from": "tones_map", "from_port": 0, "to": "blend2", "to_port": 2},
        {"from": "tones_map", "from_port": 0, "to": "invert", "to_port": 0},
        {"from": "tones_map", "from_port": 0, "to": "tones_map_2", "to_port": 0},
        {"from": "tones_map", "from_port": 0, "to": "normal_map2", "to_port": 0},
        {"from": "blend2", "from_port": 0, "to": "Material", "to_port": 0},
        {"from": "invert", "from_port": 0, "to": "Material", "to_port": 1},
        {"from": "tones_map_2", "from_port": 0, "to": "Material", "to_port": 2},
        {"from": "normal_map2", "from_port": 0, "to": "Material", "to_port": 4},
    ]
    return {"name": "e4_rust_mm", "label": "e4_rust_mm", "type": "graph", "node_position": {"x": 0, "y": 0},
            "connections": conns, "nodes": nodes}


def main():
    os.makedirs(OUT, exist_ok=True)
    graphs = [scratches(), stains(), dust(), edge_wear(), rust(), rust(tile=False)]
    for g in graphs:
        with open(os.path.join(OUT, f"{g['name']}.yrmatgraph.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(g, f, indent=1)
            f.write("\n")
    with open(os.path.join(OUT, "e4_rust_mm.ptex"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(ptex_rust(), f, indent=1)
        f.write("\n")
    print("\n".join(g["name"] for g in graphs) + "\ne4_rust_mm.ptex")


if __name__ == "__main__":
    main()
