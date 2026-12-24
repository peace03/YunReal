"""pack:motion environment builder, run by `yunreal setup --packs motion` after the weights.

Creates <pack dir>/env/motion (uv venv, Python 3.11, locked requirements installed with --no-deps so
nothing outside the audited list arrives) and shallow-fetches pinned nv-tlabs/kimodo v1.2 into
<pack dir>/src/kimodo. Everything lives inside the pack folder, so `yunreal setup --clean-cache motion`
removes weights, source checkout and venv cleanly.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PACK = os.path.dirname(HERE)
TORCH_INDEX = "https://download.pytorch.org/whl/cu126"
TORCH = ["torch==2.8.0+cu126"]
QUANT = ["bitsandbytes==0.51.0"]  # MIT, --with-optional: motion_gen.py --quant int8|nf4
KIMODO = ("https://github.com/nv-tlabs/kimodo.git", "0c967d388652f7c70ed26ee4bbedc674e378d522")


def run(*cmd):
    print("  $", " ".join(cmd[:5]), "...", flush=True)
    env = dict(os.environ)
    env["HF_HUB_DISABLE_IMPLICIT_TOKEN"] = "1"
    subprocess.run(cmd, check=True, env=env)


def checkout(url: str, commit: str, dst: str) -> None:
    """Shallow fetch of exactly one pinned commit."""
    head = os.path.join(dst, ".yr_commit")
    if os.path.exists(head) and open(head, encoding="utf-8").read().strip() == commit:
        return
    os.makedirs(dst, exist_ok=True)
    git = ["git", "-C", dst, "-c", "core.longpaths=true"]
    if not os.path.isdir(os.path.join(dst, ".git")):
        run(*git, "init", "-q")
    run(*git, "fetch", "-q", "--depth", "1", url, commit)
    run(*git, "checkout", "-q", "--force", commit)
    with open(head, "w", encoding="utf-8") as f:
        f.write(commit)


def build_env(uv: str, pack_dir: str, quant: bool = False) -> str:
    env_dir = os.path.join(pack_dir, "env", "motion")
    py = os.path.join(env_dir, "Scripts", "python.exe") if os.name == "nt" else os.path.join(env_dir, "bin", "python")
    lock = os.path.join(PACK, "requirements.txt")
    stamp = os.path.join(env_dir, ".yr_lock")
    want = hashlib.sha256(open(lock, "rb").read() + " ".join(TORCH).encode()).hexdigest()
    if os.path.exists(stamp) and open(stamp, encoding="utf-8").read().strip() == want:
        print("  environment motion: up to date")
    else:
        run(uv, "venv", "-q", "--allow-existing", "--python", "3.11", env_dir)
        run(uv, "pip", "install", "-q", "-p", py, "--no-deps", "--index-url", TORCH_INDEX, *TORCH)
        run(uv, "pip", "install", "-q", "-p", py, "--no-deps", "-r", lock)
        with open(stamp, "w", encoding="utf-8") as f:
            f.write(want)
    if quant:
        run(uv, "pip", "install", "-q", "-p", py, "--no-deps", *QUANT)
    return py


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack-dir", required=True)
    ap.add_argument("--with-optional", action="store_true")
    a = ap.parse_args(argv)
    uv = shutil.which("uv")
    if not uv or not shutil.which("git"):
        print("pack:motion needs `uv` (https://docs.astral.sh/uv/) and `git` on PATH", file=sys.stderr)
        return 1
    try:
        checkout(*KIMODO, os.path.join(a.pack_dir, "src", "kimodo"))
        build_env(uv, a.pack_dir, a.with_optional)
    except (subprocess.CalledProcessError, OSError) as e:
        print(f"environment setup failed: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
