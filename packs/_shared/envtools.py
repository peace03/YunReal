"""Shared helpers of the Phase I-1 pack environment builders (autorig, garment, mesh-gen)."""
from __future__ import annotations

import hashlib
import os
import shutil
import subprocess


def run(*cmd):
    print("  $", " ".join(cmd[:5]), "...", flush=True)
    env = dict(os.environ)
    env["HF_HUB_DISABLE_IMPLICIT_TOKEN"] = "1"
    env["GIT_TERMINAL_PROMPT"] = "0"
    subprocess.run(cmd, check=True, env=env)


def checkout(url: str, commit: str, dst: str, exclude: tuple[str, ...] = ()) -> None:
    """Shallow fetch of exactly one pinned commit. `exclude` folders never reach the disk
    (sparse checkout; used for code whose license the pack must not carry)."""
    head = os.path.join(dst, ".yr_commit")
    want = commit + "".join(exclude)
    if os.path.exists(head) and open(head, encoding="utf-8").read() == want:
        return
    os.makedirs(dst, exist_ok=True)
    git = ["git", "-C", dst, "-c", "core.longpaths=true"]
    if not os.path.isdir(os.path.join(dst, ".git")):
        run(*git, "init", "-q")
        run(*git, "remote", "add", "origin", url)
    if exclude:
        run(*git, "sparse-checkout", "set", "--no-cone", "/*", *[f"!/{p}" if "*" in p else f"!/{p}/" for p in exclude])
    run(*git, "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", commit)
    run(*git, "checkout", "-q", "--force", commit)
    with open(head, "w", encoding="utf-8") as f:
        f.write(want)


def build_env(pack_dir: str, lock: str, torch: list[str] | None = None, torch_index: str = "",
              extra: tuple[str, ...] = ()) -> str:
    """<pack dir>/env: uv venv (Python 3.11), locked requirements installed with --no-deps so
    nothing outside the audited list arrives."""
    uv = shutil.which("uv")
    if not uv or not shutil.which("git"):
        raise OSError("this pack needs `uv` (https://docs.astral.sh/uv/) and `git` on PATH")
    env_dir = os.path.join(pack_dir, "env")
    py = os.path.join(env_dir, "Scripts", "python.exe") if os.name == "nt" else os.path.join(env_dir, "bin", "python")
    stamp = os.path.join(env_dir, ".yr_lock")
    want = hashlib.sha256(open(lock, "rb").read() + " ".join([*(torch or []), *extra]).encode()).hexdigest()
    if os.path.exists(stamp) and open(stamp, encoding="utf-8").read() == want:
        print("  environment: up to date")
        return py
    run(uv, "venv", "-q", "--allow-existing", "--python", "3.11", env_dir)
    if torch:
        run(uv, "pip", "install", "-q", "-p", py, "--no-deps", "--index-url", torch_index, *torch)
    run(uv, "pip", "install", "-q", "-p", py, "--no-deps", "-r", lock, *extra)
    with open(stamp, "w", encoding="utf-8") as f:
        f.write(want)
    return py
