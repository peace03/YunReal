#!/usr/bin/env python3
"""Adapter between a remote TRELLIS.2 worker and `yunreal_cli trellis import` (see CONTRACT.md).

Default mode is offline: `unpack` turns a saved worker response into files (no network at all).
`generate` calls a worker and only runs when a URL is given with --url or YUNREAL_TRELLIS_URL.
Standard library only.
"""

import argparse
import base64
import hashlib
import json
import os
import re
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

SCHEMA_VERSION = "1"
ENDPOINT = "/v1/trellis2/generations"
MAX_ARTIFACT_BYTES = 256 * 1024 * 1024
MAX_RESPONSE_BYTES = 512 * 1024 * 1024
MAX_IMAGE_BYTES = 32 * 1024 * 1024
LOOPBACK_HOSTS = {"127.0.0.1", "localhost", "::1"}
TEXTURE_ROLES = ("albedo", "normal", "metallic_roughness", "emissive", "occlusion")
SAFE_NAME = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.-]{0,95}")


class BridgeError(Exception):
    pass


def _check_url(url):
    parts = urllib.parse.urlsplit(url)
    if parts.username or parts.password:
        raise BridgeError("The worker URL must not carry credentials; use YUNREAL_TRELLIS_TOKEN.")
    if parts.scheme == "https" and parts.hostname:
        return url.rstrip("/")
    if parts.scheme == "http" and parts.hostname in LOOPBACK_HOSTS:
        return url.rstrip("/")
    raise BridgeError("The worker URL must be https (plain http only for localhost).")


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    # A redirect would send the image (and token) to a host nobody configured.
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def request_generation(url, image_path, options, timeout):
    image = Path(image_path)
    if image.suffix.lower() not in (".png", ".jpg", ".jpeg"):
        raise BridgeError("The input image must be .png or .jpg.")
    if image.stat().st_size > MAX_IMAGE_BYTES:
        raise BridgeError("The input image is larger than 32 MiB.")
    body = {
        "schema_version": SCHEMA_VERSION,
        "image_name": "input" + image.suffix.lower(),  # never leak the local file name
        "image_base64": base64.b64encode(image.read_bytes()).decode("ascii"),
        "options": options,
    }
    headers = {"Content-Type": "application/json", "User-Agent": "yunreal-trellis-bridge"}
    token = os.environ.get("YUNREAL_TRELLIS_TOKEN")
    if token:
        headers["Authorization"] = "Bearer " + token
    request = urllib.request.Request(
        _check_url(url) + ENDPOINT, data=json.dumps(body).encode("utf-8"), headers=headers, method="POST")
    try:
        with urllib.request.build_opener(_NoRedirect).open(request, timeout=timeout) as response:
            data = response.read(MAX_RESPONSE_BYTES + 1)
    except urllib.error.HTTPError as error:
        raise BridgeError(f"The worker answered HTTP {error.code}.") from error
    except (urllib.error.URLError, TimeoutError, OSError) as error:
        raise BridgeError(f"The worker is unreachable: {getattr(error, 'reason', error)}") from error
    if len(data) > MAX_RESPONSE_BYTES:
        raise BridgeError("The worker response is larger than 512 MiB.")
    return parse_response(data)


def parse_response(data):
    try:
        response = json.loads(data)
    except (ValueError, RecursionError) as error:
        raise BridgeError("The worker response is not JSON.") from error
    if not isinstance(response, dict) or response.get("schema_version") != SCHEMA_VERSION:
        raise BridgeError("Unsupported response schema_version.")
    if response.get("status") != "succeeded":
        raise BridgeError(f"Generation failed: {str(response.get('error'))[:500]}")
    return response


def unpack(response, out_dir):
    """Verifies every artifact, then writes them. Returns {role: path}."""
    artifacts = response.get("artifacts")
    if not isinstance(artifacts, list) or not 1 <= len(artifacts) <= 1 + len(TEXTURE_ROLES):
        raise BridgeError("artifacts must list the model and at most five textures.")
    files = {}
    names = set()
    for item in artifacts:
        if not isinstance(item, dict):
            raise BridgeError("An artifact is not an object.")
        role, name = item.get("role"), item.get("file_name")
        if role != "model" and role not in TEXTURE_ROLES:
            raise BridgeError(f"Unknown artifact role: {role!r}")
        suffixes = (".glb",) if role == "model" else (".png", ".jpg", ".jpeg")
        if not isinstance(name, str) or not SAFE_NAME.fullmatch(name) or ".." in name \
                or not name.lower().endswith(suffixes):
            raise BridgeError(f"Unsafe or unsupported file_name: {name!r}")
        if role in files or name.lower() in names:
            raise BridgeError(f"Duplicate artifact: {role}")
        names.add(name.lower())
        encoded = item.get("data_base64")
        if not isinstance(encoded, str) or len(encoded) > (MAX_ARTIFACT_BYTES + 2) // 3 * 4:
            raise BridgeError(f"{name}: data_base64 is missing or too large.")
        try:
            data = base64.b64decode(encoded, validate=True)
        except ValueError as error:
            raise BridgeError(f"{name}: invalid base64.") from error
        if len(data) != item.get("size_bytes") or hashlib.sha256(data).hexdigest() != item.get("sha256"):
            raise BridgeError(f"{name}: size or sha256 mismatch.")
        files[role] = (name, data)
    if "model" not in files:
        raise BridgeError("The response has no model artifact.")

    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    written, created = {}, []
    try:
        for role, (name, data) in files.items():
            target = out / name
            # Exclusive create: never follows a planted link and never replaces a file.
            with open(target, "xb") as stream:
                created.append(target)
                stream.write(data)
            written[role] = target
    except OSError as error:
        for path in created:
            path.unlink(missing_ok=True)
        raise BridgeError(f"Cannot write artifacts (use an empty folder): {error.strerror}") from error
    return written


def import_command(cli, written, out_dir, extra):
    command = [str(cli), "trellis", "import", str(written["model"]), "--out", str(out_dir)]
    for role in TEXTURE_ROLES:
        if role in written:
            command += ["--" + role.replace("_", "-"), str(written[role])]
    return command + extra


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("unpack", "generate"):
        sub = commands.add_parser(name)
        sub.add_argument("--download-dir", required=True, help="empty folder for the worker artifacts")
        sub.add_argument("--import-to", help="run yunreal_cli trellis import into this folder")
        sub.add_argument("--cli", default=os.environ.get("YUNREAL_CLI", "yunreal_cli"))
        sub.add_argument("--max-triangles", type=int, default=30000)
        sub.add_argument("--name")
    commands.choices["unpack"].add_argument("--response", required=True, help="saved worker response (JSON)")
    generate = commands.choices["generate"]
    generate.add_argument("--image", required=True)
    generate.add_argument("--url", default=os.environ.get("YUNREAL_TRELLIS_URL"))
    generate.add_argument("--seed", type=int, default=0)
    generate.add_argument("--resolution", type=int, choices=(512, 1024, 1536), default=1024)
    generate.add_argument("--timeout", type=float, default=600.0)
    args = parser.parse_args(argv)

    try:
        if args.command == "generate":
            if not args.url:
                raise BridgeError("No worker URL: pass --url or set YUNREAL_TRELLIS_URL. Nothing was sent.")
            response = request_generation(args.url, args.image, {
                "seed": args.seed, "resolution": args.resolution,
                "decimation_target": 1000000, "texture_size": 2048, "texture_format": "png",
            }, args.timeout)
        else:
            path = Path(args.response)
            if path.stat().st_size > MAX_RESPONSE_BYTES:
                raise BridgeError("The response file is larger than 512 MiB.")
            response = parse_response(path.read_bytes())
        written = unpack(response, args.download_dir)
        if args.import_to:
            extra = ["--max-triangles", str(args.max_triangles)]
            if args.name:
                extra += ["--name", args.name]
            return subprocess.run(import_command(args.cli, written, args.import_to, extra), check=False).returncode
        print(json.dumps({"ok": True, "files": {role: path.name for role, path in written.items()}}))
        return 0
    except (BridgeError, OSError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
