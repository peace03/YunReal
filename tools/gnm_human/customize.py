"""Builds an original virtual person (.yhuman) from parameters: no photograph is read.

usage: python -P customize.py <presets.json> <preset name> --models <dir> --nobody <checkout> --work <dir> [--surface <dir>] [--pool]

<dir> of --models holds gnm-v4/ (v4_0/gnm_head.npz, sampler/*_decoder_model.npz) and mhr-v1.2.2/ (release zips).
--nobody is a checkout of EddizEge/nobody (MIT) at 285b40c; --pool also rewrites the shared pool of the GNM topology.
--surface holds hm08_base.obj and the skin diffuse maps the presets name (CC0, see assets/third_party/makehuman); without it
the person keeps the purely procedural skin colour.

Identity and mouth shape come from the semantic decoders of google/GNM (Apache-2.0). The surface layer starts from
adam58.yhuman (Nobody, MIT); its regional skin statistics are replaced by the design values of skin_stats.py.
Besides the entries of a Nobody person the file gets:
  mouth_open_shift  float32 (shape vertices, 3)  m, added to the skin at mouth_open = 1
  extra_positions / extra_shift / extra_normals (N, 3), extra_material (N, 4: linear albedo, gloss), extra_indices (T, 3)
  teeth, gums, tongue, body and clothes, drawn by the extra-mesh pass
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
from scipy import ndimage

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ASSETS = ROOT / "assets/third_party/nobody"
sys.path.insert(0, str(HERE))
import body  # noqa: E402
import gnm  # noqa: E402
import yrnb  # noqa: E402
import yhuman  # noqa: E402

GENDERS = ("female", "male")
ETHNICITIES = ("middle_eastern", "asian", "white", "black")
EYE_RADIUS = 0.0118  # m, of the renderer's eyeball with its cornea
EXPRESSIONS = {"surprise": 0, "funneler": 9, "happy": 5, "tongue_center": 19}


def decode(path, latent, condition):
    """The MLP of the GNM semantic sampler (gnm/shape/semantic_sampler.py)."""
    d = np.load(path, allow_pickle=False)
    x = np.r_[latent, condition].astype(np.float32)
    for i, activation in enumerate(d["activations"]):
        x = x @ d[f"kernel_{i}"] + d[f"bias_{i}"]
        if str(activation) == "relu":
            x = np.maximum(x, 0)
    return x


def identity_of(models, preset):
    rng = np.random.default_rng(preset["seed"])
    cond = np.zeros(6, np.float32)
    cond[GENDERS.index(preset["gender"])] = 1
    cond[2 + ETHNICITIES.index(preset["ethnicity"])] = 1
    z = rng.normal(size=64) * preset.get("variety", 0.8)
    return decode(models / "gnm-v4/sampler/identity_decoder_model.npz", z, cond)


def mouth_of(models, preset):
    """Expression coefficients of the open mouth: decoded classes, scaled."""
    out = np.zeros(383, np.float32)
    for name, weight in preset["mouth"].items():
        cond = np.zeros(20, np.float32)
        cond[EXPRESSIONS[name]] = 1
        out += weight * decode(models / "gnm-v4/sampler/expression_decoder_model.npz", np.zeros(64), cond)
    return out


def frame_of(head, pool):
    """Similarity GNM (m) -> renderer frame (m), recovered from the pool's neutral cage."""
    a, b = head.v[head.skin_ids].astype(float), pool["base_cage"].astype(float)
    ca, cb = a.mean(0), b.mean(0)
    u, _, vt = np.linalg.svd((b - cb).T @ (a - ca))
    r = u @ np.diag([1, 1, np.sign(np.linalg.det(u @ vt))]) @ vt
    k = np.trace(r.T @ ((b - cb).T @ (a - ca))) / ((a - ca) ** 2).sum()
    t = cb - k * r @ ca
    assert np.abs(k * a @ r.T + t - b).max() < 1e-4, "the pool is not of this GNM topology"
    return k, r, t


def layout_of(pool, path):
    """uv.npz as pack_gnm reads it, from the pool itself."""
    k, r, t = frame_of(gnm.Head(layout_of.model), pool)
    uq, q = pool["cage_uv_quads"].astype(int), pool["cage_quads"].astype(int)
    weld = np.zeros(len(pool["cage_uvs"]), int)
    weld[uq.reshape(-1)] = q.reshape(-1)
    np.savez(path, uv=pool["cage_uvs"].astype(float) / 65535, uv_quads=uq, weld=weld, scale=k, turn=r, move=1e3 * t)
    return k, r, t


def sphere(p):
    """Centre of the sphere through the points (least squares)."""
    a = np.c_[2 * p, np.ones(len(p))]
    c = np.linalg.lstsq(a, (p ** 2).sum(1), rcond=None)[0]
    return c[:3], np.sqrt(c[3] + (c[:3] ** 2).sum())


def run(script, *args):
    subprocess.run([sys.executable, "-P", str(HERE / script), *map(str, args)], check=True, stdin=subprocess.DEVNULL)


def age_marks(source, skin, preset):
    """The marks of age of the source person (a man of 58) that skin_stats.py does not replace, at the preset's strength: the
    atoms and tables of the skin round the eyes (named `ear_*` for historical reasons), the fine crinkle and the rough neck."""
    face, neck = preset["age_marks"], preset["neck_marks"]
    old = yrnb.read(source)
    for name in ("ear_relief_atoms", "ear_colour_atoms"):
        atoms = old[name].view(np.float32).copy()
        atoms[:, 6:8] *= face  # amplitudes
        skin[name] = atoms.view(np.uint32)
    table = old["ear_map"].view(np.float32).copy().reshape(-1)
    table[:384 * 4:4] *= face  # depth of the fine wrinkles round the eyes
    table[3458 * 4:(3458 + 384) * 4:4] *= face
    skin["ear_map"] = table.view(np.uint32).reshape(old["ear_map"].shape)
    colours = skin["skin_colour_fields"].view(np.float16).copy()
    colours[0, ..., 1] *= 0.3 + 0.7 * face  # crinkle
    colours[1, ..., 3] *= neck
    # Colour patches measured on him: keep `mottle` of their difference from the local mean.
    mottle = preset["mottle"]
    for layer in (1, 4):
        for c in (0, 1):
            even(colours[layer, ..., c], mottle, 20)
    skin["skin_colour_fields"] = colours.view(np.uint16)
    grids = skin["learned_grids"].view(np.float16).copy()
    for c in (0, 1):
        even(grids[0, ..., c], mottle, 5)
    skin["learned_grids"] = grids.view(np.uint16)
    fields = skin["skin_fields"].view(np.float16).copy()
    fields[6:8, ..., :2] *= preset["gloss"]  # gloss and oil film
    skin["skin_fields"] = fields.view(np.uint16)


def even(a, keep, sigma):
    """Keeps the share `keep` of what differs from the blurred map (in place)."""
    flat = ndimage.gaussian_filter(np.nan_to_num(a.astype(np.float32)), sigma)
    a[...] = flat + keep * (np.nan_to_num(a.astype(np.float32)) - flat)


def person_settings(preset):
    """The 84 words of PersonSettings. `portrait_marks` 0 switches the constants of the 58-year-old off."""
    words = np.zeros(84, np.float32)
    words[0] = np.array([preset["seed"] * 2654435761 % 2**32], np.uint32).view(np.float32)[0]
    words[4:12] = [1.4, 1.1, 1.939394, 1.0, 0.03348, 0.135125, 0.6, 0.45]
    words[12:20] = [0.06, 0.02, 3.0, 0.8, 0.1, 0.7, 0.65, 0.6]
    words[20:24] = [0.0, 0.2, 1.0, 0.0]  # portrait_marks, jaw_fold, ear_glow, shirt (the shirt is a mesh, not paint)
    fold = preset["lid_fold_mm"] * np.array([0.6, 0.8, 0.95, 1.0, 1.0, 0.95, 0.85, 0.7])
    words[56:72] = np.r_[fold, fold]
    words[72:76] = [preset["lid_line"], 0.4, 0.4, 0.3]
    words[80:84] = 1.0
    return words.view(np.uint32).reshape(-1, 4)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("presets", type=Path)
    p.add_argument("name")
    p.add_argument("--models", type=Path, required=True)
    p.add_argument("--nobody", type=Path, required=True)
    p.add_argument("--work", type=Path, required=True)
    p.add_argument("--surface", type=Path)
    p.add_argument("--pool", action="store_true")
    a = p.parse_args()
    preset = json.loads(a.presets.read_text(encoding="utf-8"))[a.name]
    work = a.work / a.name
    work.mkdir(parents=True, exist_ok=True)
    model = a.models / "gnm-v4/v4_0/gnm_head.npz"
    gnm_pool, human_pool, source = ASSETS / "gnm_pool.yhpool", ASSETS / "human_pool.yhpool", ASSETS / "adam58.yhuman"

    head = gnm.Head(model)
    layout_of.model = model
    pool = yrnb.read(gnm_pool)
    k, r, t = layout_of(pool, work / "uv.npz")
    shape = head.v + np.tensordot(identity_of(a.models, preset).astype(float), head.identity, 1)
    opened = np.tensordot(mouth_of(a.models, preset).astype(float), head.expression, 1)
    place = lambda v: k * v @ r.T + t  # noqa: E731

    levels = head.levels(2)
    fine, shift = shape[head.skin_ids], opened[head.skin_ids]
    x0 = fine
    for level in levels:
        fine, shift = level.carry(fine), level.carry(shift)
    eyes = []
    for side in ("left", "right"):
        c, radius = sphere(shape[head.groups[side + "_eye"] & head.groups["scleras"]])
        # The renderer's eyeball is smaller than GNM's (11.6 against 14.5 mm): move it forward so that the cornea stays put.
        eyes.append((c + [0, 0, radius - EYE_RADIUS], EYE_RADIUS))
    np.savez(work / "refined.npz", x=fine, x0=x0, scale=1.0, eyes=np.array([[*c, rad] for c, rad in eyes]))
    centres = {side: (1e3 * place(c)).tolist() for side, (c, _) in zip(("left", "right"), eyes)}
    (work / "eyes.json").write_text(json.dumps(centres), encoding="utf-8")

    run("skin_stats.py", model, HERE / "data/mp_gnm.json", work / "uv.npz", work / "refined.npz", source, work / "skin.npz", work / "cells.npz")
    if a.pool:
        run("pack_gnm.py", "pool", model, work / "uv.npz", work / "refined.npz", human_pool, work / "pool.yhpool", "--skin", work / "cells.npz")
        gnm_pool.write_bytes((work / "pool.yhpool").read_bytes())

    # Skin tone, head pose and person settings travel with the skin tables.
    uv = pool["cage_uvs"].astype(float) / 65535
    tone = yrnb.read(source)["skin_settings"].view(np.float32).copy()
    tone[4, 1] *= preset["melanin"]
    tone[4, 2] *= preset["blood"]
    tone[3, 2] *= preset["stubble"]
    with np.load(work / "skin.npz") as z:
        skin = dict(z)
    skin["skin_settings"] = tone.view(np.uint32)
    if preset.get("smooth"):  # no wrinkle network and no blemishes: the tables of the man of 58 are emptied
        old = yrnb.read(source)
        skin.update({name: np.zeros_like(old[name]) for name in (
            "crease_grid", "spot_grid", "groove_strokes", "dictionary_strokes", "relief_atoms", "colour_atoms")})
    age_marks(source, skin, preset)
    skin["head_pose"] = np.eye(4, dtype=np.float32).view(np.uint32)
    np.savez(work / "skin.npz", **skin)
    np.savez(work / "settings.npz", person_settings=person_settings(preset))

    pack = ["person", model, work / "uv.npz", work / "refined.npz", human_pool, source, gnm_pool]
    extra = ["--skin", work / "skin.npz", "--settings", work / "settings.npz", "--name", a.name]
    run("pack_gnm.py", *pack, work / "first.yhuman", *extra)

    import eye_parts  # noqa: E402
    eye_parts.IRIS_TINT = tuple(preset["iris"])
    eye_parts.main(str(gnm_pool), str(work / "first.yhuman"), str(source), str(human_pool), str(work / "eyes.json"),
                   str(a.nobody / "src/goz/kapak.ts"), str(work / "eyes"), str(work / "eyes.npz"))
    (work / "preset.json").write_text(json.dumps(preset), encoding="utf-8")
    run("groom.py", model, work, gnm_pool, work / "first.yhuman", work / "preset.json", work / "hair.npz")
    final = work / "packed.yhuman"
    run("pack_gnm.py", *pack, final, "--eyes", work / "eyes.npz", "--hair", work / "hair.npz", *extra)

    # Mouth shift, teeth, tongue and body.
    mouth = body.oral(head, shape, opened, place)
    figure = body.figure(a.models / "mhr-v1.2.2", preset, place(shape[head.skin_ids]), head, place(np.array([c for c, _ in eyes])))
    entries = body.joined(mouth, *figure)
    entries["mouth_open_shift"] = (k * shift @ r.T).astype(np.float32)
    albedo = None
    if a.surface and preset.get("skin"):
        run("surface.py", model, HERE / "data/mp_gnm.json", a.surface / "hm08_base.obj", a.surface / preset["skin"], gnm_pool,
            work / "albedo.npy")
        albedo = np.load(work / "albedo.npy")
        linear = (albedo[..., :3] / 255.0) ** 2.2 * preset.get("skin_tone", [1.0, 1.0, 1.0])
        albedo[..., :3] = np.round(255 * np.clip(linear, 0, 1) ** (1 / 2.2))
    old, w = yhuman.Container(final), yhuman.Writer()
    for entry in old.head["entries"]:
        # a compact person takes the skin cells of the pool
        if entry["name"] not in entries and entry["name"] not in ("follicles", "cell_tiles"):
            w.copy(old, entry["name"], entry["section"])
    for name, value in entries.items():
        w.put(name, value, "shape")
    if albedo is not None:
        w.put("yr_albedo", albedo[None], "shape", "paeth")
    header = {key: value for key, value in old.head.items() if key != "entries"}
    header["maps"] = "compact"
    header["person"] = {"name": a.name, "age": preset["age"],
                        "source": "parametric: google/GNM (Apache-2.0), Nobody surface layer (MIT), Meta MHR (Apache-2.0)"}
    w.write(ASSETS / f"{a.name}.yhuman", yhuman.HUMAN_MAGIC, header)


if __name__ == "__main__":
    main()
