# Item 214 (Phase E4) measurements on the release player (built with -DYR_ENABLE_EFFEKSEER=ON) through MCP:
#   convert    : vfx.convert_efkefc of the three effects -> effects/converted (+ reports).
#   effekseer  : scenes e4_none / e4_one / e4_ten / e4_trio / e4_trio_converted, validation layer on:
#                render.profile_frame (300 frames p50 + 9 single-frame pass samples, median
#                effekseer_draw), vfx.effekseer_status (pipelines after prewarm vs after drawing,
#                CPU update / record ms, Effekseer heap), VRAM, validation errors, captures.
#   determinism: e4_trio / e4_ten captured in two fresh sessions each -> pixel diff.
#   cpu_threads: validation off, Effekseer worker threads 0 vs 4 -> frame p50, update / record / DrawSets ms.
#   materials  : material.graph_bake of the five graphs + untiled control + .ptex at 512 (GPU vs CPU,
#                seam, conditioner) and 1024 (CPU 16 threads / 1 thread, GPU), contact sheets.
#   python -P docs/experiments/phase_e4/tools/e4_measure.py [--exe ...] [--only convert,effekseer,determinism,cpu_threads,materials]
# Raw: out/ (git-ignored), summary: results/e4_summary.json, shots: shots/ (+ %LOCALAPPDATA%/YunReal/phase_e4_shots).
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import time

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
E4 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E4, "..", "..", ".."))
REL = "docs/experiments/phase_e4"
OUT = os.path.join(E4, "out")
RESULTS = os.path.join(E4, "results")
SHOTS = os.path.join(E4, "shots")
SHOT_COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e4_shots")
EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
GRAPHS = ["e4_scratched_paint", "e4_stained_concrete", "e4_dusty_plastic", "e4_edge_wear", "e4_rust"]
LABELS = {"e4_scratched_paint": "긁힘", "e4_stained_concrete": "얼룩", "e4_dusty_plastic": "먼지", "e4_edge_wear": "모서리 마모",
          "e4_rust": "녹", "e4_rust_untiled": "녹(타일링 끔, 대조)", "e4_rust_mm": "녹(.ptex)"}


def vk_env():
    env = dict(os.environ)
    sdk = env.get("VULKAN_SDK") or ""
    if not sdk:
        root = os.path.join(env.get("LOCALAPPDATA", ""), "YunReal", "VulkanSDK")
        if os.path.isdir(root):
            sdk = os.path.join(root, sorted(os.listdir(root))[-1])
    if sdk and os.path.isdir(os.path.join(sdk, "Bin")):
        env["VK_ADD_LAYER_PATH"] = os.path.join(sdk, "Bin")
        env["PATH"] = os.path.join(sdk, "Bin") + os.pathsep + env.get("PATH", "")
    return env


class Session:
    def __init__(self, exe, scene, log_name, validation=True, extra_env=None):
        os.makedirs(OUT, exist_ok=True)
        self.log_path = os.path.join(OUT, log_name)
        self.log = open(self.log_path, "w", encoding="utf-8", errors="replace")
        cmd = [exe, "--mcp", "--scene", scene, "--width", "1920", "--height", "1080"]
        if not validation:
            cmd.append("--no-validation")
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1, env={**vk_env(), **(extra_env or {})})
        self.i = 0
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.i += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.i, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited, see {self.log_path}")
        return json.loads(line)

    def call(self, tool, args=None):
        r = self.rpc("tools/call", {"name": tool, "arguments": args or {}})
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if res.get("isError", True):
            raise RuntimeError(f"{tool}: {text[:400]} {r.get('error')}")
        return json.loads(text) if text[:1] in "{[" else text

    def close(self):
        self.p.stdin.close()
        self.p.wait(timeout=180)
        self.log.close()
        with open(self.log_path, encoding="utf-8", errors="replace") as f:
            return sum(1 for line in f if "VUID" in line or "Validation Error" in line)


def profile(s):
    long = s.call("render.profile_frame", {"frames": 300})
    samples = [s.call("render.profile_frame", {"frames": 1}) for _ in range(9)]
    passes = {}
    for smp in samples:
        ms = {}
        for ps in smp.get("passes", []):
            ms[ps["pass_name"]] = ms.get(ps["pass_name"], 0.0) + ps["gpu_time_ms"]
        for k, v in ms.items():
            passes.setdefault(k, []).append(v)
    return {"p50_ms": long.get("p50_ms"), "p95_ms": long.get("p95_ms"), "gpu_ms": statistics.median(x.get("total_gpu_ms", 0.0) for x in samples),
            "cpu_ms": statistics.median(x.get("total_cpu_ms", 0.0) for x in samples),
            "effekseer_draw_ms": statistics.median(passes["effekseer_draw"]) if "effekseer_draw" in passes else None,
            "effekseer_draw_samples": passes.get("effekseer_draw"),
            "vfx_ms": statistics.median(passes["vfx_effects"]) if "vfx_effects" in passes else None,
            "vram_used_mb": long.get("vram_used_mb"), "validation_errors": long.get("validation_errors"),
            "validation_layer_active": long.get("validation_layer_active"),
            "passes": {k: statistics.median(v) for k, v in passes.items()}}


def scene_path(name):
    return f"{REL}/scenes/{name}.yun.scene.json"


def capture(s, tag, frames=120):
    d = f"{REL}/out/cap/{tag}"
    r = s.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames, "output_dir": d})
    return os.path.join(REPO, r[0]) if not os.path.isabs(r[0]) else r[0]


def convert(exe, summary):
    # .efkefc -> engine VFX recipe (vfx.convert_efkefc); the committed copies drop the absolute $schema line.
    s = Session(exe, scene_path("e4_none"), "convert_stderr.log", validation=False)
    res = {}
    try:
        for name in ("e4_spark_fountain", "e4_ribbon_spiral", "e4_track_comet"):
            dst = os.path.join(E4, "effects", "converted", f"{name}.yun.vfx.json")
            r = s.call("vfx.convert_efkefc", {"source_path": f"../effects/{name}.efkefc", "output_path": f"../effects/converted/{name}.yun.vfx.json",
                                              "name": name})
            with open(dst, encoding="utf-8") as f:
                lines = [line for line in f if '"$schema"' not in line]
            with open(dst, "w", encoding="utf-8", newline="\n") as f:
                f.writelines(lines)
            res[name] = r.get("report", r)
            print("convert", name, json.dumps([(l.get("layer"), l.get("count"), l.get("alive_estimate")) for l in res[name].get("layer_reports", [])]), flush=True)
    finally:
        s.close()
    summary["convert"] = res


def effekseer(exe, summary):
    out = {}
    for name in ("e4_none", "e4_one", "e4_ten", "e4_trio", "e4_trio_converted"):
        s = Session(exe, scene_path(name), f"{name}_stderr.log")
        try:
            png = capture(s, name)
            st0 = s.call("vfx.effekseer_status")
            prof = profile(s)
            st1 = s.call("vfx.effekseer_status")
        finally:
            vuid = s.close()
        out[name] = {"profile": prof, "status_after_capture": st0, "status_after_profile": st1, "stderr_validation_lines": vuid,
                     "capture": os.path.relpath(png, REPO).replace("\\", "/")}
        print(name, json.dumps({k: prof[k] for k in ("p50_ms", "gpu_ms", "effekseer_draw_ms", "vram_used_mb", "validation_errors",
                                                    "validation_layer_active")}), "inst", st1.get("instances"),
              "pipes", st1.get("prewarm_pipelines"), "->", st1.get("pipelines"), "vuid", vuid, flush=True)
    summary["effekseer"] = out


def fidelity(summary):
    # Converter fidelity: pixels the effect changes (max channel delta > 8 vs the empty scene) per screen
    # region (fountain | ribbons | tracks, split by x), Effekseer runtime vs converted engine VFX.
    cap = os.path.join(OUT, "cap")
    load = lambda tag: np.asarray(Image.open(os.path.join(cap, tag, "lit.png")).convert("RGB"), dtype=np.int16)
    none = load("e4_none")
    res = {}
    for tag in ("e4_trio", "e4_trio_converted"):
        mask = np.abs(load(tag) - none).max(axis=2) > 8
        w = mask.shape[1]
        cuts = {"fountain": (0, int(w * 0.427)), "ribbons": (int(w * 0.427), int(w * 0.583)), "tracks": (int(w * 0.583), w)}
        res[tag] = {k: int(mask[:, a:b].sum()) for k, (a, b) in cuts.items()}
    summary["converter_fidelity_pixels"] = res
    print("fidelity", res, flush=True)


def determinism(exe, summary):
    res = {}
    for scene in ("e4_trio", "e4_ten"):  # default 4 Effekseer worker threads; e4_ten crosses the chunk-parallel threshold
        pngs = []
        for run in (1, 2):
            s = Session(exe, scene_path(scene), f"det_{scene}_{run}_stderr.log")
            try:
                pngs.append(capture(s, f"det_{scene}_{run}", frames=150))
            finally:
                s.close()
        a = np.asarray(Image.open(pngs[0]).convert("RGBA"), dtype=np.int16)
        b = np.asarray(Image.open(pngs[1]).convert("RGBA"), dtype=np.int16)
        d = np.abs(a - b).max(axis=2)
        res[scene] = {"frames": 150, "differing_pixels": int((d > 0).sum()), "max_abs_diff": int(d.max())}
    summary["determinism"] = res
    print("determinism", res, flush=True)


def cpu_threads(exe, summary):
    # Validation off: frame p50 and Effekseer CPU (update / record, Effekseer's own DrawSets) vs worker threads.
    res = {}
    for threads in ("0", "4"):
        for name in ("e4_none", "e4_one", "e4_ten"):
            s = Session(exe, scene_path(name), f"cpu_{name}_{threads}_stderr.log", validation=False,
                        extra_env={"YR_EFFEKSEER_THREADS": threads})
            try:
                s.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 120,
                                              "output_dir": f"{REL}/out/cap/cpu_{name}_{threads}"})
                runs = []
                for _ in range(3):
                    long = s.call("render.profile_frame", {"frames": 300})
                    st = s.call("vfx.effekseer_status")
                    runs.append({"p50_ms": long.get("p50_ms"), "p95_ms": long.get("p95_ms"), "update_ms": st.get("update_ms"),
                                 "record_ms": st.get("record_ms"), "draw_sets_ms": st.get("draw_sets_ms"),
                                 "draw_wait_ms": st.get("draw_wait_ms"), "instances": st.get("instances")})
            finally:
                s.close()
            med = {k: statistics.median(r[k] or 0.0 for r in runs) for k in runs[0]}
            res[f"{name}_t{threads}"] = med
            print("cpu", name, "threads", threads, json.dumps(med), flush=True)
    summary["cpu_threads"] = res


def materials(exe, summary):
    s = Session(exe, scene_path("e4_none"), "materials_stderr.log", validation=True)
    res = {}
    try:
        for g in GRAPHS + ["e4_rust_untiled", "e4_rust_mm"]:
            src = f"../graphs/{g}.ptex" if g.endswith("_mm") else f"../graphs/{g}.yrmatgraph.json"
            r512 = s.call("material.graph_bake", {"graph_path": src, "size": 512, "gpu": True, "runs": 3,
                                                  "output_dir": f"../out/mat512/{g}", "slang_path": f"../out/slang/{g}.slang"})
            r1024 = s.call("material.graph_bake", {"graph_path": src, "size": 1024, "gpu": True, "runs": 3,
                                                   "output_dir": f"../out/mat1024/{g}"})
            r1024_1t = s.call("material.graph_bake", {"graph_path": src, "size": 1024, "threads": 1, "runs": 1}) if g == "e4_rust" else None
            res[g] = {"bake512": r512, "bake1024": r1024, "bake1024_1thread": r1024_1t}
            e = r1024["export_report"]
            print(g, "seamA", round(r1024["albedo_seam"]["excess"], 3), "cpu1024", round(r1024["cpu_ms"]), "gpu1024",
                  round(r1024["gpu"]["gpu_ms"], 2), "compile", round(r1024["gpu"]["compile_ms"]), "maxdiff512", r512["gpu"]["max_abs_diff"],
                  "cond", e["conditioner_passed"], flush=True)
    finally:
        vuid = s.close()
    summary["materials"] = res
    summary["materials_validation_lines"] = vuid


def font():
    for f in ("C:/Windows/Fonts/malgun.ttf", "C:/Windows/Fonts/arial.ttf"):
        if os.path.isfile(f):
            from PIL import ImageFont
            return ImageFont.truetype(f, 20)
    return None


def shots(summary):
    os.makedirs(SHOTS, exist_ok=True)
    os.makedirs(SHOT_COPY, exist_ok=True)
    fnt = font()
    eff = summary.get("effekseer", {})
    for tag, name in (("before_none", "e4_none"), ("after_effekseer_trio", "e4_trio"), ("after_converted_trio", "e4_trio_converted"),
                      ("after_effekseer_ten", "e4_ten")):
        if name in eff:
            src = os.path.join(REPO, eff[name]["capture"])
            im = Image.open(src).convert("RGB").resize((960, 540), Image.LANCZOS)
            im.save(os.path.join(SHOTS, f"e4_{tag}.jpg"), quality=90)
            shutil.copy(src, os.path.join(SHOT_COPY, f"e4_{tag}.png"))
    mats = summary.get("materials")
    if mats:
        names = list(mats.keys())
        cell = 256
        sheet = Image.new("RGB", (cell * len(names), cell * 3 + 34), (20, 20, 20))
        dr = ImageDraw.Draw(sheet)
        for i, g in enumerate(names):
            d = os.path.join(OUT, "mat1024", g)
            for row, m in enumerate(("albedo", "normal", "orm")):
                im = Image.open(os.path.join(d, f"{g}_{m}.png")).convert("RGB").resize((cell, cell), Image.LANCZOS)
                sheet.paste(im, (i * cell, 34 + row * cell))
            dr.text((i * cell + 6, 6), LABELS.get(g, g), fill=(255, 255, 255), font=fnt)
        sheet.save(os.path.join(SHOTS, "e4_material_sheet.jpg"), quality=90)
        sheet.save(os.path.join(SHOT_COPY, "e4_material_sheet.png"))
        # 2 x 2 tiling of the tileable rust vs the untiled control (seam check by eye).
        pair = Image.new("RGB", (1024 + 16, 512 + 34), (20, 20, 20))
        dr = ImageDraw.Draw(pair)
        for k, g in enumerate(("e4_rust", "e4_rust_untiled")):
            a = Image.open(os.path.join(OUT, "mat1024", g, f"{g}_albedo.png")).convert("RGB").resize((256, 256), Image.LANCZOS)
            for y in range(2):
                for x in range(2):
                    pair.paste(a, (k * (512 + 16) + x * 256, 34 + y * 256))
            seam = mats[g]["bake1024"]["albedo_seam"]["excess"]
            dr.text((k * (512 + 16) + 6, 6), f"{LABELS[g]}  2x2, 이음매 초과 ΔE {seam:.2f}", fill=(255, 255, 255), font=fnt)
        pair.save(os.path.join(SHOTS, "e4_rust_tiling_2x2.jpg"), quality=90)
        pair.save(os.path.join(SHOT_COPY, "e4_rust_tiling_2x2.png"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=EXE)
    ap.add_argument("--only", default="convert,effekseer,determinism,cpu_threads,materials")
    a = ap.parse_args()
    os.makedirs(RESULTS, exist_ok=True)
    path = os.path.join(RESULTS, "e4_summary.json")
    summary = json.load(open(path, encoding="utf-8")) if os.path.isfile(path) else {}
    t0 = time.time()
    only = a.only.split(",")
    if "convert" in only:
        convert(a.exe, summary)
    if "effekseer" in only:
        effekseer(a.exe, summary)
    if "effekseer" in only:
        fidelity(summary)
    if "determinism" in only:
        determinism(a.exe, summary)
    if "cpu_threads" in only:
        cpu_threads(a.exe, summary)
    if "materials" in only:
        materials(a.exe, summary)
    shots(summary)
    summary["seconds"] = round(time.time() - t0, 1)
    text = json.dumps(summary, indent=1, ensure_ascii=False)
    for root in (REPO, REPO.replace("\\", "/"), REPO.replace("\\", "\\\\")):  # no machine paths in the committed summary
        text = text.replace(root + "/", "").replace(root + "\\\\", "").replace(root, ".")
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    print("wrote", path)


if __name__ == "__main__":
    main()
