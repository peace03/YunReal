"""Offline self-test for scripts/yunreal.py setup (item 222). Local HTTP server + temp cache only.

  python -P scripts/yunreal.py setup --self-test
"""
from __future__ import annotations

import hashlib
import http.server
import io
import json
import os
import subprocess
import sys
import tempfile
import threading

import yunreal as y


class _Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


class _Tty(io.StringIO):
    def isatty(self):
        return True


def _serve(root):
    handler = lambda *a, **k: _Quiet(*a, directory=root, **k)  # noqa: E731
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, f"http://127.0.0.1:{srv.server_address[1]}/"


def _sbom(tier="production"):
    lic = {"spdx": "MIT", "version": "1", "url": "https://example.invalid/l", "verified": "2026-01-01"}
    return {"code_license": dict(lic), "weights_license": dict(lic), "base_model": [], "distilled_from": [],
            "commercial_tier": tier}


def _expect(code, fn):
    try:
        fn()
    except y.SetupError as e:
        assert e.code == code, f"exit {e.code}, expected {code}: {e}"
        return str(e)
    raise AssertionError(f"expected SetupError {code}")


def run():
    quiet = lambda *a, **k: None  # noqa: E731
    checks = []
    with tempfile.TemporaryDirectory(prefix="yr_setup_test_") as tmp:
        srv_root, cache = os.path.join(tmp, "srv"), os.path.join(tmp, "cache")
        os.makedirs(os.path.join(srv_root, "voices"))
        blobs = {"model.onnx": os.urandom(300_000), "voices/a.bin": os.urandom(4096), "voices/b.bin": b"opt"}
        for rel, data in blobs.items():
            with open(os.path.join(srv_root, *rel.split("/")), "wb") as f:
                f.write(data)
        srv, url = _serve(srv_root)
        try:
            files = [{"path": rel, "url": url + rel, "sha256": hashlib.sha256(d).hexdigest(), "size": len(d),
                      **({"optional": True} if rel.endswith("b.bin") else {})} for rel, d in blobs.items()]
            pack = {"title": "t", "status": "available", "local_only": True, "redistributable": False,
                    "install_dir": "tpack", "license": {"spdx": "MIT", "class": "permissive", "requires_acceptance": False},
                    "files": files, **_sbom()}
            # 1. download + stamp, optional file skipped
            r = y.install("t", pack, cache, out=quiet)
            assert sorted(r["downloaded"]) == ["model.onnx", "voices/a.bin"], r
            dst = os.path.join(cache, "tpack", "model.onnx")
            assert y.stamp_ok(dst, files[0]["sha256"]) and not os.path.exists(os.path.join(cache, "tpack", "voices", "b.bin"))
            checks.append("download+stamp")
            # 2. second run trusts the stamp (no download); --with-optional adds the optional file
            r = y.install("t", pack, cache, with_optional=True, out=quiet)
            assert r["downloaded"] == ["voices/b.bin"] and len(r["verified"]) == 2, r
            checks.append("stamp reuse+optional")
            # 3. corrupt cached file: --verify catches it, install re-downloads it
            with open(dst, "r+b") as f:
                f.write(b"\0\0\0\0")
            st = y.status("t", pack, cache, full_hash=True)
            assert st["bad"] == ["model.onnx"] and not st["installed"], st
            r = y.install("t", pack, cache, out=quiet)
            assert r["downloaded"] == ["model.onnx"] and os.path.exists(dst + ".bad"), r
            checks.append("corruption detected+repaired")
            # 4. wrong pinned hash -> exit 1, nothing installed under the real name
            bad = dict(pack, install_dir="tbad", files=[dict(files[1], sha256="0" * 64)])
            _expect(1, lambda: y.install("tb", bad, cache, out=quiet))
            assert not os.path.exists(os.path.join(cache, "tbad", "voices", "a.bin"))
            checks.append("hash mismatch rejected")
            # 5. terms pack: non-interactive refused, wrong answer refused, typed answer accepted + remembered
            terms = dict(pack, install_dir="tterms", license={"spdx": "LicenseRef-x", "class": "terms",
                                                              "requires_acceptance": True, "terms_url": "https://example.invalid/t"})
            _expect(4, lambda: y.install("tt", terms, cache, out=quiet, stdin=io.StringIO("accept tt\n")))
            _expect(4, lambda: y.install("tt", terms, cache, out=quiet, stdin=_Tty("yes\n")))
            assert not os.path.exists(os.path.join(cache, "tterms"))
            y.install("tt", terms, cache, out=quiet, stdin=_Tty("accept tt\n"))
            assert os.path.exists(y.acceptance_path(cache, "tt"))
            y.install("tt", terms, cache, out=quiet, stdin=io.StringIO(""))  # remembered, no prompt
            checks.append("terms: no auto-accept")
            # 6. planned pack and in-repo cache root refused
            _expect(3, lambda: y.install("p", dict(pack, status="planned", files=[]), cache, out=quiet))
            _expect(2, lambda: y.install("t", pack, os.path.join(y.REPO, "build", "models"), out=quiet))
            checks.append("planned+repo root refused")
            # 6b. x_post_setup: runs a script inside the repository with --pack-dir, refuses one outside
            repo, fake = y.REPO, os.path.join(tmp, "repo")
            os.makedirs(fake)
            with open(os.path.join(fake, "post.py"), "w") as f:
                f.write("import sys, os\nopen(os.path.join(sys.argv[2], 'built'), 'w').write('ok')\n")
            try:
                y.REPO = fake
                r = y.install("t", dict(pack, x_post_setup="post.py"), cache, out=quiet)
                assert r["runtime"] and os.path.exists(os.path.join(cache, "tpack", "built")), r
                _expect(2, lambda: y.install("t", dict(pack, x_post_setup="../srv/model.onnx"), cache, out=quiet))
                r = y.install("t", dict(pack, x_post_setup="post.py"), cache, out=quiet, weights_only=True)
                assert "runtime" not in r
            finally:
                y.REPO = repo
            checks.append("post-setup script (inside repo only)")
            # 7. clean: a junction inside the pack folder is removed, its target survives
            outside = os.path.join(tmp, "outside")
            os.makedirs(outside)
            keep = os.path.join(outside, "keep.txt")
            with open(keep, "w") as f:
                f.write("x")
            link = os.path.join(cache, "tpack", "link")
            if os.name == "nt":
                subprocess.run(["cmd", "/c", "mklink", "/J", link, outside], check=True, capture_output=True)
            else:
                os.symlink(outside, link)
            os.environ["YR_MOTION_EMBED_CACHE"] = os.path.join(tmp, "embed_cache")  # never the real one
            os.environ["YR_AUDIO_GEN_CACHE"] = os.path.join(tmp, "audio_cache")
            os.makedirs(os.environ["YR_AUDIO_GEN_CACHE"])
            with open(os.path.join(os.environ["YR_AUDIO_GEN_CACHE"], "x.wav"), "wb") as f:
                f.write(b"1234")
            m = {"packs": {"t": pack, "tt": terms, "tb": bad}}
            rep = y.clean(["t", "tt", "tb"], m, cache, include_audio=True, out=quiet)
            assert os.path.exists(keep), "junction target deleted"
            assert not any(os.path.exists(os.path.join(cache, d)) for d in ("tpack", "tterms", "tbad"))
            assert not os.path.exists(os.environ["YR_AUDIO_GEN_CACHE"]) and rep["bytes_freed"] > 300_000
            checks.append("clean (junction not followed, audio cache)")
        finally:
            srv.shutdown()
            os.environ.pop("YR_AUDIO_GEN_CACHE", None)
            os.environ.pop("YR_MOTION_EMBED_CACHE", None)
    # 7b. AI SBOM release gate fails closed
    ok = _sbom()
    assert y.release_block_reasons(ok) == []
    dep = {"id": "base/x", "license": dict(ok["weights_license"])}
    assert y.release_block_reasons(dict(ok, base_model=[dep])) == []
    for bad in (_sbom("experimental_only"), dict(ok, commercial_tier="prod"), dict(ok, base_model="unverified"),
                dict(ok, distilled_from="unverified"), dict(ok, weights_license=dict(ok["weights_license"], spdx="unverified")),
                dict(ok, base_model=[dict(dep, license=dict(dep["license"], verified=""))]),
                dict(ok, base_model=[{"id": "base/x"}]), dict(ok, code_license=dict(ok["code_license"], waived="yes")),
                dict(ok, base_model=None), *({k: v for k, v in ok.items() if k != drop} for drop in y.SBOM_KEYS)):
        assert y.release_block_reasons(bad), bad
    with tempfile.TemporaryDirectory(prefix="yr_gate_test_") as tmp:
        base = {"title": "g", "status": "available", "local_only": True, "redistributable": False,
                "license": {"spdx": "MIT", "class": "permissive", "requires_acceptance": False},
                "files": [{"path": "w.bin", "url": "https://example.invalid/w.bin",
                           "sha256": hashlib.sha256(b"w").hexdigest(), "size": 1}]}
        man = {"schema_version": 1, "allowed_licenses": ["MIT"], "packs": {
            "ok": dict(base, install_dir="ok", **_sbom()), "exp": dict(base, install_dir="exp", **_sbom("experimental_only"))}}
        mpath = os.path.join(tmp, "packs.json")
        with open(mpath, "w", encoding="utf-8") as f:
            json.dump(man, f)
        for pid in man["packs"]:
            os.makedirs(os.path.join(tmp, "cache", pid))
            with open(os.path.join(tmp, "cache", pid, "w.bin"), "wb") as f:
                f.write(b"w")

        def verify(*extra):
            return subprocess.run([sys.executable, "-P", os.path.join(y.REPO, "scripts", "yunreal.py"), "setup", "--verify",
                                   "--manifest", mpath, "--cache-root", os.path.join(tmp, "cache"), *extra],
                                  capture_output=True, text=True)
        assert verify("--packs", "ok").returncode == 0
        r = verify("--packs", "exp")
        assert r.returncode == 5 and "BLOCKED" in r.stderr, (r.returncode, r.stderr)
        assert verify().returncode == 5  # an installed blocked pack fails the unfiltered verify too
        del man["packs"]["ok"]["base_model"]
        with open(mpath, "w", encoding="utf-8") as f:
            json.dump(man, f)
        assert verify("--packs", "ok").returncode == 2  # missing field: manifest invalid
    checks.append("AI SBOM release gate (fail closed)")
    # 8. the real manifest validates
    m = y.load_manifest()
    assert "tts" in m["packs"] and m["packs"]["tts"]["status"] == "available"
    for pid, p in m["packs"].items():  # every downloadable pack is releasable, every planned one is blocked
        assert bool(y.release_block_reasons(p)) == (p["status"] == "planned"), (pid, y.release_block_reasons(p))
    assert y.validate_manifest({"schema_version": 1, "allowed_licenses": ["MIT"], "packs": {"g": {
        "title": "g", "status": "available", "local_only": False, "redistributable": True, "install_dir": "g",
        "license": {"spdx": "GPL-3.0-only", "class": "permissive", "requires_acceptance": False}, "files": []}}})
    checks.append("manifest validation")
    print(json.dumps({"self_test": "ok", "checks": checks}))
    return 0


if __name__ == "__main__":
    sys.exit(run())
