"""Game brief -> deterministic vertical-slice plan (item 222, Phase F2-b). Used by brief_to_slice.py.

parse_brief(text)  -> dict of the one-page brief fields (`**Field:** value` lines, `## Section` bodies,
                      `- key: value` lines under `## Build hints`)
make_plan(brief)   -> {"name", "archetype", "zones", "materials", "entities", "views", "objectives", ...}

The plan is a greybox slice: 2-4 zones in a line along -Z (interior rooms joined by corridors, or exterior
clearings on a ground slab), one objective per zone from the brief's verbs (door, valve, collect, drawer,
terminal), a first-person player (CharacterController + Interactor + fp_interact.ts), a view camera per
zone aimed at its objective (quality-gate sightlines and captures), lights / sky / weather / exposure
from the mood words and materials from the palette words. Same brief + seed = same plan.
"""
from __future__ import annotations

import math
import random
import re

OBJECTIVE_WORDS = {
    "door": ["door", "gate", "escape", "exit", "문", "탈출", "출구", "관문", "열"],
    "valve": ["valve", "pressure", "turn", "wheel", "밸브", "압력", "돌리", "돌려", "핸들"],
    "collect": ["collect", "gather", "pick", "find", "loot", "carry", "수집", "모으", "모아", "줍", "찾", "회수", "옮기", "운반"],
    "drawer": ["drawer", "search", "cabinet", "서랍", "뒤지", "수색", "캐비닛"],
    "terminal": ["terminal", "plug", "cable", "power", "connect", "hack", "터미널", "케이블", "전원", "연결", "단말"],
}
EXTERIOR_WORDS = ["outdoor", "island", "forest", "beach", "desert", "field", "village", "ruins", "mountain", "cliff",
                  "야외", "섬", "숲", "해변", "사막", "들판", "마을", "폐허", "산", "절벽", "언덕", "등대", "광장", "정원"]
INTERIOR_WORDS = ["indoor", "interior", "room", "corridor", "station", "ship", "bunker", "lab", "facility", "dungeon",
                  "실내", "방", "복도", "기지", "함선", "잠수함", "벙커", "연구소", "시설", "지하", "기관실", "던전", "창고"]
# palette word -> linear base colour, roughness, metallic
PALETTE = {
    "steel": ([0.34, 0.38, 0.42], 0.5, 0.6), "강철": ([0.34, 0.38, 0.42], 0.5, 0.6),
    "rust": ([0.45, 0.2, 0.08], 0.8, 0.3), "녹": ([0.45, 0.2, 0.08], 0.8, 0.3),
    "teal": ([0.05, 0.35, 0.36], 0.4, 0.1), "청록": ([0.05, 0.35, 0.36], 0.4, 0.1),
    "sand": ([0.62, 0.52, 0.36], 0.9, 0.0), "모래": ([0.62, 0.52, 0.36], 0.9, 0.0),
    "moss": ([0.18, 0.3, 0.12], 0.9, 0.0), "이끼": ([0.18, 0.3, 0.12], 0.9, 0.0),
    "stone": ([0.4, 0.39, 0.37], 0.85, 0.0), "돌": ([0.4, 0.39, 0.37], 0.85, 0.0),
    "wood": ([0.36, 0.22, 0.12], 0.7, 0.0), "나무": ([0.36, 0.22, 0.12], 0.7, 0.0),
    "ivory": ([0.75, 0.72, 0.64], 0.6, 0.0), "흰": ([0.75, 0.72, 0.64], 0.6, 0.0),
    "crimson": ([0.55, 0.05, 0.06], 0.45, 0.1), "빨강": ([0.55, 0.05, 0.06], 0.45, 0.1), "붉은": ([0.55, 0.05, 0.06], 0.45, 0.1),
    "amber": ([0.8, 0.45, 0.05], 0.45, 0.2), "호박색": ([0.8, 0.45, 0.05], 0.45, 0.2), "주황": ([0.8, 0.4, 0.08], 0.5, 0.1),
    "navy": ([0.06, 0.09, 0.22], 0.5, 0.2), "남색": ([0.06, 0.09, 0.22], 0.5, 0.2),
    "concrete": ([0.47, 0.47, 0.45], 0.9, 0.0), "콘크리트": ([0.47, 0.47, 0.45], 0.9, 0.0),
    "brass": ([0.6, 0.45, 0.2], 0.35, 0.9), "황동": ([0.6, 0.45, 0.2], 0.35, 0.9),
}
DEFAULT_PALETTE = {"interior": ["steel", "concrete", "amber"], "exterior": ["stone", "moss", "crimson"]}
# mood word -> overrides; later words win
MOODS = [
    (["dark", "horror", "creepy", "어두", "공포", "음산", "으스스"], {"lumens": 0.6, "exposure_ev": 0.4, "light": [0.75, 0.8, 1.0], "fog": 0.035, "target_luma": 0.15, "max_black": 0.4, "ibl": 0.1}),
    (["warm", "cozy", "sunset", "dusk", "노을", "해 질", "따뜻", "아늑"], {"light": [1.0, 0.72, 0.45], "time_of_day_h": 18.3}),
    (["cold", "neon", "icy", "blue", "차가", "네온", "푸른", "얼음"], {"light": [0.55, 0.8, 1.0]}),
    (["night", "midnight", "밤", "자정", "한밤"], {"time_of_day_h": 22.5, "exposure_ev": 2.0}),
    (["dawn", "morning", "새벽", "아침", "이른"], {"time_of_day_h": 6.8}),
    (["noon", "bright", "sunny", "한낮", "밝은", "맑은", "화창"], {"time_of_day_h": 13.0, "lumens": 1.2}),
    (["fog", "mist", "haze", "안개", "자욱"], {"weather": "fog", "fog": 0.04}),
    (["rain", "storm", "비 ", "빗", "폭풍", "비가"], {"weather": "rain"}),
    (["wind", "windy", "바람"], {"weather": "wind"}),
]
ZONE_SIZE = {"interior": ((6.0, 8.0), (6.0, 8.0)), "exterior": ((12.0, 16.0), (12.0, 16.0))}


def parse_brief(text):
    b = {"fields": {}, "sections": {}, "hints": {}, "title": ""}
    m = re.search(r"^#\s*Game Brief:\s*(.+)$", text, re.M)
    b["title"] = m.group(1).strip() if m else "Untitled"
    for k, v in re.findall(r"^\*\*([^*]+?):\*\*\s*(.*)$", text, re.M):
        b["fields"][k.strip().lower()] = v.strip()
    parts = re.split(r"^##\s+(.+)$", text, flags=re.M)
    for name, body in zip(parts[1::2], parts[2::2]):
        body = re.sub(r"<!--.*?-->", "", body, flags=re.S).strip()
        b["sections"][name.strip().lower()] = body
    for k, v in re.findall(r"^-\s*([a-z_]+)\s*:\s*(.+)$", b["sections"].get("build hints", ""), re.M):
        b["hints"][k] = re.sub(r"\*\(.*?\)\*", "", v).strip()
    return b


def _words(brief):
    # the generated fun-mechanics sections (game_fun.py) must not steer archetype / palette / mood
    skip = ("fun mechanics", "forbidden checklist")
    return " ".join([brief["title"], *brief["fields"].values(),
                     *(v for k, v in brief["sections"].items() if k not in skip)]).lower()


def _slug(title):
    s = re.sub(r"[^a-z0-9]+", "_", title.lower()).strip("_")
    return s or "slice"


def infer(brief):
    """Fill missing build hints from the text. Returns (hints, guessed keys)."""
    h, guessed, text = dict(brief["hints"]), [], _words(brief)
    if "archetype" not in h:
        ext = sum(text.count(w) for w in EXTERIOR_WORDS)
        intr = sum(text.count(w) for w in INTERIOR_WORDS)
        h["archetype"] = "exterior" if ext > intr else "interior"
        guessed.append("archetype")
    if "objectives" not in h:
        loop = " ".join(brief["sections"].get(k, "") for k in ("core loop", "first minute", "goal & fail state")).lower() or text
        scored = sorted(((sum(loop.count(w) for w in ws), i, k) for i, (k, ws) in enumerate(OBJECTIVE_WORDS.items())), reverse=True)
        objs = [k for n, _, k in scored if n > 0][:3] or ["collect", "door"]
        h["objectives"] = ", ".join(objs)
        guessed.append("objectives")
    if "palette" not in h:
        found = [w for w in PALETTE if w in text and w.isascii()]
        found += [w for w in PALETTE if w in text and not w.isascii()]
        h["palette"] = ", ".join(found[:3]) if found else ", ".join(DEFAULT_PALETTE[h["archetype"]])
        guessed.append("palette")
    if "mood" not in h:
        h["mood"] = brief["fields"].get("mood", "") or brief["fields"].get("look", "")
    return h, guessed


def mood_settings(archetype, mood_text):
    s = {"lumens": 1.0, "exposure_ev": 1.2 if archetype == "interior" else 0.0, "light": [1.0, 0.95, 0.88],
         "fog": 0.02 if archetype == "interior" else 0.0, "time_of_day_h": 15.5, "weather": "clear",
         "target_luma": 0.25, "max_black": 0.3, "ibl": 0.35}
    t = " " + mood_text.lower() + " "
    for words, over in MOODS:
        if any(w in t for w in words):
            s.update(over)
    return s


def _solid(id_, pos, size, mat, tags=("greybox", "structure"), cast=True, body=None, extra=None):
    comps = {"Transform": {"position": [round(v, 3) for v in pos]},
             "RigidBody": body or {"motion_type": "static", "mass": 0.0},
             "Collider": {"shape": "box", "half_extents": [round(v / 2, 3) for v in size], "friction": 0.8}}
    comps.update(extra or {})
    return [{"id": id_, "tags": list(tags), "components": comps},
            {"id": id_ + "Mesh", "parent": id_, "components": {
                "Transform": {"position": [0, 0, 0], "scale": [round(v, 3) for v in size]},
                "MeshRenderer": {"mesh": "procedural://cube", "material": mat, "cast_shadows": cast, "visible": True}}}]


def _dynamic(mass):
    return {"motion_type": "dynamic", "mass": mass, "linear_damping": 0.1, "angular_damping": 0.2}


def objective_entities(kind, zid, c, wall_x, mats, back_z):
    """Entities for one objective in zone zid centred at c=(x, z). Returns (entities, target id)."""
    x, z = c
    p = f"Z{zid}"
    if kind == "door":
        ents = _solid(p + "Door", (0.0, 1.06, back_z), (1.16, 2.08, 0.1), mats["accent"], tags=("interactive",),
                      body=_dynamic(60.0), extra={"Interactable": {"kind": "door", "pivot": [-0.6, 0.0, 0.0], "axis": [0.0, 1.0, 0.0],
                                                                  "limit_min": 0.0, "limit_max": 1.75, "friction": 20.0}})
        return ents, p + "Door"
    if kind == "valve":
        ents = _solid(p + "Pipe", (wall_x + 0.18, 1.3, z), (0.2, 0.18, 3.0), mats["trim"])
        ents += _solid(p + "Valve", (wall_x + 0.36, 1.3, z), (0.08, 0.6, 0.6), mats["accent"], tags=("interactive",),
                       body=_dynamic(8.0), extra={"Interactable": {"kind": "valve", "pivot": [0.0, 0.0, 0.0], "axis": [1.0, 0.0, 0.0],
                                                                  "friction": 4.0, "target_turns": 2.0}})
        return ents, p + "Valve"
    if kind == "drawer":
        ents = _solid(p + "Cabinet", (wall_x + 0.35, 0.5, z), (0.6, 1.0, 1.0), mats["trim"])
        ents += _solid(p + "Drawer", (wall_x + 0.86, 0.7, z), (0.4, 0.28, 0.84), mats["accent"], tags=("interactive",),
                       body=_dynamic(5.0), extra={"Interactable": {"kind": "drawer", "axis": [1.0, 0.0, 0.0], "limit_min": 0.0,
                                                                   "limit_max": 0.38, "friction": 3.0}})
        return ents, p + "Cabinet"
    if kind == "terminal":
        ents = _solid(p + "Terminal", (x, 0.6, z), (1.2, 1.2, 0.6), mats["trim"])
        ents.append({"id": p + "Screen", "tags": ["decor"], "components": {
            "Transform": {"position": [x, 1.45, round(z - 0.12, 3)], "rotation_euler_deg": [-15.0, 0.0, 0.0], "scale": [1.0, 0.6, 0.04]},
            "MeshRenderer": {"mesh": "procedural://cube", "material": mats["glow"], "visible": True}}})
        ents.append({"id": p + "Socket", "components": {"Transform": {"position": [x + 0.42, 0.95, round(z + 0.34, 3)]}}})
        ents += _solid(p + "Plug", (x - 1.2, 0.75, z + 1.0), (0.08, 0.08, 0.16), mats["accent"], tags=("interactive",),
                       body=_dynamic(0.4), extra={"Interactable": {"kind": "cable_plug", "socket": p + "Socket", "snap_radius_m": 0.1,
                                                                   "cable_length_m": 3.2, "cable_anchor": [x - 1.6, 0.2, z + 0.5]}})
        return ents, p + "Terminal"
    # collect: a plinth (target) with three crates around it
    ents = _solid(p + "Plinth", (x, 0.5, z), (0.9, 1.0, 0.9), mats["trim"])
    for i, (dx, dz) in enumerate(((1.3, 0.6), (-1.2, 0.9), (0.4, -1.4))):
        ents += _solid(f"{p}Crate{i}", (x + dx, 0.25, z + dz), (0.5, 0.5, 0.5), mats["accent"], tags=("interactive", "collectible"),
                       body=_dynamic(6.0), extra={"Interactable": {"kind": "prop"}})
    return ents, p + "Plinth"


def _aim(frm, to):
    dx, dy, dz = (to[i] - frm[i] for i in range(3))
    yaw = math.degrees(math.atan2(-dx, -dz))
    pitch = math.degrees(math.atan2(dy, math.hypot(dx, dz)))
    return [round(pitch, 2), round(yaw, 2), 0.0]


def make_plan(brief, seed=None):
    hints, guessed = infer(brief)
    arch = "exterior" if hints["archetype"].lower().startswith("ext") else "interior"
    rng = random.Random(int(hints.get("seed", seed if seed is not None else 7)))
    objs = [o.strip() for o in hints["objectives"].replace(" ", ",").split(",") if o.strip() in OBJECTIVE_WORDS]
    n = max(2, min(4, int(hints.get("zones", max(len(objs), 3)))))
    objs = (objs or ["collect"]) * n
    mood = mood_settings(arch, hints["mood"] or _words(brief))
    pal = [w.strip() for w in hints["palette"].split(",") if w.strip() in PALETTE] or DEFAULT_PALETTE[arch]
    pal = (pal * 3)[:3]

    def mat(word, dim=1.0, rough=None, emissive=None):
        col, r, met = PALETTE[word]
        d = {"base_color_factor": [round(v * dim, 3) for v in col] + [1.0], "roughness_factor": rough or r, "metallic_factor": met}
        if emissive:
            d["emissive_factor"] = emissive
        return d

    mats = {"floor": mat(pal[1], 0.8), "wall": mat(pal[0]), "trim": mat(pal[1], 0.6), "accent": mat(pal[2]),
            "glow": mat("teal", 1.0, 0.3, [0.2, 1.4, 1.6]), "ground": mat(pal[1], 0.9), "rock": mat(pal[0], 0.85)}
    mat_paths = {k: f"materials/{k}.yun.mat.json" for k in mats}
    ents, views, targets, zones = [], [], [], []
    (wmin, wmax), (dmin, dmax) = ZONE_SIZE[arch]
    z_front, H = 0.0, 3.2
    for i in range(n):
        W, D = round(rng.uniform(wmin, wmax), 1), round(rng.uniform(dmin, dmax), 1)
        zc = z_front - D / 2
        zones.append({"id": f"Z{i}", "center": [0.0, zc], "size": [W, D], "objective": objs[i]})
        back = z_front - D
        if arch == "interior":
            ents += _solid(f"Z{i}Floor", (0, -0.1, zc), (W, 0.2, D), mat_paths["floor"], cast=False)
            ents += _solid(f"Z{i}Ceiling", (0, H + 0.1, zc), (W, 0.2, D), mat_paths["wall"], cast=False)
            for side, sx in (("L", -W / 2 - 0.1), ("R", W / 2 + 0.1)):
                ents += _solid(f"Z{i}Wall{side}", (sx, H / 2, zc), (0.2, H, D), mat_paths["wall"])
            for tag, wz, open_ in (("Front", z_front + 0.1, i > 0), ("Back", back - 0.1, i < n - 1 or objs[i] == "door")):
                if not open_:
                    ents += _solid(f"Z{i}{tag}", (0, H / 2, wz), (W, H, 0.2), mat_paths["wall"])
                    continue
                side_w = (W - 1.4) / 2
                for s, sx in (("L", -(0.7 + side_w / 2)), ("R", 0.7 + side_w / 2)):
                    ents += _solid(f"Z{i}{tag}{s}", (sx, H / 2, wz), (side_w, H, 0.2), mat_paths["wall"])
                ents += _solid(f"Z{i}{tag}Top", (0, (H + 2.3) / 2, wz), (1.4, H - 2.3, 0.2), mat_paths["wall"])
            ents.append({"id": f"Z{i}Light", "components": {"Transform": {"position": [0, H - 0.4, round(zc, 3)]},
                         "PointLight": {"color": mood["light"], "intensity_lumens": round(3000 * mood["lumens"], 1), "radius": max(W, D) + 2}}})
        else:
            for k in range(2 + rng.randint(0, 2)):  # rock clusters (movable props, may block a sightline)
                rx = rng.choice([-1, 1]) * rng.uniform(1.5, W / 2 - 1.0)
                size = (round(rng.uniform(0.8, 2.2), 2), round(rng.uniform(0.6, 1.8), 2), round(rng.uniform(0.8, 2.0), 2))
                ents += _solid(f"Z{i}Rock{k}", (rx, size[1] / 2, zc + rng.uniform(-D / 3, D / 3)), size, mat_paths["rock"], tags=("prop",))
            if objs[i] == "door":  # a fence line with a gate across the back of the clearing
                seg = (W - 1.4) / 2
                for s, sx in (("L", -(0.7 + seg / 2)), ("R", 0.7 + seg / 2)):
                    ents += _solid(f"Z{i}Fence{s}", (sx, 1.1, back + 0.1), (seg, 2.2, 0.25), mat_paths["trim"])
        wall_x = -W / 2 if arch == "interior" else -1.8
        obj_c = (rng.uniform(-0.8, 0.8), zc - D * 0.15)
        door_z = back - (0.1 if arch == "interior" else -0.1)
        if arch == "exterior" and objs[i] == "valve":
            ents += _solid(f"Z{i}Post", (wall_x - 0.3, 1.0, obj_c[1]), (0.6, 2.0, 0.6), mat_paths["trim"])
        oe, target = objective_entities(objs[i], i, obj_c, wall_x, mat_paths, door_z)
        ents += oe
        targets.append(target)
        tcomp = next(e for e in oe if e["id"] == target)["components"]
        tgt = tcomp["Transform"]["position"]
        cam = [0.0, 1.6, round(z_front - 0.9, 3)] if arch == "interior" else [1.5, 1.7, round(z_front - 1.0, 3)]
        # dolly in until the objective fills >= ~0.6 % of a 70 deg 16:9 frame (level.sightline needs 0.2 %)
        he = sorted(tcomp["Collider"]["half_extents"])
        d_max = max(2.5, math.sqrt(4.0 * he[1] * he[2] / 0.021))
        d = math.dist(cam, tgt)
        if d > d_max:
            cam = [round(tgt[k] + (cam[k] - tgt[k]) * d_max / d, 3) if k != 1 else cam[1] for k in range(3)]
        views.append({"id": f"View{i}", "components": {"Transform": {"position": cam, "rotation_euler_deg": _aim(cam, tgt)},
                                                      "Camera": {"fov_deg": 70.0, "primary": False}}})
        if arch == "interior" and i < n - 1:  # corridor to the next room
            L = round(rng.uniform(3.0, 5.0), 1)
            cz = back - L / 2
            ents += _solid(f"C{i}Floor", (0, -0.1, cz), (2.4, 0.2, L), mat_paths["floor"], cast=False)
            ents += _solid(f"C{i}Ceiling", (0, H + 0.1, cz), (2.4, 0.2, L), mat_paths["wall"], cast=False)
            for s, sx in (("L", -1.3), ("R", 1.3)):
                ents += _solid(f"C{i}Wall{s}", (sx, H / 2, cz), (0.2, H, L), mat_paths["wall"])
            ents.append({"id": f"C{i}Light", "components": {"Transform": {"position": [0, H - 0.4, round(cz, 3)]},
                         "PointLight": {"color": mood["light"], "intensity_lumens": round(1500 * mood["lumens"], 1), "radius": L + 3}}})
            back -= L
        z_front = back - (0.0 if arch == "interior" else 2.0)
    if arch == "exterior":
        depth = -z_front + 10
        ents += _solid("Ground", (0, -0.25, -depth / 2 + 5), (240.0, 0.5, depth + 160.0), mat_paths["ground"], cast=False)
        ents.append({"id": "Sun", "components": {"Transform": {"position": [0, 20, 0], "rotation_euler_deg": [-40.0, 30.0, 0.0]},
                     "DirectionalLight": {"color": [1.0, 0.95, 0.88], "intensity_lux": 95000.0 * mood["lumens"],
                                          "shadow_max_distance": 80.0}}})
        ents.append({"id": "Sky", "components": {"SkyAtmosphere": {"dynamic_sky": True, "time_of_day_h": mood["time_of_day_h"]}}})
        if mood["weather"] != "clear":
            w = {"fog": {"fog": 0.8}, "wind": {"wind": 0.8}, "rain": {"rain": 0.8, "wind": 0.3, "fog": 0.2}}[mood["weather"]]
            ents.append({"id": "WeatherState", "components": {"Weather": dict({"state": mood["weather"], "intensity": 0.8,
                                                                                "transition_s": 0.0}, **w)}})
    else:  # interior: no sun; the environment light only fills the shadows (darker moods lower it)
        ents.append({"id": "Sky", "components": {"SkyAtmosphere": {"ibl_intensity": mood["ibl"], "sky_intensity": mood["ibl"]}}})
    first = zones[0]
    player_pos = [0.0, 1.6, round(-first["size"][1] * 0.15, 3)]
    ents.append({"id": "Player", "components": {
        "Transform": {"position": player_pos, "rotation_euler_deg": [0.0, 0.0, 0.0]},
        "Camera": {"fov_deg": 70.0, "near_plane": 0.05, "far_plane": 300.0, "primary": True},
        "CharacterController": {"radius": 0.3, "height": 1.75, "max_slope_deg": 40.0, "step_height": 0.3, "eye_height": 1.6},
        "Interactor": {"enabled": True, "reach_m": 2.5, "grab_mode": "spring"},
        "AudioListener": {"active": True, "acoustics": True},
        "ScriptComponent": {"module_path": "scripts/fp_interact.ts", "props_json": "{}", "enabled": True}}})
    ppv = {"bloom_enabled": True, "bloom_intensity": 0.15, "taa_enabled": True, "exposure_ev": mood["exposure_ev"],
           "gtao_radius": 0.8, "gtao_intensity": 1.0}
    if mood["fog"] > 0:
        ppv.update({"volumetric_fog_enabled": True, "fog_density": mood["fog"]})
    ents.append({"id": "Systems", "components": {"PostProcessVolume": ppv}})
    ents += views
    return {"name": _slug(hints.get("name", brief["title"])), "title": brief["title"], "archetype": arch, "hints": hints,
            "guessed": guessed, "mood": mood, "palette": pal, "zones": zones, "objectives": targets,
            "materials": {mat_paths[k]: v for k, v in mats.items()}, "entities": ents,
            "views": [v["id"] for v in views], "player": "Player"}
