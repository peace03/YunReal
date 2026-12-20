# Item 204 (Phase D1-b): reads a NeDO checkpoint (PyTorch zip pickle) WITHOUT torch and writes the
# LearnedOptimizer weights as one flat little-endian float32 blob + a JSON manifest (name, shape,
# offset in floats). The blob is a local bench input only: the public weights may be non-commercial
# (trained on SMPL / VTO motions), so it is written OUTSIDE the work tree and never committed.
#   python -I docs/experiments/phase_d1b/tools/nedo_extract.py <checkpoint.pt> <out_dir>
import json
import os
import pickle
import struct
import sys
import zipfile

ORDER = [  # LearnedOptimizer(width=96, depth=1) parameters used by inference, in blob order
    "input_encoder.0.weight", "input_encoder.0.bias", "input_encoder.2.weight", "input_encoder.2.bias",
    "blocks.0.norm1.weight", "blocks.0.norm1.bias", "blocks.0.projection.weight", "blocks.0.projection.bias",
    "blocks.0.norm2.weight", "blocks.0.norm2.bias", "blocks.0.mlp.0.weight", "blocks.0.mlp.0.bias",
    "blocks.0.mlp.2.weight", "blocks.0.mlp.2.bias", "output_norm.weight", "output_norm.bias",
    "direction_head.0.weight", "direction_head.0.bias", "direction_head.2.weight", "direction_head.2.bias",
    "scale_head.0.weight", "scale_head.0.bias", "scale_head.2.weight", "scale_head.2.bias",
]


class _Storage:
    def __init__(self, key, dtype):
        self.key, self.dtype = key, dtype


class _Tensor:
    def __init__(self, storage, offset, shape, stride):
        self.storage, self.offset, self.shape, self.stride = storage, offset, tuple(shape), tuple(stride)


def _rebuild_tensor_v2(storage, offset, shape, stride, *_args):
    return _Tensor(storage, offset, shape, stride)


class _DType:
    def __init__(self, name):
        self.name = name


class _Unpickler(pickle.Unpickler):
    def find_class(self, module, name):
        if module == "torch._utils" and name == "_rebuild_tensor_v2":
            return _rebuild_tensor_v2
        if module == "torch" and name.endswith("Storage"):
            return _DType(name)
        if module == "collections" and name == "OrderedDict":
            import collections
            return collections.OrderedDict
        if module == "builtins" and name in ("dict", "list", "tuple", "set", "float", "int", "str"):
            import builtins
            return getattr(builtins, name)
        raise pickle.UnpicklingError(f"refusing {module}.{name}")

    def persistent_load(self, pid):
        # ('storage', storage_type, key, location, numel)
        return _Storage(pid[2], pid[1].name if isinstance(pid[1], _DType) else str(pid[1]))


def _find_state(obj, depth=0):
    if isinstance(obj, dict):
        if "input_encoder.0.weight" in obj:
            return obj
        if depth < 3:
            for v in obj.values():
                s = _find_state(v, depth + 1)
                if s is not None:
                    return s
    return None


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__ or "usage: nedo_extract.py <checkpoint.pt> <out_dir>")
    src, out_dir = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(src)
    root = next(n for n in z.namelist() if n.endswith("data.pkl")).rsplit("/", 1)[0]
    obj = _Unpickler(z.open(f"{root}/data.pkl")).load()
    state = _find_state(obj)
    if state is None:
        sys.exit("no LearnedOptimizer state dict in checkpoint")
    blob = bytearray()
    manifest = {"source": os.path.basename(src), "tensors": []}
    for name in ORDER:
        t = state[name]
        if t.storage.dtype != "FloatStorage":
            sys.exit(f"{name}: unsupported storage {t.storage.dtype}")
        raw = z.read(f"{root}/data/{t.storage.key}")
        n = 1
        for d in t.shape:
            n *= d
        # contiguous row-major check
        expect, acc = [], 1
        for d in reversed(t.shape):
            expect.insert(0, acc)
            acc *= d
        if tuple(expect) != t.stride:
            sys.exit(f"{name}: non-contiguous stride {t.stride}")
        vals = raw[4 * t.offset: 4 * (t.offset + n)]
        manifest["tensors"].append({"name": name, "shape": list(t.shape), "offset": len(blob) // 4})
        blob += vals
    extra = sorted(k for k in state.keys() if k not in ORDER)
    manifest["ignored"] = extra
    manifest["floats"] = len(blob) // 4
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, "nedo_weights.bin"), "wb") as f:
        f.write(blob)
    with open(os.path.join(out_dir, "nedo_weights.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=1)
    print(json.dumps({"floats": manifest["floats"], "ignored": extra,
                      "first": struct.unpack("<4f", blob[:16])}))


if __name__ == "__main__":
    main()
