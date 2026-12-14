# Path C asset fetcher: downloads the CC0 Poly Haven assets this scene uses into scene_c/_dl/
# (git-ignored), checks Poly Haven's md5 and the sha256 recorded in assets.lock.json.
#   python fetch_assets.py            download missing files, verify all
#   python fetch_assets.py --relock   rewrite assets.lock.json from the current API answers
# Only public, CC0 assets (https://polyhaven.com/license). Nothing is uploaded anywhere.
import hashlib
import json
import os
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(ROOT, "_dl")
LOCK = os.path.join(ROOT, "assets.lock.json")
API = "https://api.polyhaven.com"
UA = {"User-Agent": "yunreal-prompt-to-scene-c/1.0"}

# (asset id, kind, resolution, [map keys]); models come as glTF (+ extra maps by key)
MODELS = [
    ("fir_tree_01", "2k", ["twig_alpha"]),
    ("fern_02", "2k", ["Alpha"]),
    ("shrub_04", "2k", ["Alpha", "alpha"]),
    ("rock_moss_set_01", "1k", []),
    ("tree_stump_01", "1k", []),
]
TEXTURES = [
    ("forrest_ground_01", "2k"),
    ("gravel", "2k"),
    ("mossy_rock", "2k"),
    ("mud_forest", "2k"),
    ("weathered_plank_siding", "2k"),
    ("corrugated_iron_02", "2k"),
]
TEX_MAPS = {"Diffuse": "jpg", "nor_gl": "jpg", "arm": "jpg", "Displacement": "png"}


def get_json(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r:
        return json.loads(r.read().decode("utf-8"))


def file_entries():
    """[(relative path, url, md5, size)] from the Poly Haven files API."""
    out = []
    for asset, res, extra in MODELS:
        f = get_json(f"{API}/files/{asset}")
        g = f["gltf"][res]["gltf"]
        base = f"{asset}/"
        out.append((base + os.path.basename(g["url"]), g["url"], g["md5"], g["size"]))
        for rel, inc in g["include"].items():
            out.append((base + rel, inc["url"], inc["md5"], inc["size"]))
        for key in extra:
            if key in f and res in f[key]:
                fmt = "png" if "png" in f[key][res] else "jpg"
                e = f[key][res][fmt]
                out.append((base + "textures/" + os.path.basename(e["url"]), e["url"], e["md5"], e["size"]))
    for asset, res in TEXTURES:
        f = get_json(f"{API}/files/{asset}")
        for key, fmt in TEX_MAPS.items():
            e = f[key][res][fmt]
            out.append((f"{asset}/" + os.path.basename(e["url"]), e["url"], e["md5"], e["size"]))
    return out


def digest(path, algo):
    h = hashlib.new(algo)
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + ".part"
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=120) as r, open(tmp, "wb") as fh:
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            fh.write(chunk)
    os.replace(tmp, dst)


def main():
    relock = "--relock" in sys.argv or not os.path.exists(LOCK)
    if relock:
        entries = [{"path": p, "url": u, "md5": m, "size": s} for p, u, m, s in file_entries()]
    else:
        with open(LOCK, encoding="utf-8") as fh:
            entries = json.load(fh)["files"]
    total = 0
    for e in entries:
        dst = os.path.join(DL, e["path"])
        if not (os.path.exists(dst) and os.path.getsize(dst) == e["size"]):
            print("get", e["path"], f"{e['size'] / 1e6:.1f} MB", flush=True)
            download(e["url"], dst)
        if digest(dst, "md5") != e["md5"]:
            sys.exit(f"md5 mismatch: {e['path']}")
        sha = digest(dst, "sha256")
        if not relock and e.get("sha256") not in (None, sha):
            sys.exit(f"sha256 mismatch: {e['path']}")
        e["sha256"] = sha
        total += e["size"]
    if relock:
        lock = {"source": "Poly Haven (https://polyhaven.com), all assets CC0 1.0",
                "license_url": "https://polyhaven.com/license", "files": entries}
        with open(LOCK, "w", encoding="utf-8", newline="\n") as fh:
            json.dump(lock, fh, indent=1)
    print(f"ok: {len(entries)} files, {total / 1e6:.1f} MB in _dl/")


if __name__ == "__main__":
    main()
