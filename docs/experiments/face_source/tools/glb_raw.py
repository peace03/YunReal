"""skyline_android.glb -> raw mesh for dump_j4b. python -I glb_raw.py in.glb out.bin"""
import json, struct, sys
import numpy as np
b = open(sys.argv[1], "rb").read()
n = struct.unpack("<I", b[12:16])[0]
g = json.loads(b[20:20 + n]); data = b[20 + n + 8:]
def acc(i):
    a = g["accessors"][i]; v = g["bufferViews"][a["bufferView"]]
    dt = {5126: "<f4", 5125: "<u4", 5123: "<u2", 5121: "u1"}[a["componentType"]]
    k = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a["type"]]
    assert v.get("byteStride", 0) in (0, k * np.dtype(dt).itemsize)
    x = np.frombuffer(data, dt, a["count"] * k, v.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, k)
    if a.get("normalized"): x = x / np.iinfo(x.dtype).max
    return x
pr = g["meshes"][0]["primitives"]; assert len(pr) == 1
at = pr[0]["attributes"]; sk = g["skins"][0]
head = [g["nodes"][j]["name"] for j in sk["joints"]].index("head")
w = (acc(at["WEIGHTS_0"]) * (acc(at["JOINTS_0"]) == head)).sum(1).astype("<f4")
hj = np.linalg.inv(acc(sk["inverseBindMatrices"])[head].reshape(4, 4).T)[:3, 3].astype("<f4")
p, nr, idx = acc(at["POSITION"]), acc(at["NORMAL"]), acc(pr[0]["indices"]).ravel().astype("<u4")
with open(sys.argv[2], "wb") as f:
    f.write(struct.pack("<II", len(p), len(idx)))
    for a in (p, nr, idx, w, hj): f.write(a.tobytes())
print(len(p), len(idx) // 3, "head joint", hj)
