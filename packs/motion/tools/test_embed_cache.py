#!/usr/bin/env python3
"""Unit tests for the pack:motion prompt-embedding cache. Needs numpy only: no torch, no Llama, no GPU.

Exit 0 ok, 77 skipped (numpy missing; ctest SKIP_RETURN_CODE).
"""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    import numpy as np
except ImportError:
    print("numpy missing: skipped")
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parent))
import embed_cache  # noqa: E402
import motion_gen  # noqa: E402


class _Feat:
    """The part of a torch tensor CachedTextEncoder uses."""

    def __init__(self, a):
        self.a = a

    def detach(self):
        return self

    float = cpu = detach

    def numpy(self):
        return self.a


class _Ran:
    executed = False


class _Payload:
    def __reduce__(self):
        return (setattr, (_Ran, "executed", True))


def test_roundtrip_and_keys(root: Path) -> None:
    settings = motion_gen.encoder_settings("none")
    cache = embed_cache.EmbeddingCache(root, settings, dim=8)
    vec = np.arange(8, dtype=np.float32)
    assert cache.load("walk") is None
    path = cache.store("walk", vec)
    assert path.suffix == ".npy" and np.array_equal(cache.load("walk"), vec[None])
    assert cache.load("Walk") is None and cache.load("walk ") is None
    for changed in (motion_gen.encoder_settings("int8"), {**settings, "llama": ["x", "other-revision"]},
                    {**settings, "supervised": "other"}):
        assert embed_cache.EmbeddingCache(root, changed, dim=8).load("walk") is None
    assert embed_cache.EmbeddingCache(root, settings, dim=4).load("walk") is None


def test_damage_and_pickle(root: Path) -> None:
    cache = embed_cache.EmbeddingCache(root, {"s": 1}, dim=8)
    path = cache.store("p", np.ones(8))
    good = path.read_bytes()
    path.write_bytes(good[:-4])
    assert cache.load("p") is None
    # A pickled object array, even with a matching checksum, is rejected without running it.
    import hashlib
    import json

    with path.open("wb") as f:
        np.save(f, np.array([_Payload()], dtype=object), allow_pickle=True)
    meta = path.with_suffix(".json")
    data = json.loads(meta.read_text(encoding="utf-8"))
    data["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
    meta.write_text(json.dumps(data), encoding="utf-8")
    assert cache.load("p") is None and not _Ran.executed
    meta.write_text("{not json", encoding="utf-8")
    assert cache.load("p") is None
    try:
        cache.store("nan", np.full(8, np.nan))
    except ValueError:
        pass
    else:
        raise AssertionError("non-finite vector stored")


def test_repo_refused() -> None:
    try:
        embed_cache.EmbeddingCache(embed_cache.REPO / "build" / "embed", {})
    except ValueError:
        return
    raise AssertionError("cache inside the repository accepted")


def test_encoder_loads_only_on_miss(root: Path) -> None:
    calls = []

    def factory():
        calls.append("load")
        return lambda texts: (_Feat(np.full((1, 1, 8), len(texts[0]), dtype=np.float32)), [1])

    def never():
        raise AssertionError("text encoder loaded for a cached prompt")

    cache = embed_cache.EmbeddingCache(root, {"s": 2}, dim=8)
    first = motion_gen.CachedTextEncoder(cache, factory)
    a = first.vector("fall")
    first.vector("")
    assert calls == ["load"] and (first.hits, first.misses) == (0, 2)
    second = motion_gen.CachedTextEncoder(cache, never)
    assert np.array_equal(second.vector("fall"), a) and second.vector("")[0, 0] == 0
    assert (second.hits, second.misses) == (2, 0)


def test_no_reload_without_cache() -> None:
    calls = []

    def factory():
        calls.append("load")
        return lambda texts: (_Feat(np.zeros((1, 1, 8), dtype=np.float32)), [1])

    enc = motion_gen.CachedTextEncoder(None, factory)  # --no-embed-cache
    enc.vector("walk")
    enc.encoder = None  # freed before diffusion
    enc.vector("walk")
    assert calls == ["load"] and enc.misses == 1


def test_import_keeps_network_for_fetch_tool() -> None:
    env = {k: v for k, v in os.environ.items() if not k.startswith(("HF_", "TRANSFORMERS_"))}
    code = "import sys,os; sys.path.insert(0,sys.argv[1]); import fetch_text_encoder; "
    code += "assert not [k for k in os.environ if k.startswith(('HF_','TRANSFORMERS_'))]"
    subprocess.run([sys.executable, "-c", code, str(Path(__file__).resolve().parent)], env=env, check=True)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="yr_hc2_cache_") as tmp:
        test_roundtrip_and_keys(Path(tmp) / "a")
        test_damage_and_pickle(Path(tmp) / "b")
        test_repo_refused()
        test_import_keeps_network_for_fetch_tool()
        test_no_reload_without_cache()
        test_encoder_loads_only_on_miss(Path(tmp) / "c")
    print("embed_cache: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
