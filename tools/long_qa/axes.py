"""Pure judgement of the long-horizon QA gate (no engine needed): state, physics, action and image checks.

Every check returns a list of (ok, code, detail) rows so the caller can count, report and chart them.
"""
from __future__ import annotations

import math

import numpy as np

AXES = ("visual", "consistency", "physics", "action")


def vec_finite(v):
    return isinstance(v, list) and all(isinstance(x, (int, float)) and math.isfinite(x) for x in v)


def quat_from_euler_yxz(deg):
    x, y, z = (math.radians(a) / 2 for a in deg)
    cx, sx, cy, sy, cz, sz = math.cos(x), math.sin(x), math.cos(y), math.sin(y), math.cos(z), math.sin(z)
    # q = qy * qx * qz (the engine's euler order)
    a = (cy * cx, cy * sx, sy * cx, -sy * sx)  # w x y z of qy*qx
    return (a[0] * cz - a[3] * sz, a[1] * cz + a[2] * sz, a[2] * cz - a[1] * sz, a[3] * cz + a[0] * sz)


def angle_between_deg(a, b):
    dot = abs(sum(p * q for p, q in zip(quat_from_euler_yxz(a), quat_from_euler_yxz(b))))
    return math.degrees(2 * math.acos(min(1.0, dot)))


def yaw_delta_deg(a, b):
    """Signed yaw change a -> b from the forward vector, so it survives any euler representation."""
    def yaw(e):
        w, x, y, z = quat_from_euler_yxz(e)
        return math.degrees(math.atan2(2 * (x * z + w * y), 1 - 2 * (x * x + y * y)))
    return (yaw(b) - yaw(a) + 180.0) % 360.0 - 180.0


def snapshot(entities):
    """scene.inspect entities -> {id: state} with only what a player can observe."""
    out = {}
    for e in entities:
        c = e.get("components", {})
        t = c.get("Transform", {})
        rb = c.get("RigidBody")
        s = {"pos": t.get("position", [0, 0, 0]), "rot": t.get("rotation_euler_deg", [0, 0, 0]),
             "scale": t.get("scale", [1, 1, 1]),
             "dynamic": rb is not None and rb.get("motion_type", "dynamic") == "dynamic",
             "character": "CharacterController" in c}
        if "MeshRenderer" in c:
            s["visible"] = c["MeshRenderer"].get("visible", True)
        if "Interactable" in c:
            s["value"] = c["Interactable"].get("value", 0.0)
            s["done"] = c["Interactable"].get("done", False)
        out[e["id"]] = s
    return out


def dist(a, b):
    return math.sqrt(sum((p - q) ** 2 for p, q in zip(a, b)))


# ---- axis 2: consistency ----------------------------------------------------------------------

def compare_states(before, after, tol_pos=0.02, tol_rot=1.0, tol_value=0.03, label="state"):
    """Same entities, same placement, same interaction state."""
    rows = []
    missing = sorted(set(before) ^ set(after))
    rows.append((not missing, f"{label}_entity_set", f"added/removed: {missing[:5]}" if missing else "same"))
    bad_pos, bad_rot, bad_state = [], [], []
    for eid in sorted(set(before) & set(after)):
        a, b = before[eid], after[eid]
        if not (vec_finite(a["pos"]) and vec_finite(b["pos"])) or dist(a["pos"], b["pos"]) > tol_pos \
                or dist(a["scale"], b["scale"]) > 0.01:
            bad_pos.append(f"{eid} {a['pos']} -> {b['pos']}")
        elif angle_between_deg(a["rot"], b["rot"]) > tol_rot:
            bad_rot.append(f"{eid} {angle_between_deg(a['rot'], b['rot']):.1f}deg")
        if a.get("done") != b.get("done") or abs(a.get("value", 0) - b.get("value", 0)) > tol_value \
                or a.get("visible") != b.get("visible"):
            bad_state.append(f"{eid} value {a.get('value')} -> {b.get('value')}, done {a.get('done')} -> {b.get('done')}")
    rows.append((not bad_pos, f"{label}_placement", "; ".join(bad_pos[:4]) or "same"))
    rows.append((not bad_rot, f"{label}_orientation", "; ".join(bad_rot[:4]) or "same"))
    rows.append((not bad_state, f"{label}_interaction_state", "; ".join(bad_state[:4]) or "same"))
    return rows


# ---- axis 3: physics --------------------------------------------------------------------------

class PhysicsMonitor:
    """Accumulates the continuous run: one `sample` per few fixed steps, one verdict at the end."""

    def __init__(self, lo, hi, max_speed):
        self.lo, self.hi, self.max_speed = lo, hi, max_speed
        self.prev, self.first_bad, self.samples, self.steps = None, {}, 0, 0
        self.trace = []  # (seconds, max solver speed, lowest body y) for the chart

    def _bad(self, code, detail):
        self.first_bad.setdefault(code, f"t={self.steps / 60.0:.1f}s {detail}")

    def sample(self, state, stats, steps, dt):
        """state: snapshot(); stats: physics.stats; steps: fixed steps since the previous sample."""
        self.samples += 1
        self.steps += steps
        if stats.get("non_finite", 0):
            self._bad("non_finite", f"{stats['non_finite']} non-finite bodies")
        speed = stats.get("max_linear_speed", 0.0)
        if speed is None or not math.isfinite(speed):
            self._bad("non_finite", "speed is not finite")
            speed = 0.0
        elif speed > self.max_speed:
            self._bad("explosion", f"solver speed {speed:.1f} m/s > {self.max_speed}")
        lowest = None
        for eid, s in state.items():
            if not (s["dynamic"] or s["character"]):
                continue
            p = s["pos"]
            if not vec_finite(p):
                self._bad("non_finite", f"{eid} position {p}")
                continue
            lowest = p[1] if lowest is None else min(lowest, p[1])
            if p[1] < self.lo[1]:
                self._bad("tunneling", f"{eid} y={p[1]:.2f} below {self.lo[1]}")
            elif any(not self.lo[k] <= p[k] <= self.hi[k] for k in range(3)):
                self._bad("out_of_bounds", f"{eid} at {[round(x, 2) for x in p]}")
            old = self.prev.get(eid) if self.prev else None
            if old and steps and vec_finite(old["pos"]) and dist(old["pos"], p) / (steps * dt) > self.max_speed:
                self._bad("explosion", f"{eid} moved {dist(old['pos'], p):.2f} m in {steps * dt:.2f} s")
        self.prev = state
        self.trace.append((self.steps * dt, speed, lowest if lowest is not None else 0.0))

    def rows(self, min_seconds, dt):
        seconds = self.steps * dt
        rows = [(seconds >= min_seconds - 1e-6, "physics_duration", f"{seconds:.1f} s simulated, {self.samples} samples")]
        for code in ("non_finite", "explosion", "tunneling", "out_of_bounds"):
            rows.append((code not in self.first_bad, "physics_" + code, self.first_bad.get(code, "none")))
        return rows


# ---- axis 4: action control -------------------------------------------------------------------

def check_action(name, spec, before, after, events):
    """spec: {"expect": [...], "may_move": [...]}; anything dynamic not listed must stay put."""
    rows = []
    for ex in spec.get("expect", []):
        kind, eid = ex["kind"], ex.get("entity")
        if eid is not None and (eid not in before or eid not in after):
            rows.append((False, f"action_{name}", f"{eid} missing"))
            continue
        a, b = before.get(eid), after.get(eid)
        if kind == "moved":
            got = [b["pos"][k] - a["pos"][k] for k in range(3)]
            ok = dist(got, ex["delta"]) <= ex.get("tol", 0.2)
            detail = f"{eid} moved {[round(x, 2) for x in got]}, expected {ex['delta']} +-{ex.get('tol', 0.2)}"
        elif kind == "yaw":
            got = yaw_delta_deg(a["rot"], b["rot"])
            ok = abs((got - ex["delta_deg"] + 180) % 360 - 180) <= ex.get("tol", 2.0)
            detail = f"{eid} yaw {got:.1f}, expected {ex['delta_deg']}"
        elif kind == "displaced":
            got = dist(a["pos"], b["pos"])
            ok = ex.get("min", 0.0) <= got <= ex.get("max", 1e9)
            detail = f"{eid} displaced {got:.2f} m, expected [{ex.get('min', 0)}, {ex.get('max', 'inf')}]"
        elif kind == "value":
            got = b.get("value", 0.0)
            ok = ex.get("min", -1e9) <= got <= ex.get("max", 1e9)
            detail = f"{eid} value {got:.3f}, expected [{ex.get('min', '-inf')}, {ex.get('max', 'inf')}]"
        elif kind == "done":
            ok = b.get("done") == ex.get("equals", True)
            detail = f"{eid} done={b.get('done')}"
        elif kind == "event":
            ok = any(ev["kind"] == ex["event"] and (eid is None or ev["entity"] == eid) for ev in events)
            detail = f"event {ex['event']} {eid or ''}: got {sorted({(ev['kind'], ev['entity']) for ev in events})[:6]}"
        else:
            ok, detail = False, f"unknown expectation {kind}"
        rows.append((bool(ok), f"action_{name}", detail))
    moved = []
    may = set(spec.get("may_move", []))
    for eid in sorted(set(before) & set(after)):
        a, b = before[eid], after[eid]
        if (a["dynamic"] or a["character"]) and eid not in may and vec_finite(b["pos"]):
            if dist(a["pos"], b["pos"]) > spec.get("side_tol", 0.05):
                moved.append(f"{eid} {dist(a['pos'], b['pos']):.2f} m")
    rows.append((not moved, f"action_{name}_no_side_effect", "; ".join(moved[:4]) or "none"))
    return rows


# ---- axis 1: visual ---------------------------------------------------------------------------

def load_rgb(path):
    from PIL import Image
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def blocks(a, size):
    h, w = a.shape[0] // size * size, a.shape[1] // size * size
    return a[:h, :w].reshape(h // size, size, w // size, size, -1).swapaxes(1, 2).reshape(h // size, w // size, size * size, -1)


def frame_stats(img):
    luma = img @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    tiles = blocks(img, 32)
    # Dead tiles: one flat colour that is also extreme (zeroed, saturated or a solid fill). A flat grey
    # wall seen up close is normal and is not counted.
    colour = tiles.mean(axis=2)
    extreme = (colour.max(axis=2) <= 4) | (colour.min(axis=2) >= 250) | (colour.max(axis=2) - colour.min(axis=2) >= 200)
    dead = (tiles.std(axis=2).max(axis=2) < 0.5) & extreme
    magenta = (img[..., 0] > 250) & (img[..., 2] > 250) & (img[..., 1] < 10)
    grain = np.abs(np.diff(luma, axis=1))
    return {"mean_luma": float(luma.mean() / 255), "black_frac": float((luma <= 4).mean()),
            "white_frac": float((img.min(axis=2) >= 250).mean()), "dead_tile_frac": float(dead.mean()),
            "magenta_frac": float(magenta.mean()),
            "grain_tile_frac": float((blocks(grain[..., None], 32).mean(axis=2)[..., 0] > 40).mean())}


def block_diff(a, b, size=16):
    """Per-block mean colour difference (0-255): insensitive to TAA / denoiser grain, sensitive to content."""
    d = np.abs(blocks(a, size).mean(axis=2) - blocks(b, size).mean(axis=2)).mean(axis=2)
    return float(d.mean()), float((d > 24).mean())


def check_frame(img, ref, label, limits):
    """Health of one frame; `ref` (stats of the same camera at t=0, or None) catches new damage."""
    s = frame_stats(img)
    rows = []

    def limit(key, code):
        bound = limits[key]
        if ref is not None:
            bound = max(bound, ref[key] + limits.get(key + "_growth", 0.0)) if key != "mean_luma" else bound
        rows.append((s[key] <= bound, f"visual_{code}", f"{label}: {key}={s[key]:.4f} limit {bound:.4f}"))

    limit("black_frac", "black")
    limit("white_frac", "clipping")
    limit("dead_tile_frac", "dead_tiles")
    limit("magenta_frac", "magenta")
    limit("grain_tile_frac", "garbage")
    rows.append((s["mean_luma"] >= limits["min_luma"], "visual_black_frame", f"{label}: mean luma {s['mean_luma']:.4f}"))
    return rows, s


def check_stability(img, ref_img, label, limits, code="visual_stability"):
    mean, changed = block_diff(ref_img, img)
    ok = mean <= limits["max_block_diff"] and changed <= limits["max_changed_blocks"]
    return (ok, code, f"{label}: block diff mean {mean:.2f} (<= {limits['max_block_diff']}), "
                      f"changed blocks {changed:.4f} (<= {limits['max_changed_blocks']})"), mean, changed


DEFAULT_LIMITS = {"black_frac": 0.30, "black_frac_growth": 0.05, "white_frac": 0.02, "white_frac_growth": 0.01,
                  "dead_tile_frac": 0.02, "dead_tile_frac_growth": 0.02, "magenta_frac": 0.002,
                  "grain_tile_frac": 0.02, "grain_tile_frac_growth": 0.02, "min_luma": 0.02,
                  "max_block_diff": 3.0, "max_changed_blocks": 0.01}


def verdict(rows):
    """[(ok, code, detail)] -> per-axis score 0-100 and the failures."""
    out = {}
    for axis in AXES:
        mine = [r for r in rows if r[1].startswith(axis)]
        fails = [{"code": c, "detail": d} for ok, c, d in mine if not ok]
        out[axis] = {"checks": len(mine), "failed": len(fails),
                     "score": round(100.0 * (len(mine) - len(fails)) / len(mine), 2) if mine else 0.0,
                     "pass": bool(mine) and not fails, "failures": fails}
    return out


def self_test():
    e = lambda i, p, **c: {"id": i, "components": {"Transform": {"position": p}, **c}}
    a = snapshot([e("Box", [0, 1, 0], RigidBody={}), e("P", [0, 1.6, 0], CharacterController={})])
    assert a["Box"]["dynamic"] and a["P"]["character"]
    assert all(ok for ok, _, _ in compare_states(a, a))
    b = snapshot([e("Box", [0.3, 1, 0], RigidBody={}), e("P", [0, 1.6, 0], CharacterController={})])
    assert not all(ok for ok, _, _ in compare_states(a, b))
    assert abs(yaw_delta_deg([0, 0, 0], [0, 90, 0]) - 90) < 1e-6 and abs(yaw_delta_deg([0, 170, 0], [0, -170, 0]) - 20) < 1e-6
    assert angle_between_deg([0, 180, 0], [180, 0, 180]) < 1e-4  # one orientation, two euler triples
    for pos, code in (([0, -3, 0], "physics_tunneling"), ([90, 1, 0], "physics_out_of_bounds"),
                      ([None, 1, 0], "physics_non_finite")):
        m = PhysicsMonitor([-10, -0.5, -10], [10, 10, 10], 20)
        m.sample(snapshot([e("Box", pos, RigidBody={})]), {}, 12, 1 / 60)
        assert [c for ok, c, _ in m.rows(0, 1 / 60) if not ok] == [code], (pos, m.first_bad)
    for stats, code in (({"non_finite": 1}, "physics_non_finite"), ({"max_linear_speed": 99}, "physics_explosion"),
                        ({"max_linear_speed": float("nan")}, "physics_non_finite")):
        m = PhysicsMonitor([-10, -1, -10], [10, 10, 10], 20)
        m.sample(a, stats, 12, 1 / 60)
        assert [c for ok, c, _ in m.rows(0, 1 / 60) if not ok] == [code]
    spec = {"expect": [{"kind": "moved", "entity": "Box", "delta": [0.3, 0, 0], "tol": 0.01}], "may_move": ["Box"]}
    assert all(ok for ok, _, _ in check_action("x", spec, a, b, []))
    assert not all(ok for ok, _, _ in check_action("x", {}, a, b, []))  # unlisted body moved
    img = np.full((256, 256, 3), 90, np.float32) + np.random.default_rng(1).integers(-6, 7, (256, 256, 1))
    lim = dict(DEFAULT_LIMITS)
    rows, ref = check_frame(img, None, "t0", lim)
    assert all(ok for ok, _, _ in rows), rows
    for bad, code in ((img * 0, "visual_black_frame"), (img + 255, "visual_clipping")):
        assert code in [c for ok, c, _ in check_frame(np.clip(bad, 0, 255), ref, "x", lim)[0] if not ok]
    fill = img.copy()
    fill[:96, :96] = (0, 255, 0)
    assert "visual_dead_tiles" in [c for ok, c, _ in check_frame(fill, ref, "x", lim)[0] if not ok]
    assert all(ok for ok, _, _ in check_frame(np.full_like(img, 120), None, "flat grey wall", lim)[0])
    noisy = img.copy()
    noisy[:128, :128] = np.random.default_rng(2).integers(0, 256, (128, 128, 3))
    assert "visual_garbage" in [c for ok, c, _ in check_frame(noisy, ref, "x", lim)[0] if not ok]
    assert check_stability(img, img, "s", lim)[0][0] and not check_stability(noisy, img, "s", lim)[0][0]
    v = verdict([(True, "visual_a", ""), (False, "physics_b", "boom")])
    assert v["visual"]["pass"] and not v["physics"]["pass"] and not v["action"]["pass"]  # no checks = not passed
    print("long_qa axes self-test OK")
