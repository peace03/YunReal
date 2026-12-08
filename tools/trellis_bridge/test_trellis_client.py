"""Offline E2E of the TRELLIS bridge adapter: a mock worker on 127.0.0.1 only.

YUNREAL_CLI=<path to yunreal_cli> also runs the real conversion on the downloaded files.
"""

import base64
import contextlib
import hashlib
import io
import json
import os
import socket
import struct
import tempfile
import threading
import unittest
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest import mock

import trellis_client


def png(width, height, rgba):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    rows = (b"\x00" + bytes(rgba) * width) * height
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def grid_glb(cells):
    """A flat (cells x cells) grid without normals or tangents: 2 * cells^2 triangles."""
    n = cells + 1
    positions = b"".join(struct.pack("<3f", x / cells, y / cells, 0.0) for y in range(n) for x in range(n))
    uvs = b"".join(struct.pack("<2f", x / cells, 1 - y / cells) for y in range(n) for x in range(n))
    indices = b""
    for y in range(cells):
        for x in range(cells):
            a = y * n + x
            indices += struct.pack("<6I", a, a + 1, a + n + 1, a, a + n + 1, a + n)
    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2}]}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": n * n, "type": "VEC3",
             "min": [0, 0, 0], "max": [1, 1, 0]},
            {"bufferView": 1, "componentType": 5126, "count": n * n, "type": "VEC2"},
            {"bufferView": 2, "componentType": 5125, "count": cells * cells * 6, "type": "SCALAR"}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(positions)},
            {"buffer": 0, "byteOffset": len(positions), "byteLength": len(uvs)},
            {"buffer": 0, "byteOffset": len(positions) + len(uvs), "byteLength": len(indices)}],
        "buffers": [{"byteLength": len(positions) + len(uvs) + len(indices)}],
    }
    text = json.dumps(document).encode()
    text += b" " * (-len(text) % 4)
    binary = positions + uvs + indices
    return (struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(binary))
            + struct.pack("<I4s", len(text), b"JSON") + text + struct.pack("<I4s", len(binary), b"BIN\x00") + binary)


def artifact(role, name, data):
    return {"role": role, "file_name": name, "size_bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
            "data_base64": base64.b64encode(data).decode()}


def response(*artifacts):
    return {"schema_version": "1", "status": "succeeded", "artifacts": list(artifacts)}


GOOD = response(artifact("model", "model.glb", grid_glb(60)),
                artifact("albedo", "albedo.png", png(16, 16, (200, 90, 40, 255))),
                artifact("normal", "normal.png", png(16, 16, (128, 128, 255, 255))))


class Worker(BaseHTTPRequestHandler):
    received = []
    status = 200
    payload = GOOD

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        Worker.received.append((self.path, dict(self.headers), json.loads(body)))
        data = json.dumps(Worker.payload).encode()
        self.send_response(Worker.status)
        if Worker.status == 302:
            self.send_header("Location", "http://127.0.0.1:1/elsewhere")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


def run(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = trellis_client.main(argv)
    return code, out.getvalue(), err.getvalue()


class BridgeTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.dir = Path(self.temp.name)
        self.image = self.dir / "concept.png"
        self.image.write_bytes(png(4, 4, (1, 2, 3, 255)))
        Worker.received, Worker.status, Worker.payload = [], 200, GOOD
        self.environment = mock.patch.dict(os.environ, {"NO_PROXY": "127.0.0.1,localhost"})
        self.environment.start()
        os.environ.pop("YUNREAL_TRELLIS_URL", None)
        os.environ.pop("YUNREAL_TRELLIS_TOKEN", None)

    def tearDown(self):
        self.environment.stop()
        self.temp.cleanup()

    @contextlib.contextmanager
    def worker(self):
        server = ThreadingHTTPServer(("127.0.0.1", 0), Worker)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield f"http://127.0.0.1:{server.server_address[1]}"
        finally:
            server.shutdown()
            server.server_close()

    def test_without_a_url_nothing_touches_the_network(self):
        with mock.patch.object(socket.socket, "connect", side_effect=AssertionError("network used")):
            code, _, err = run(["generate", "--image", str(self.image), "--download-dir", str(self.dir / "a")])
            self.assertEqual(code, 1)
            self.assertIn("Nothing was sent", err)
            saved = self.dir / "response.json"
            saved.write_text(json.dumps(GOOD))
            os.environ["YUNREAL_TRELLIS_URL"] = "https://worker.invalid"  # unpack must ignore it
            code, out, _ = run(["unpack", "--response", str(saved), "--download-dir", str(self.dir / "b")])
        self.assertEqual(code, 0)
        self.assertIn("model.glb", out)

    def test_rejects_unsafe_urls_and_responses(self):
        for url in ("http://example.com", "file:///etc/passwd", "https://user:pw@host"):
            with self.assertRaises(trellis_client.BridgeError):
                trellis_client._check_url(url)
        model = artifact("model", "model.glb", b"glTF")
        bad = [
            response(dict(model, file_name="../model.glb")),
            response(dict(model, file_name="C:model.glb")),
            response(dict(model, file_name="model.exe")),
            response(dict(model, sha256="0" * 64)),
            response(dict(model, role="script")),
            response(artifact("albedo", "a.png", b"x")),
            response(model, model),
        ]
        for index, item in enumerate(bad):
            with self.subTest(index), self.assertRaises(trellis_client.BridgeError):
                trellis_client.unpack(item, self.dir / f"bad{index}")
        self.assertEqual(list(self.dir.glob("bad*/*")), [])

    def test_existing_files_are_never_replaced_and_partial_writes_are_removed(self):
        out = self.dir / "out"
        out.mkdir()
        (out / "albedo.png").write_bytes(b"keep")
        with self.assertRaises(trellis_client.BridgeError):
            trellis_client.unpack(GOOD, out)
        self.assertEqual((out / "albedo.png").read_bytes(), b"keep")
        self.assertEqual([p.name for p in out.iterdir()], ["albedo.png"])

    def test_redirects_and_failures_are_errors(self):
        for status, payload in ((302, GOOD), (500, GOOD),
                                (200, {"schema_version": "1", "status": "failed", "error": "out of memory"})):
            Worker.status, Worker.payload = status, payload
            with self.subTest(status), self.worker() as url, self.assertRaises(trellis_client.BridgeError):
                trellis_client.request_generation(url, self.image, {}, 10)

    def test_mock_worker_to_engine_assets(self):
        os.environ["YUNREAL_TRELLIS_TOKEN"] = "test-token"
        argv = ["generate", "--image", str(self.image), "--download-dir", str(self.dir / "download")]
        cli = os.environ.get("YUNREAL_CLI")
        if cli:
            argv += ["--cli", cli, "--import-to", str(self.dir / "assets"), "--name", "rock",
                     "--max-triangles", "1000"]
        with self.worker() as url:
            code, _, err = run(argv + ["--url", url])
        self.assertEqual(code, 0, err)
        path, headers, body = Worker.received[0]
        self.assertEqual(path, "/v1/trellis2/generations")
        self.assertEqual(headers["Authorization"], "Bearer test-token")
        self.assertEqual(body["image_name"], "input.png")
        self.assertEqual(body["options"]["texture_format"], "png")
        if not cli:
            return
        assets = self.dir / "assets"
        report = json.loads((assets / "rock.bridge_report.json").read_text(encoding="utf-8"))
        self.assertEqual(report["source"]["triangles"], 7200)
        self.assertLessEqual(report["output"]["triangles"], 1000)
        material = json.loads((assets / "rock.yun.mat.json").read_text(encoding="utf-8"))
        self.assertEqual(material["textures"]["normal"]["path"], "rock_normal.dds")
        self.assertTrue((assets / "rock_albedo.dds").read_bytes().startswith(b"DDS "))


if __name__ == "__main__":
    unittest.main()
