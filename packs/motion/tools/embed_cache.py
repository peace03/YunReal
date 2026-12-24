"""Offline prompt-embedding cache for pack:motion.

One `.npy` vector per (prompt, encoder revisions, encoder settings), plus a `.json` sidecar with the key
and the SHA-256 of the vector. `.npy` is written and read with allow_pickle=False, so a cache file can
never execute code. The cache is local data under %LOCALAPPDATA% and is never committed.
"""
from __future__ import annotations

import hashlib
import io
import json
import os
from pathlib import Path

import numpy as np

FORMAT = 1
REPO = Path(__file__).resolve().parents[3]


def default_cache_dir() -> Path:
    override = os.environ.get("YR_MOTION_EMBED_CACHE")
    if override:
        return Path(override)
    local = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~")
    return Path(local) / "YunReal" / "motion_embed_cache"


class EmbeddingCache:
    def __init__(self, root: Path, settings: dict, dim: int = 4096):
        self.root = Path(root).resolve()
        if self.root == REPO or REPO in self.root.parents:
            raise ValueError(f"embedding cache {self.root} is inside the repository; it must never enter Git")
        self.settings = settings  # everything that changes the vector: encoder ids, revisions, precision
        self.dim = dim

    def key(self, prompt: str) -> dict:
        return {"format": FORMAT, "prompt": prompt, "settings": self.settings, "dim": self.dim}

    def paths(self, prompt: str) -> tuple[Path, Path]:
        blob = json.dumps(self.key(prompt), sort_keys=True, ensure_ascii=False, separators=(",", ":"))
        stem = hashlib.sha256(blob.encode("utf-8")).hexdigest()
        return self.root / f"{stem}.npy", self.root / f"{stem}.json"

    def load(self, prompt: str) -> np.ndarray | None:
        """(1, dim) float32 vector, or None on a miss or any mismatch / damage."""
        vec_path, meta_path = self.paths(prompt)
        try:
            meta = json.loads(meta_path.read_text(encoding="utf-8"))
            raw = vec_path.read_bytes()
            if meta.get("key") != self.key(prompt) or meta.get("sha256") != hashlib.sha256(raw).hexdigest():
                return None
            vec = np.load(io.BytesIO(raw), allow_pickle=False)
        except (OSError, ValueError, EOFError):
            return None
        if vec.shape != (1, self.dim) or vec.dtype != np.float32 or not np.isfinite(vec).all():
            return None
        return vec

    def store(self, prompt: str, vec: np.ndarray) -> Path:
        vec = np.asarray(vec, dtype=np.float32).reshape(1, self.dim)
        if not np.isfinite(vec).all():
            raise ValueError("refusing to cache a non-finite embedding")
        buf = io.BytesIO()
        np.save(buf, vec, allow_pickle=False)
        raw = buf.getvalue()
        vec_path, meta_path = self.paths(prompt)
        self.root.mkdir(parents=True, exist_ok=True)
        meta = {"key": self.key(prompt), "sha256": hashlib.sha256(raw).hexdigest()}
        for path, data in ((vec_path, raw), (meta_path, json.dumps(meta, ensure_ascii=False).encode("utf-8"))):
            tmp = path.with_name(path.name + f".{os.getpid()}.tmp")
            tmp.write_bytes(data)
            os.replace(tmp, path)
        return vec_path
