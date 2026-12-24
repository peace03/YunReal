#!/usr/bin/env python3
"""Fetch (or delete) Kimodo's official gated text encoder base, meta-llama/Meta-Llama-3-8B-Instruct.

Only the owner accepts Meta's terms, on the model page, with their own Hugging Face account. This tool
accepts nothing and runs no login: the Hugging Face library uses the login already stored on this PC for
this one repository. It never reads, prints or copies a token. No mirrors, no re-uploads.

  <pack venv python> packs/motion/tools/fetch_text_encoder.py            # ~16.1 GB, pinned revision
  <pack venv python> packs/motion/tools/fetch_text_encoder.py --delete   # free the disk again
Exit: 0 ok, 1 download / hash failure, 4 no access (terms not accepted, pending approval or no login).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from motion_gen import LLAMA3_CONSENT_URL, LLAMA3_REPO, LLAMA3_REVISION, default_pack_dir  # noqa: E402

MANIFEST = Path(__file__).resolve().parents[2] / "packs.json"

HOW_TO_GET_ACCESS = (
    f"No access to {LLAMA3_REPO}. The owner has to:\n"
    f"  1. open {LLAMA3_CONSENT_URL}, review and submit Meta's terms, and wait for approval;\n"
    "  2. be signed in on this PC with that account (`hf auth login`, run by the owner);\n"
    "  3. run this tool again. Cached prompt embeddings keep working meanwhile."
)


def pinned_hashes() -> dict[str, str]:
    pack = json.loads(MANIFEST.read_text(encoding="utf-8"))["packs"]["motion"]
    return pack["x_gated_optional"]["llama3_8b_instruct"]["sha256"]


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 22), b""):
            h.update(chunk)
    return h.hexdigest()


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pack-dir", default="")
    ap.add_argument("--delete", action="store_true", help="delete the downloaded Llama weights")
    a = ap.parse_args(argv)
    pack_dir = Path(a.pack_dir) if a.pack_dir else default_pack_dir()
    target = pack_dir / "text_encoders" / "llama"
    if a.delete:
        freed = 0
        if target.is_dir() and not target.is_symlink():
            freed = sum(f.stat().st_size for f in target.rglob("*") if f.is_file())
            shutil.rmtree(target)
        shutil.rmtree(pack_dir / "text_encoders" / "mntp_local", ignore_errors=True)
        print(f"deleted Llama weights: {freed / 1e9:.2f} GB freed")
        return 0

    from huggingface_hub import snapshot_download
    from huggingface_hub.errors import GatedRepoError, HfHubHTTPError, LocalTokenNotFoundError

    try:
        snapshot_download(
            LLAMA3_REPO,
            revision=LLAMA3_REVISION,
            local_dir=target,
            allow_patterns=["*.safetensors", "*.json", "LICENSE", "USE_POLICY.md"],
            ignore_patterns=["original/*"],
        )
    except (GatedRepoError, LocalTokenNotFoundError):
        print(HOW_TO_GET_ACCESS, file=sys.stderr)
        return 4
    except HfHubHTTPError as e:
        status = getattr(e.response, "status_code", None)
        if status in (401, 403):
            print(HOW_TO_GET_ACCESS, file=sys.stderr)
            return 4
        print(f"download failed: HTTP {status}", file=sys.stderr)
        return 1
    for name, want in pinned_hashes().items():
        if sha256_of(target / name) != want:
            print(f"SHA-256 mismatch: {name} (delete with --delete and fetch again)", file=sys.stderr)
            return 1
    print(f"ok: {LLAMA3_REPO}@{LLAMA3_REVISION[:8]} -> {target}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
