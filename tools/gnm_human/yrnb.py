"""Writer and reader of the YRNB container: b"YRNB0001", u32 header size, JSON header, zstd blobs. See portrait_package.cpp."""
from __future__ import annotations

import json
import struct
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
import zstandard

TYPES = {"uint8": "u8", "uint16": "u16", "int16": "u16", "uint32": "u32", "float32": "f32", "float16": "u16"}


def zigzag(d, bits):
    d = ((d + (1 << (bits - 1))) % (1 << bits)) - (1 << (bits - 1))
    return ((d << 1) ^ (d >> 63)) & ((1 << bits) - 1)


class Package:
    def __init__(self) -> None:
        self.entries, self.blobs, self.pool = [], [], ThreadPoolExecutor(6)

    def put(self, name, a, filt="none", shift=0):
        """filters: none/delta over (N, C); paeth over (L, H, W, C). `shift` drops low bits (rounded)."""
        a = np.ascontiguousarray(a)
        kind = TYPES[a.dtype.name]
        bits = a.dtype.itemsize * 8
        u = a.view(f"u{bits // 8}").astype(np.int64)
        shape = list(a.shape)
        if shift:
            u = np.minimum((u + (1 << (shift - 1))) >> shift, (1 << (bits - shift)) - 1)
        if filt == "paeth":
            p = np.zeros_like(u)
            left, up, ul = u[:, 1:, :-1], u[:, :-1, 1:], u[:, :-1, :-1]
            hi, lo = np.maximum(left, up), np.minimum(left, up)
            p[:, 1:, 1:] = np.where(ul >= hi, lo, np.where(ul <= lo, hi, left + up - ul))
            u = np.moveaxis(zigzag(u - p, bits), -1, 0)
        else:
            u = u.reshape(len(u), -1)
            if filt == "delta":
                u = zigzag(np.diff(u, axis=0, prepend=0), bits)
            u = u.T
        raw = b"".join(((u >> (8 * k)) & 255).astype(np.uint8).tobytes() for k in range(bits // 8))
        self.entries.append({"name": name, "type": kind, "shape": shape, "filter": filt, "shift": shift})
        self.blobs.append(self.pool.submit(lambda: zstandard.ZstdCompressor(level=19).compress(raw)))

    def write(self, out: Path) -> None:
        blobs = [b.result() for b in self.blobs]
        for i, entry in enumerate(self.entries):
            entry |= {"offset": sum(map(len, blobs[:i])), "bytes": len(blobs[i])}
            print(f"{entry['name']:24s} {entry['type']} {entry['shape']} {entry['filter']} -> {entry['bytes']}")
        head = json.dumps({"entries": self.entries}, separators=(",", ":")).encode()
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(b"YRNB0001" + struct.pack("<I", len(head)) + head + b"".join(blobs))
        print("total", out.stat().st_size)


def read(path: Path) -> dict[str, np.ndarray]:
    """All entries, decoded as portrait_package.cpp does. Half floats come back as uint16."""
    file = Path(path).read_bytes()
    size = struct.unpack("<I", file[8:12])[0]
    base, out = 12 + size, {}
    for e in json.loads(file[12:base])["entries"]:
        kind = np.dtype({"u8": "uint8", "u16": "uint16", "u32": "uint32", "f32": "float32"}[e["type"]])
        bits, shape = kind.itemsize * 8, e["shape"]
        raw = zstandard.ZstdDecompressor().decompress(file[base + e["offset"]:base + e["offset"] + e["bytes"]])
        planes = np.frombuffer(raw, np.uint8).reshape(kind.itemsize, -1).astype(np.int64)
        u = sum(planes[k] << (8 * k) for k in range(kind.itemsize))
        mask = (1 << bits) - 1
        if e["filter"] == "paeth":
            layers, h, w, c = shape
            r = u.reshape(c, layers, h, w)
            r = np.where(r & 1, -((r + 1) >> 1), r >> 1)
            p = np.zeros((c, layers, h, w), np.int64)
            flat = r.reshape(-1, h, w)
            a = np.zeros((len(flat), h, w), np.int64)
            # Predictor needs left, up and upper left: walk the anti-diagonals.
            for s in range(h + w - 1):
                y = np.arange(max(0, s - w + 1), min(h, s + 1))
                x = s - y
                inner = (y > 0) & (x > 0)
                pred = np.zeros((len(flat), len(y)), np.int64)
                yi, xi = y[inner], x[inner]
                left, up, ul = a[:, yi, xi - 1], a[:, yi - 1, xi], a[:, yi - 1, xi - 1]
                hi, lo = np.maximum(left, up), np.minimum(left, up)
                pred[:, inner] = np.where(ul >= hi, lo, np.where(ul <= lo, hi, left + up - ul))
                a[:, y, x] = (pred + flat[:, y, x]) & mask
            p[...] = a.reshape(p.shape)
            v = np.moveaxis(p, 0, -1)
        else:
            v = u.reshape(int(np.prod(shape[1:], dtype=np.int64)), shape[0]).T
            if e["filter"] == "delta":
                v = np.where(v & 1, -((v + 1) >> 1), v >> 1)
                v = np.cumsum(v, axis=0) & mask
            v = v.reshape(shape)
        out[e["name"]] = ((v << e["shift"]) & mask).astype(f"uint{bits}").view(kind)
    return out
