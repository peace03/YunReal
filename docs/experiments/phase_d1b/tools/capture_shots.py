# Item 204 visual evidence (1920x1080 lit, 48 frames): XPBD soft tissue off / on.
#  - skyline42_pose: the QA poses (cross twist = elbows flexed, overhead twist) held still; with the
#    soft tissue on the solver steps 90 frames (dt 1/60) and settles to its volume-restoring offset.
#  - skyline42_d1a: android A walking up the ramp, two sessions with identical stepping (off / on) so
#    the frame shows the secondary motion of the face / belly / biceps mid-stride.
# Each pair also gets an x8 amplified difference image (where the surface moved) and 2x crops.
# PNGs land in out/cap; the committed JPEGs in shots/ and a copy of every shot in
# %LOCALAPPDATA%/YunReal/phase_d1b_shots (kept until the owner approves).
#   python -P docs/experiments/phase_d1b/tools/capture_shots.py
import os
import shutil
import sys

from PIL import Image, ImageChops

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import REPO, Session  # noqa: E402

D1B = os.path.join(REPO, "docs", "experiments", "phase_d1b")
CAP_REL = "docs/experiments/phase_d1b/out/cap"
SHOTS = os.path.join(D1B, "shots")
COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_d1b_shots")


def save(img, name, quality=90):
    out = os.path.join(SHOTS, f"{name}.jpg")
    img.convert("RGB").save(out, quality=quality)
    shutil.copy2(out, os.path.join(COPY, f"{name}.jpg"))
    print(out, flush=True)
    return out


def grab(s, name, cam):
    out = f"{CAP_REL}/{name}"
    s.call("render.capture_aov", width=1920, height=1080, aovs=["lit"], frames=48, output_dir=out, camera_entity=cam)
    src = os.path.join(REPO, out)
    png = next(os.path.join(src, f) for f in sorted(os.listdir(src)) if f.endswith(".png"))
    return save(Image.open(png), name)


def compare(a, b, name, box):
    x, y = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    w, h = x.size[0] // 2, x.size[1] // 2
    sheet = Image.new("RGB", (w * 2, h))
    sheet.paste(x.resize((w, h)), (0, 0))
    sheet.paste(y.resize((w, h)), (w, 0))
    save(sheet, f"{name}_off_vs_on")
    diff = ImageChops.difference(x, y).point(lambda v: min(255, v * 8))
    save(diff, f"{name}_diff_x8")
    cw, ch = (box[2] - box[0]) * 2, (box[3] - box[1]) * 2
    crop = Image.new("RGB", (cw * 2 + 8, ch), (255, 255, 255))
    crop.paste(x.crop(box).resize((cw, ch), Image.LANCZOS), (0, 0))
    crop.paste(y.crop(box).resize((cw, ch), Image.LANCZOS), (cw + 8, 0))
    save(crop, f"{name}_crop", quality=92)


def main():
    os.makedirs(SHOTS, exist_ok=True)
    os.makedirs(COPY, exist_ok=True)
    os.makedirs(os.path.join(D1B, "out"), exist_ok=True)
    log = os.path.join(D1B, "out", "capture.log")
    s = Session("samples/skyline42/skyline42_pose.yun.scene.json", log=log)
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)
        s.call("character.drive", lod="full")
        shots = [("ViewCross", "pose_cross", (620, 220, 1300, 760)), ("ViewArms", "pose_overhead", (620, 100, 1300, 640))]
        offs = {cam: grab(s, f"{tag}_soft_off", cam) for cam, tag, _ in shots}
        s.call("character.drive", soft_tissue="all")
        s.call("sim.step", steps=90)
        for cam, tag, box in shots:
            on = grab(s, f"{tag}_soft_on", cam)
            compare(offs[cam], on, tag, box)
        st = s.call("character.status")
        for c in st.get("list", []):
            print(c["entity"], [(r["name"], round(r["max_offset_m"], 4), round(r["volume_ratio"], 3), round(r["lbs_volume_ratio"], 3),
                                 round(r["activation"], 2)) for r in c.get("soft", [])], flush=True)
    finally:
        s.close()
    walk = {}
    for soft in ("off", "on"):
        s = Session("samples/skyline42/skyline42_d1a.yun.scene.json", log=log)
        try:
            s.call("render.profile_frame", frames=1, warmup_frames=0)
            args = {"lod": "full"}
            if soft == "on":
                args["soft_tissue"] = "all"
            s.call("character.drive", **args)
            s.call("sim.step", steps=150)
            walk[soft] = grab(s, f"walk_ramp_soft_{soft}", "ViewRamp")
        finally:
            s.close()
    compare(walk["off"], walk["on"], "walk_ramp", (840, 40, 1100, 320))


if __name__ == "__main__":
    main()
