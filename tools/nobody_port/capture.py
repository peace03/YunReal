"""A recorded run of the MIT web demo: meta.json (every WebGPU object made), log.json (every call), data/ (bytes uploaded), res/ (final contents).
Object numbers change from run to run, so buffers and textures are found by the shader variable they were bound to."""
from __future__ import annotations

import collections
import json
import re
from pathlib import Path

import numpy as np

VARIABLE = re.compile(r"@group\((\d+)\)\s*@binding\((\d+)\)\s*var(?:<[^>]*>)?\s*(\w+)")


class Capture:
    def __init__(self, folder):
        self.dir = Path(folder)
        self.objects = {x[0]: x for x in json.loads((self.dir / "meta.json").read_text(encoding="utf-8"))}
        self.uses, self.uploads = collections.defaultdict(set), collections.defaultdict(list)
        modules = {i: x[2] for i, x in self.objects.items() if x[1] == "module"}
        names = {i: {(int(a), int(b)): n for a, b, n in VARIABLE.findall(q["code"])} for i, q in modules.items()}
        pipeline, seen = {}, set()
        for x in json.loads((self.dir / "log.json").read_text(encoding="utf-8")):
            if x[0] == "pipe":
                pipeline[x[1]] = x[2]
            elif x[0] == "wb":  # buffer, byte offset, data
                self.uploads[x[1]].append((x[2], x[3]))
            elif x[0] == "wt":  # texture, mip, origin, data, layout, size
                self.uploads[x[1]].append((x[2], x[3], x[4], x[6][:2] if isinstance(x[6], list) else x[6]))
            elif x[0] == "bg" and x[3] is not None:
                key = (pipeline.get(x[1]), x[2], x[3])
                if key in seen or key[0] not in self.objects or x[3] not in self.objects:  # the last ones may be younger than the object list
                    continue
                seen.add(key)
                q = self.objects[key[0]][2]
                shaders = {q[s]["module"] for s in ("compute", "vertex", "fragment") if q.get(s) and q[s].get("module")}
                for e in self.objects[x[3]][2]["e"]:
                    if not isinstance(e[1], int) or e[1] not in self.objects:
                        continue
                    o = self.objects[e[1]]
                    target = o[2]["tex"] if o[1] == "view" else e[1]
                    for m in shaders:
                        n = names[m].get((x[2], e[0]))
                        if n:
                            self.uses[target].add((modules[m].get("label"), n))

    def size(self, i):
        return self.objects[i][2].get("size")

    def find(self, module, variable, number=None, size=None):
        """Object ids bound to a variable of a shader module, in the order they were made."""
        ids = sorted(i for i, u in self.uses.items() if (module, variable) in u and (size is None or self.size(i) == size))
        if number is None:
            assert len(ids) == 1, (module, variable, [(i, self.size(i)) for i in ids])
            return ids[0]
        return ids[number]

    def res(self, i, t):
        return np.fromfile(self.dir / f"res/{i}_0.bin", t)

    def data(self, i, t):
        return np.fromfile(self.dir / f"data/{i}.bin", t)

    def first(self, i, t, offset=0):
        """What was written to a buffer first at a byte offset."""
        return self.data(next(u[1] for u in self.uploads[i] if u[0] == offset), t)

    def slices(self, i, t):
        """Texture put together from the uploads of whole rows of its base level: (layers, height, width, channels)."""
        w, h, d = (self.size(i) + [1, 1])[:3]
        rows = sorted({(u[1] or [0, 0, 0])[1]: u[2] for u in self.uploads[i] if u[0] == 0}.items())
        return np.concatenate([self.data(k, t).reshape(d, -1, w, 4) for _, k in rows], 1)

    def files(self, size):
        return [int(p.stem) for p in sorted((self.dir / "data").glob("*.bin"), key=lambda p: int(p.stem)) if p.stat().st_size == size]
