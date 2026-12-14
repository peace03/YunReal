# CPU silhouette preview of tree GLBs (orthographic side view, alpha-tested point splats):
#   python -P tools/preview_tree.py out.png a.glb [b.glb ...]   prints canopy coverage per mesh.
import json, os, struct, sys
import numpy as np
from PIL import Image

def load_glb(path):
    b = open(path, "rb").read()
    jl = struct.unpack_from("<I", b, 12)[0]
    j = json.loads(b[20:20 + jl]); blob = b[20 + jl + 8:]
    def acc(i):
        a = j["accessors"][i]; bv = j["bufferViews"][a["bufferView"]]
        dt = {5126: np.float32, 5125: np.uint32, 5121: np.uint8}[a["componentType"]]
        nc = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
        return np.frombuffer(blob, dt, a["count"] * nc, bv["byteOffset"]).reshape(a["count"], nc)
    out = []
    for p in j["meshes"][0]["primitives"]:
        m = j["materials"][p["material"]]
        tex = os.path.join(os.path.dirname(path), j["images"][m["pbrMetallicRoughness"]["baseColorTexture"]["index"]]["uri"])
        out.append((acc(p["attributes"]["POSITION"]), acc(p["attributes"]["TEXCOORD_0"]), acc(p["indices"])[:, 0], tex, m.get("alphaMode") == "MASK"))
    return out

def render(path, W=360, H=600, world_h=21.0, spp=10):
    img = np.full((H, W, 3), 235, np.uint8)
    rng = np.random.default_rng(0)
    for pos, uv, idx, tex, masked in load_glb(path):
        t = np.asarray(Image.open(tex).convert("RGBA").resize((512, 512)))
        tri = idx.reshape(-1, 3)
        r1 = np.sqrt(rng.random((len(tri), spp, 1))); r2 = rng.random((len(tri), spp, 1))
        w0, w1, w2 = 1 - r1, r1 * (1 - r2), r1 * r2
        P = w0 * pos[tri[:, 0]][:, None] + w1 * pos[tri[:, 1]][:, None] + w2 * pos[tri[:, 2]][:, None]
        U = w0 * uv[tri[:, 0]][:, None] + w1 * uv[tri[:, 1]][:, None] + w2 * uv[tri[:, 2]][:, None]
        P = P.reshape(-1, 3); U = U.reshape(-1, 2)
        tx = (np.mod(U[:, 0], 1) * 511).astype(int); ty = (np.mod(U[:, 1], 1) * 511).astype(int)
        c = t[ty, tx]
        keep = c[:, 3] > 115 if masked else np.ones(len(c), bool)
        x = (P[:, 0] / world_h * H + W / 2).astype(int); y = (H - 1 - P[:, 1] / world_h * H).astype(int)
        ok = keep & (x >= 0) & (x < W) & (y >= 0) & (y < H)
        order = np.argsort(P[ok, 2])
        img[y[ok][order], x[ok][order]] = c[ok][order][:, :3]
    cov = float((np.abs(img.astype(int) - 235).sum(2) > 0).mean())
    return img, cov

if __name__ == "__main__":
    tiles = []
    for p in sys.argv[2:]:
        im, cov = render(p); print(os.path.basename(p), f"coverage {cov:.3f}"); tiles.append(im)
    Image.fromarray(np.concatenate(tiles, 1)).save(sys.argv[1])
