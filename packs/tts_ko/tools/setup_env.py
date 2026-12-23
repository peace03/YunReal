"""pack:tts-ko environment builder, run by `yunreal setup --packs tts-ko` after the weights.

Creates <pack dir>/env/<name> (uv venv, Python 3.11, locked requirements installed with --no-deps so
nothing outside the reviewed list arrives) and checks out the pinned upstream inference code.
Everything lives inside the pack folder, so `yunreal setup --clean-cache tts-ko` removes it.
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
TORCH = ["torch==2.8.0+cu126", "torchaudio==2.8.0+cu126"]
COSY = ("https://github.com/FunAudioLLM/CosyVoice.git", "06becc8476ae40d1cb9afe8143e7311e650a301c")
MATCHA = ("https://github.com/shivammehta25/Matcha-TTS.git", "dd9105b34bf2be2230f4aa1e4769fb586a3c824e")
QWEN = "https://github.com/QwenLM/Qwen3-TTS/archive/022e286b98fbec7e1e916cb940cdf532cd9f488e.zip"


def run(*cmd):
    print("  $", " ".join(cmd[:4]), "...", flush=True)
    subprocess.run(cmd, check=True)


def checkout(url, commit, dst):
    """Shallow fetch of exactly one commit (the hash is the integrity check)."""
    head = os.path.join(dst, ".yr_commit")
    if os.path.exists(head) and open(head).read() == commit:
        return
    os.makedirs(dst, exist_ok=True)
    git = ["git", "-C", dst, "-c", "core.longpaths=true"]
    if not os.path.isdir(os.path.join(dst, ".git")):
        run(*git, "init", "-q")
    run(*git, "fetch", "-q", "--depth", "1", url, commit)
    run(*git, "checkout", "-q", "--force", commit)
    with open(head, "w") as f:
        f.write(commit)


def build_env(uv, pack_dir, name):
    env = os.path.join(pack_dir, "env", name)
    py = os.path.join(env, "Scripts", "python.exe") if os.name == "nt" else os.path.join(env, "bin", "python")
    lock = os.path.join(PACK, f"requirements-{name}.txt")
    stamp = os.path.join(env, ".yr_lock")
    want = hashlib.sha256(open(lock, "rb").read() + " ".join(TORCH).encode()).hexdigest()
    if os.path.exists(stamp) and open(stamp).read() == want:
        print(f"  environment {name}: up to date")
        return py
    run(uv, "venv", "-q", "--allow-existing", "--python", "3.11", env)
    run(uv, "pip", "install", "-q", "-p", py, "--no-deps", "--index-url", TORCH_INDEX, *TORCH)
    run(uv, "pip", "install", "-q", "-p", py, "--no-deps", "-r", lock)
    if name == "qwen3":
        run(uv, "pip", "install", "-q", "-p", py, "--no-deps", f"qwen-tts @ {QWEN}")
    with open(stamp, "w") as f:
        f.write(want)
    return py


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack-dir", required=True)
    ap.add_argument("--with-optional", action="store_true", help="also the Qwen3-TTS environment")
    a = ap.parse_args(argv)
    uv = shutil.which("uv")
    if not uv or not shutil.which("git"):
        print("pack:tts-ko needs `uv` (https://docs.astral.sh/uv/) and `git` on PATH", file=sys.stderr)
        return 1
    try:
        src = os.path.join(a.pack_dir, "src", "CosyVoice")
        checkout(*COSY, src)
        checkout(*MATCHA, os.path.join(src, "third_party", "Matcha-TTS"))
        build_env(uv, a.pack_dir, "cosyvoice3")
        if a.with_optional:
            build_env(uv, a.pack_dir, "qwen3")
    except (subprocess.CalledProcessError, OSError) as e:
        print(f"environment setup failed: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
