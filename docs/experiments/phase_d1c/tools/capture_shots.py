# Item 205 visual evidence (1920x1080 lit): Skyline 42 unit 4207 without / with the forensic layer,
# scan ID mask vs stencil-like jittered mask, hologram depth pre-pass vs plain additive, the glass
# pane breaking (pre-fractured shards) and the timeline scrubbed back to mid-fall. PNGs land in
# out/cap; the committed JPEGs in shots/ and a copy of every shot in
# %LOCALAPPDATA%/YunReal/phase_d1c_shots (kept until the owner approves).
#   python -P docs/experiments/phase_d1c/tools/capture_shots.py
import os
import shutil
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import REPO, Session  # noqa: E402

D1C = os.path.join(REPO, "docs", "experiments", "phase_d1c")
CAP_REL = "docs/experiments/phase_d1c/out/cap"
SHOTS = os.path.join(D1C, "shots")
COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_d1c_shots")
SCENE = "samples/skyline42/skyline42_d1c{}.yun.scene.json"


def save(img, name, quality=90):
    out = os.path.join(SHOTS, f"{name}.jpg")
    img.convert("RGB").save(out, quality=quality)
    shutil.copy2(out, os.path.join(COPY, f"{name}.jpg"))
    print(out, flush=True)
    return out


def grab(s, name, cam=None, frames=48):
    out = f"{CAP_REL}/shot_{name}"
    args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames, "output_dir": out}
    if cam:
        args["camera_entity"] = cam
    s.call("render.capture_aov", **args)
    src = os.path.join(REPO, out)
    png = next(os.path.join(src, f) for f in sorted(os.listdir(src)) if f.endswith(".png"))
    save(Image.open(png), name)
    return png


def pair(a, b, name, labels=None):
    x, y = Image.open(a), Image.open(b)
    w, h = x.size[0] // 2, x.size[1] // 2
    sheet = Image.new("RGB", (w * 2 + 8, h), (255, 255, 255))
    sheet.paste(x.convert("RGB").resize((w, h), Image.LANCZOS), (0, 0))
    sheet.paste(y.convert("RGB").resize((w, h), Image.LANCZOS), (w + 8, 0))
    return save(sheet, name)


def crop_pair(a, b, box, name, zoom=2):
    x, y = Image.open(a), Image.open(b)
    w, h = (box[2] - box[0]) * zoom, (box[3] - box[1]) * zoom
    sheet = Image.new("RGB", (w * 2 + 8, h), (255, 255, 255))
    sheet.paste(x.convert("RGB").crop(box).resize((w, h), Image.LANCZOS), (0, 0))
    sheet.paste(y.convert("RGB").crop(box).resize((w, h), Image.LANCZOS), (w + 8, 0))
    return save(sheet, name, quality=92)


def main():
    os.makedirs(SHOTS, exist_ok=True)
    os.makedirs(COPY, exist_ok=True)
    log = os.path.join(D1C, "out", "capture.log")
    # 1. Before: the room without forensic components.
    s = Session(SCENE.format("_base"), log=log)
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)
        s.call("sim.step", steps=120)
        base_cam = grab(s, "d1c_base_Camera", "Camera")
        base_study = grab(s, "d1c_base_ViewStudy", "ViewStudy")
    finally:
        s.close()
    # 2. After: scan + overlay + hologram, then the comparisons and the break.
    s = Session(SCENE.format(""), log=log)
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)
        s.call("sim.step", steps=120)  # the scan wave has passed every target
        show_cam = grab(s, "d1c_forensics_Camera", "Camera")
        pair(base_cam, show_cam, "d1c_Camera_before_vs_after")
        show_study = grab(s, "d1c_forensics_ViewStudy", "ViewStudy")
        pair(base_study, show_study, "d1c_ViewStudy_before_vs_after")
        grab(s, "d1c_forensics_ViewTop", "ViewTop")
        # Scan mask comparison: 2x crop around the casing and the android outline.
        s.call("forensics.scan", mask="jittered")
        jit = grab(s, "d1c_scan_jittered_Camera", "Camera", frames=8)
        s.call("forensics.scan", mask="id")
        idm = grab(s, "d1c_scan_id_Camera", "Camera", frames=8)
        crop_pair(jit, idm, (1060, 330, 1300, 620), "d1c_scan_jittered_vs_id_crop")
        # Hologram: plain additive vs depth pre-pass (stacked surfaces add up without the pre-pass).
        s.call("forensics.scan", active=False)
        import json
        doc = json.load(open(os.path.join(REPO, SCENE.format("")), encoding="utf-8"))
        i = next(k for k, e in enumerate(doc["entities"]) if e["id"] == "Reconstruction")
        s.call("scene.patch", patch=[{"op": "replace", "path": f"/entities/{i}/components/ForensicHologram/prepass",
                                      "value": False}])
        add = grab(s, "d1c_holo_additive_ViewPane", "ViewPane")
        s.call("scene.patch", patch=[{"op": "replace", "path": f"/entities/{i}/components/ForensicHologram/prepass",
                                      "value": True}])
        pre = grab(s, "d1c_holo_prepass_ViewPane", "ViewPane")
        pair(add, pre, "d1c_holo_additive_vs_prepass")
    finally:
        s.close()
    # 3. Break + timeline (fresh session: the patches above re-created the entities).
    s = Session(SCENE.format(""), log=log)
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)
        s.call("sim.step", steps=60)
        s.call("forensics.scan", active=False)
        whole = grab(s, "d1c_pane_whole_ViewPane", "ViewPane", frames=24)
        s.call("forensics.break", entity="GlassPane")
        for _ in range(12):  # 0.2 s, a key per rendered frame
            s.call("sim.step", steps=1)
            s.call("render.profile_frame", frames=1, warmup_frames=0)
        mid = grab(s, "d1c_pane_break_0p2s_ViewPane", "ViewPane", frames=1)
        for _ in range(108):  # 2 s after the break: shards rest on the floor
            s.call("sim.step", steps=1)
            s.call("render.profile_frame", frames=1, warmup_frames=0)
        rest = grab(s, "d1c_pane_break_2s_ViewPane", "ViewPane", frames=24)
        pair(whole, rest, "d1c_pane_whole_vs_broken")
        s.call("forensics.timeline", mode="scrub", time_s=1.25)  # keys from the first frame: ~0.15 s after break
        s.call("forensics.scan", active=True, restart=True, wave_speed_mps=0.0)
        scrub = grab(s, "d1c_timeline_scrub_ViewPane", "ViewPane", frames=24)
        pair(rest, scrub, "d1c_timeline_live_vs_scrub")
        print("mid-break frame:", mid)
    finally:
        s.close()


if __name__ == "__main__":
    main()
