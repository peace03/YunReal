#!/usr/bin/env python3
"""yunreal - engine helper CLI (item 222, Phase F2-b).

  yunreal setup --packs tts[,pack:bgm ...] [--with-optional] [--dry-run]
  yunreal setup --list | --status | --verify [--packs ...]
  yunreal setup --clean-cache [tts,... | all]
  yunreal setup --self-test
  yunreal setup --packs tts-ko [--with-optional] [--weights-only]

Packs come from packs/packs.json (schema schemas/yun.packs.schema.json). Files are pinned by URL +
SHA-256 and land in the engine model cache: %YR_MODEL_CACHE% or %LOCALAPPDATA%/YunReal/models/<install_dir>
(the same folder and `.sha256ok` stamp format as yr_audio_gen ensure_model, so the engine does not hash
them again). Weights are local only: a cache root inside the Git checkout is refused.
Packs whose license needs acceptance show the summary and URL and ask for a typed confirmation on an
interactive console; there is no flag or environment variable that accepts for you.
`--clean-cache all` also removes the generated-audio cache (%YR_AUDIO_GEN_CACHE% or
%LOCALAPPDATA%/YunReal/audio_gen_cache). Links / junctions inside are removed, never followed.
AI SBOM release gate: every pack declares code_license, weights_license, base_model, distilled_from and
commercial_tier. `--verify` fails for experimental_only or unverified packs (no override flag); the same
rules run in `yunreal_cli pak cook` (engine/vfs/src/release_gate.cpp). Missing / unknown fields make the
manifest invalid.
Exit: 0 ok, 1 download / hash / verify failure, 2 usage or manifest error, 3 planned pack (no download
implemented), 4 terms not accepted, 5 release gate blocked (--verify).
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import urllib.request

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
MANIFEST = os.path.join(REPO, "packs", "packs.json")
UA = "yunreal-setup/1"
FILETIME_EPOCH = 116444736000000000  # 1601-01-01 -> 1970-01-01 in 100 ns ticks (MSVC file_time_type)


class SetupError(Exception):
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


def local_root():
    base = os.environ.get("LOCALAPPDATA") or tempfile.gettempdir()
    return os.path.join(base, "YunReal")


def model_cache_root():
    return os.environ.get("YR_MODEL_CACHE") or os.path.join(local_root(), "models")


def audio_cache_root():
    return os.environ.get("YR_AUDIO_GEN_CACHE") or os.path.join(local_root(), "audio_gen_cache")


def motion_embed_cache_root():
    """Prompt embeddings written by packs/motion/tools/embed_cache.py."""
    return os.environ.get("YR_MOTION_EMBED_CACHE") or os.path.join(local_root(), "motion_embed_cache")


def inside(child, parent):
    child, parent = os.path.normcase(os.path.realpath(child)), os.path.normcase(os.path.realpath(parent))
    return child == parent or child.startswith(parent.rstrip("\\/") + os.sep)


def load_manifest(path=MANIFEST):
    with open(path, encoding="utf-8") as f:
        m = json.load(f)
    errors = validate_manifest(m)
    if errors:
        raise SetupError(2, "manifest errors:\n  " + "\n  ".join(errors))
    return m


SBOM_KEYS = ("code_license", "weights_license", "base_model", "distilled_from", "commercial_tier")
TIERS = ("production", "experimental_only")
UNVERIFIED = ("", "unverified", "unknown", "noassertion")


def _license_errors(where, lic):
    if not isinstance(lic, dict):
        return [f"{where}: must be an object"]
    err = [f"{where}: missing {k}" for k in ("spdx", "version", "url", "verified") if not isinstance(lic.get(k), str)]
    err += [f"{where}: unknown key {k}" for k in set(lic) - {"spdx", "version", "url", "verified", "obligations"}]
    obl = lic.get("obligations", [])
    if not isinstance(obl, list) or not all(isinstance(o, str) for o in obl):
        err.append(f"{where}: obligations must be a list of strings")
    return err


def _license_reasons(where, lic):
    bad = [f"{where}: {k} is unverified" for k in ("spdx", "version") if lic[k].strip().lower() in UNVERIFIED]
    if not lic["url"].startswith("https://"):
        bad.append(f"{where}: no https source url")
    if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", lic["verified"]):
        bad.append(f"{where}: not verified upstream")
    return bad


def sbom_errors(p):
    """Structural errors of a pack's AI SBOM fields. "unverified" lists are well-formed but blocked."""
    err = [f"missing {k}" for k in SBOM_KEYS if k not in p]
    if err:
        return err
    err += _license_errors("code_license", p["code_license"])
    err += _license_errors("weights_license", p["weights_license"])
    for key in ("base_model", "distilled_from"):
        v = p[key]
        if v == "unverified":
            continue
        if not isinstance(v, list):
            err.append(f'{key}: must be a list or "unverified"')
            continue
        for i, dep in enumerate(v):
            where = f"{key}[{i}]"
            if not isinstance(dep, dict) or not isinstance(dep.get("id"), str) or not dep["id"]:
                err.append(f"{where}: needs an id")
                continue
            err += [f"{where}: unknown key {k}" for k in set(dep) - {"id", "license", "note"}]
            err += _license_errors(f"{where}.license", dep.get("license"))
    if p["commercial_tier"] not in TIERS:
        err.append("commercial_tier: must be production|experimental_only")
    return err


def release_block_reasons(p):
    """Why this pack must not reach a release (empty = allowed). Fails closed."""
    err = sbom_errors(p)
    if err:
        return err
    bad = [] if p["commercial_tier"] == "production" else [f"commercial_tier is {p['commercial_tier']}"]
    bad += _license_reasons("code_license", p["code_license"])
    bad += _license_reasons("weights_license", p["weights_license"])
    for key in ("base_model", "distilled_from"):
        if p[key] == "unverified":
            bad.append(f"{key} is unverified")
            continue
        for dep in p[key]:
            bad += _license_reasons(f"{key} {dep['id']}", dep["license"])
    return bad


def validate_manifest(m):
    """Hand-rolled check of the schema rules that matter (no jsonschema dependency)."""
    err = []
    if m.get("schema_version") != 1:
        err.append("schema_version must be 1")
    allowed = set(m.get("allowed_licenses") or [])
    req = ("title", "status", "license", "local_only", "redistributable", "install_dir")
    for pid, p in (m.get("packs") or {}).items():
        for k in req:
            if k not in p:
                err.append(f"{pid}: missing {k}")
        err += [f"{pid}: {e}" for e in sbom_errors(p)]
        unknown = set(p) - set(req) - set(SBOM_KEYS) - {"description", "source", "auth", "engine", "files", "notes"}
        err += [f"{pid}: unknown key {k} (use an x_ prefix)" for k in unknown if not k.startswith("x_")]
        if p.get("status") not in ("available", "planned"):
            err.append(f"{pid}: status must be available|planned")
        lic = p.get("license") or {}
        if lic.get("class") == "permissive" and lic.get("spdx") not in allowed:
            err.append(f"{pid}: permissive pack with non-allowed license {lic.get('spdx')}")
        if lic.get("class") == "terms" and not lic.get("requires_acceptance"):
            err.append(f"{pid}: terms-class license must set requires_acceptance")
        if lic.get("class") not in ("permissive", "terms"):
            err.append(f"{pid}: license.class must be permissive|terms")
        if p.get("redistributable") and lic.get("class") != "permissive":
            err.append(f"{pid}: only permissive packs may be redistributable")
        files = p.get("files") or []
        if p.get("status") == "planned" and files:
            err.append(f"{pid}: planned packs carry no files (no download is implemented)")
        if p.get("status") == "available" and not files:
            err.append(f"{pid}: available pack without files")
        if p.get("status") == "available" and (p.get("source") or {}).get("revision", "x") is None:
            err.append(f"{pid}: available pack needs a pinned source revision")
        for f in files:
            sha = f.get("sha256", "")
            if len(sha) != 64 or any(c not in "0123456789abcdef" for c in sha):
                err.append(f"{pid}: {f.get('path')}: sha256 must be 64 lowercase hex")
            if not str(f.get("url", "")).startswith("https://"):
                err.append(f"{pid}: {f.get('path')}: url must be https")
            if ".." in str(f.get("path", "")).replace("\\", "/").split("/"):
                err.append(f"{pid}: {f.get('path')}: path escapes install_dir")
    return err


def pack_ids(spec, manifest):
    ids = []
    for tok in (spec or "").replace(" ", ",").split(","):
        tok = tok.strip()
        if not tok:
            continue
        pid = tok[5:] if tok.startswith("pack:") else tok
        if pid not in manifest["packs"]:
            raise SetupError(2, f"unknown pack '{tok}' (yunreal setup --list)")
        ids.append(pid)
    return ids


def stamp_text(path, sha):
    st = os.stat(path)
    return f"{sha} {st.st_size} {st.st_mtime_ns // 100 + FILETIME_EPOCH}"


def stamp_ok(path, sha):
    try:
        with open(path + ".sha256ok", encoding="utf-8") as f:
            return f.readline().rstrip("\r\n") == stamp_text(path, sha)
    except OSError:
        return False


def write_stamp(path, sha):
    with open(path + ".sha256ok", "w", encoding="utf-8", newline="\n") as f:
        f.write(stamp_text(path, sha))


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def hf_token():
    tok = os.environ.get("HF_TOKEN")
    if tok:
        return tok.strip()
    home = os.environ.get("HF_HOME") or os.path.join(os.path.expanduser("~"), ".cache", "huggingface")
    try:
        with open(os.path.join(home, "token"), encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return None


def download(url, dst, auth=None, timeout=60):
    """Stream url to dst while hashing. Returns (sha256, bytes)."""
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    host = urllib.request.urlparse(url).hostname or ""
    if auth == "huggingface" and host.endswith("huggingface.co"):
        tok = hf_token()
        if tok:
            req.add_header("Authorization", "Bearer " + tok)
    h, n = hashlib.sha256(), 0
    with urllib.request.urlopen(req, timeout=timeout) as r, open(dst, "wb") as out:
        for chunk in iter(lambda: r.read(1 << 20), b""):
            out.write(chunk)
            h.update(chunk)
            n += len(chunk)
    return h.hexdigest(), n


def acceptance_path(root, pid):
    return os.path.join(root, ".acceptance", pid + ".json")


def ensure_acceptance(pid, pack, root, stdin=None, out=print):
    lic = pack["license"]
    if not lic.get("requires_acceptance"):
        return
    rec_path = acceptance_path(root, pid)
    try:
        with open(rec_path, encoding="utf-8") as f:
            rec = json.load(f)
        if rec.get("terms_version") == lic.get("terms_version") and rec.get("terms_url") == lic.get("terms_url"):
            out(f"[{pid}] terms accepted earlier on this machine ({rec.get('accepted_at')})")
            return
    except (OSError, ValueError):
        pass
    out(f"[{pid}] license {lic['spdx']} needs your acceptance before download.")
    out(f"  terms: {lic.get('terms_url', '(none)')}  version: {lic.get('terms_version', '-')}")
    if lic.get("summary"):
        out(f"  summary: {lic['summary']}")
    out("  Weights stay in the local cache only (not in Git, not in a shipped build).")
    stdin = stdin or sys.stdin
    if not (hasattr(stdin, "isatty") and stdin.isatty()):
        raise SetupError(4, f"[{pid}] not accepted: run `yunreal setup --packs {pid}` in an interactive console "
                            "and type the confirmation yourself (no flag accepts terms for you).")
    want = f"accept {pid}"
    out(f"  Read the terms, then type exactly '{want}' to accept (anything else cancels):")
    answer = stdin.readline().strip()
    if answer != want:
        raise SetupError(4, f"[{pid}] not accepted.")
    os.makedirs(os.path.dirname(rec_path), exist_ok=True)
    with open(rec_path, "w", encoding="utf-8") as f:
        json.dump({"pack": pid, "terms_url": lic.get("terms_url"), "terms_version": lic.get("terms_version"),
                   "accepted_at": datetime.datetime.now().isoformat(timespec="seconds")}, f, indent=1)


def check_root(root):
    if inside(root, REPO):
        raise SetupError(2, f"cache root {root} is inside the repository; weights must never enter Git. "
                            "Set YR_MODEL_CACHE outside the checkout.")


def wanted_files(pack, with_optional):
    return [f for f in pack.get("files", []) if with_optional or not f.get("optional")]


def post_setup(pid, pack, base, with_optional, out=print):
    """Packs with a runtime (venv + pinned code) name a repository script in `x_post_setup`."""
    rel = pack.get("x_post_setup")
    if not rel:
        return False
    script = os.path.join(REPO, rel)
    if not inside(script, REPO) or not os.path.isfile(script):
        raise SetupError(2, f"[{pid}] x_post_setup must be a script inside the repository: {rel}")
    out(f"[{pid}] building the runtime environment ({rel})")
    cmd = [sys.executable, "-P", script, "--pack-dir", base] + (["--with-optional"] if with_optional else [])
    if subprocess.run(cmd).returncode != 0:
        raise SetupError(1, f"[{pid}] runtime setup failed (weights are installed; run setup again to retry)")
    return True


def install(pid, pack, root, with_optional=False, dry_run=False, out=print, stdin=None, weights_only=False):
    if pack["status"] != "available":
        raise SetupError(3, f"[{pid}] is a planned pack (schema example only); no download is implemented.")
    check_root(root)
    files = wanted_files(pack, with_optional)
    total = sum(f["size"] for f in files)
    out(f"[{pid}] {pack['title']}\n  license {pack['license']['spdx']} ({pack['license']['class']}), "
        f"local only: {pack['local_only']}, redistributable: {pack['redistributable']}, "
        f"{len(files)} files, {total / 1e6:.1f} MB -> {os.path.join(root, pack['install_dir'])}")
    if dry_run:
        return {"pack": pid, "dry_run": True, "files": len(files), "bytes": total}
    ensure_acceptance(pid, pack, root, stdin=stdin, out=out)
    base = os.path.join(root, pack["install_dir"])
    rep = {"pack": pid, "downloaded": [], "verified": [], "stamped": [], "bytes_downloaded": 0}
    t0 = time.perf_counter()
    for f in files:
        dst = os.path.join(base, *f["path"].split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.exists(dst):
            if stamp_ok(dst, f["sha256"]):
                rep["verified"].append(f["path"])
                continue
            got = sha256_of(dst)
            if got == f["sha256"]:
                write_stamp(dst, got)
                rep["stamped"].append(f["path"])
                continue
            os.replace(dst, dst + ".bad")
            out(f"  {f['path']}: cached file hash mismatch, moved to .bad and downloading again")
        part = dst + ".part"
        last_err = None
        for attempt in range(3):
            try:
                got, n = download(f["url"], part, pack.get("auth"))
                break
            except OSError as e:
                last_err = e
                time.sleep(1.5 * (attempt + 1))
        else:
            raise SetupError(1, f"[{pid}] {f['path']}: download failed: {last_err}")
        if got != f["sha256"] or (f["size"] and n != f["size"]):
            os.replace(part, dst + ".bad")
            raise SetupError(1, f"[{pid}] {f['path']}: SHA-256 mismatch (got {got}, {n} B; pinned {f['sha256']}, "
                                f"{f['size']} B). Kept as .bad, nothing installed.")
        os.replace(part, dst)
        write_stamp(dst, got)
        rep["downloaded"].append(f["path"])
        rep["bytes_downloaded"] += n
        out(f"  {f['path']}: {n / 1e6:.2f} MB ok")
    if not weights_only:
        rep["runtime"] = post_setup(pid, pack, base, with_optional, out)
    rep["seconds"] = round(time.perf_counter() - t0, 3)
    out(f"  done: {len(rep['downloaded'])} downloaded, {len(rep['verified']) + len(rep['stamped'])} already present, "
        f"{rep['seconds']} s")
    return rep


def status(pid, pack, root, full_hash=False):
    files = pack.get("files", [])
    base = os.path.join(root, pack["install_dir"])
    st = {"pack": pid, "status": pack["status"], "present": 0, "missing": [], "bad": [], "bytes": 0}
    for f in files:
        dst = os.path.join(base, *f["path"].split("/"))
        if not os.path.exists(dst):
            if not f.get("optional"):
                st["missing"].append(f["path"])
            continue
        ok = sha256_of(dst) == f["sha256"] if full_hash else (stamp_ok(dst, f["sha256"]) or os.path.getsize(dst) == f["size"])
        if ok:
            st["present"] += 1
            st["bytes"] += os.path.getsize(dst)
        else:
            st["bad"].append(f["path"])
    st["installed"] = pack["status"] == "available" and not st["missing"] and not st["bad"]
    return st


def remove_tree(path):
    """Delete path without following links / junctions anywhere inside. Returns bytes freed."""
    if not os.path.lexists(path):
        return 0
    if os.path.islink(path) or (hasattr(os.path, "isjunction") and os.path.isjunction(path)):
        _rmdir_link(path)  # the link itself, never its target
        return 0
    if not os.path.isdir(path):
        n = os.path.getsize(path)
        os.chmod(path, stat.S_IWRITE)
        os.remove(path)
        return n
    freed = 0
    with os.scandir(path) as it:
        for e in it:
            freed += remove_tree(e.path)
    os.rmdir(path)
    return freed


def _rmdir_link(path):
    try:
        os.rmdir(path)  # junction / directory symlink: removes the link only
    except OSError:
        os.unlink(path)  # file symlink


def clean(ids, manifest, root, include_audio, out=print):
    check_root(root)
    freed, removed = 0, []
    for pid in ids:
        d = os.path.join(root, manifest["packs"][pid]["install_dir"])
        if os.path.lexists(d):
            freed += remove_tree(d)
            removed.append(d)
    if include_audio:
        embed = motion_embed_cache_root()
        if os.path.lexists(embed) and not inside(embed, REPO):
            freed += remove_tree(embed)
            removed.append(embed)
    if include_audio and os.path.lexists(audio_cache_root()):
        if inside(audio_cache_root(), REPO):
            raise SetupError(2, "audio cache root is inside the repository; refusing to touch it")
        freed += remove_tree(audio_cache_root())
        removed.append(audio_cache_root())
    out(f"removed {len(removed)} folder(s), {freed / 1e6:.1f} MB freed")
    return {"removed": removed, "bytes_freed": freed}


def cmd_setup(a):
    if a.self_test:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import yunreal_selftest  # noqa: E402
        return yunreal_selftest.run()
    m = load_manifest(a.manifest)
    root = a.cache_root or model_cache_root()
    if a.list:
        for pid, p in m["packs"].items():
            lic = p["license"]
            size = sum(f["size"] for f in wanted_files(p, False))
            print(f"pack:{pid:9} {p['status']:9} {lic['spdx']:11} {'terms' if lic['requires_acceptance'] else 'ok':5} "
                  f"{'local-only' if p['local_only'] else 'bundle':10} {size / 1e6:7.1f} MB  {p['title']}")
        return 0
    if a.clean_cache is not None:
        spec = a.clean_cache or a.packs or ""
        ids = list(m["packs"]) if spec in ("all", "") else pack_ids(spec, m)
        rep = clean(ids, m, root, include_audio=spec in ("all", ""))
        _write_json(a.json, rep)
        return 0
    ids = pack_ids(a.packs, m) if a.packs else []
    if a.status or a.verify:
        rows = [status(pid, m["packs"][pid], root, full_hash=a.verify) for pid in (ids or list(m["packs"]))]
        for r in rows:
            print(f"pack:{r['pack']:9} {'installed' if r['installed'] else r['status']:10} present {r['present']} "
                  f"missing {len(r['missing'])} bad {len(r['bad'])} ({r['bytes'] / 1e6:.1f} MB)")
        _write_json(a.json, rows)
        if not a.verify:
            return 0
        # Gate the requested packs, or everything present on this machine when none were named.
        blocked = 0
        for r in rows:
            if r["pack"] in ids or (not ids and r["present"]):
                for why in release_block_reasons(m["packs"][r["pack"]]):
                    print(f"pack:{r['pack']} BLOCKED for release: {why}", file=sys.stderr)
                    blocked += 1
        if any(r["bad"] or (r["status"] == "available" and r["missing"]) for r in rows if r["pack"] in ids):
            return 1
        return 5 if blocked else 0
    if not ids:
        print("nothing to do: pass --packs <id>[,<id>] (see --list)", file=sys.stderr)
        return 2
    reps = [install(pid, m["packs"][pid], root, a.with_optional, a.dry_run, weights_only=a.weights_only) for pid in ids]
    _write_json(a.json, reps)
    return 0


def _write_json(path, obj):
    if path:
        with open(path, "w", encoding="utf-8") as f:
            json.dump(obj, f, indent=1)


def cmd_sync_project(a):
    """Reconnect external game projects to this (or --engine) engine folder via `yunreal_cli project`."""
    engine = os.path.abspath(a.engine or REPO)
    clis = [os.path.join(root, "build", preset, "apps", "yunreal_cli", "yunreal_cli.exe")
            for root in (engine, REPO) for preset in ("windows-msvc-release", "windows-msvc-debug")]
    cli = next((c for c in clis if os.path.isfile(c)), None)
    if not cli:
        print(f"yunreal_cli.exe not found; build the engine first: {engine}", file=sys.stderr)
        return 2
    code = 0
    for project in a.project or [os.getcwd()]:
        cmd = [cli, "project", "unlink" if a.unlink else "sync", os.path.abspath(project)]
        if not a.unlink:
            cmd += ["--engine-root", engine]
        code = subprocess.call(cmd) or code
    return code


def main(argv=None):
    ap = argparse.ArgumentParser(prog="yunreal", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sp = sub.add_parser("sync-project", help="reconnect a game project after the engine moved or an old template")
    sp.add_argument("--engine", help="engine folder (default: the one this command is in)")
    sp.add_argument("--project", action="append", help="project folder (repeatable; default: current folder)")
    sp.add_argument("--unlink", action="store_true", help="only remove the .claude/skills link (before deleting a project)")
    sp.set_defaults(func=cmd_sync_project)
    s = sub.add_parser("setup", help="download / verify / clean on-demand model packs")
    s.add_argument("--packs", help="comma list: tts or pack:tts")
    s.add_argument("--list", action="store_true")
    s.add_argument("--status", action="store_true", help="size / stamp check (fast)")
    s.add_argument("--verify", action="store_true", help="full SHA-256 of every present file")
    s.add_argument("--clean-cache", nargs="?", const="", metavar="PACKS|all")
    s.add_argument("--with-optional", action="store_true", help="also optional files (extra voices)")
    s.add_argument("--dry-run", action="store_true")
    s.add_argument("--weights-only", action="store_true", help="skip a pack's runtime environment step")
    s.add_argument("--cache-root", help="override %%YR_MODEL_CACHE%%")
    s.add_argument("--manifest", default=MANIFEST)
    s.add_argument("--json", help="write the report here")
    s.add_argument("--self-test", action="store_true", help="offline tests (local HTTP server, temp cache)")
    a = ap.parse_args(argv)
    try:
        return getattr(a, "func", cmd_setup)(a)
    except SetupError as e:
        print(str(e), file=sys.stderr)
        return e.code


if __name__ == "__main__":
    sys.exit(main())
