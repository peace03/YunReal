# Item 202 visual evidence (1920x1080 lit, 48 frames, --rt-gi): the Skyline 42 rooftop showcase from
# four viewpoints, foot IK off / on at the ramps, twist joints (deform) vs plain LBS (rigid) on the
# three extreme QA poses. PNGs land in out/cap; the committed JPEGs in shots/ and a copy of every
# shot in %LOCALAPPDATA%/YunReal/phase_d1a_shots (kept until the owner approves).
#   python -P docs/experiments/phase_d1a/tools/capture_shots.py
import os
import shutil
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_session import REPO, Session  # noqa: E402

D1A = os.path.join(REPO, "docs", "experiments", "phase_d1a")
CAP_REL = "docs/experiments/phase_d1a/out/cap"
SHOTS = os.path.join(D1A, "shots")
COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_d1a_shots")


def grab(s, name, cam=None, **extra):
    out = f"{CAP_REL}/{name}"
    args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48, "output_dir": out}
    if cam:
        args["camera_entity"] = cam
    args.update(extra)
    s.call("render.capture_aov", **args)
    src = os.path.join(REPO, out)
    png = next(os.path.join(src, f) for f in sorted(os.listdir(src)) if f.endswith(".png"))
    jpg = os.path.join(SHOTS, f"{name}.jpg")
    Image.open(png).convert("RGB").save(jpg, quality=90)
    shutil.copy2(jpg, os.path.join(COPY, f"{name}.jpg"))
    print(jpg, flush=True)
    return jpg


def side_by_side(a, b, name):
    x, y = Image.open(a), Image.open(b)
    w, h = x.size[0] // 2, x.size[1] // 2
    sheet = Image.new("RGB", (w * 2, h))
    sheet.paste(x.resize((w, h)), (0, 0))
    sheet.paste(y.resize((w, h)), (w, 0))
    out = os.path.join(SHOTS, f"{name}.jpg")
    sheet.save(out, quality=90)
    shutil.copy2(out, os.path.join(COPY, f"{name}.jpg"))
    print(out, flush=True)


def crop_pair(a, b, box, name):
    """2x crops of the same box, side by side (the foot IK contact is a few pixels at full frame)."""
    x, y = Image.open(a), Image.open(b)
    w, h = (box[2] - box[0]) * 2, (box[3] - box[1]) * 2
    sheet = Image.new("RGB", (w * 2 + 8, h), (255, 255, 255))
    sheet.paste(x.crop(box).resize((w, h), Image.LANCZOS), (0, 0))
    sheet.paste(y.crop(box).resize((w, h), Image.LANCZOS), (w + 8, 0))
    out = os.path.join(SHOTS, f"{name}.jpg")
    sheet.save(out, quality=92)
    shutil.copy2(out, os.path.join(COPY, f"{name}.jpg"))
    print(out, flush=True)


def main():
    os.makedirs(SHOTS, exist_ok=True)
    os.makedirs(COPY, exist_ok=True)
    log = os.path.join(D1A, "out", "capture.log")
    s = Session("samples/skyline42/skyline42_d1a.yun.scene.json", flags=["--rt-gi"], log=log)
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)  # first frame creates the characters
        s.call("sim.step", steps=150)  # android A on the 10 degree ramp, B approaching the door
        for cam in ("Camera", "ViewRamp", "ViewDoor", "ViewCrowd"):
            grab(s, f"skyline42_{cam}", cam)
        s.call("character.drive", entity="AndroidA", foot_ik=False)
        before = grab(s, "ramp_footik_off", "ViewRamp")
        s.call("character.drive", entity="AndroidA", foot_ik=True)
        after = grab(s, "ramp_footik_on", "ViewRamp")
        side_by_side(before, after, "ramp_footik_off_vs_on")
        crop_pair(before, after, (780, 380, 1180, 620), "ramp_footik_feet_crop")
        s.call("sim.step", steps=55)  # B stopped at the keypad, at the time-warped contact (1.2 s)
        grab(s, "skyline42_ViewDoor_reach", "ViewDoor")
    finally:
        s.close()
    s = Session("samples/skyline42/skyline42_pose.yun.scene.json", flags=["--rt-gi"], log=log)
    try:
        for cam, tag in ((None, "qa_poses"), ("ViewArms", "qa_arms"), ("ViewCross", "qa_cross")):
            s.call("character.drive", twist="rigid")
            before = grab(s, f"{tag}_lbs_rigid", cam)
            s.call("character.drive", twist="deform")
            after = grab(s, f"{tag}_twist_deform", cam)
            side_by_side(before, after, f"{tag}_lbs_vs_twist")
    finally:
        s.close()


if __name__ == "__main__":
    main()
