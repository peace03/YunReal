"""Phase J-4 captures over the engine MCP (headless, no window): one player per run, a contact sheet at the end.
   python -P j4.py look --exe player.exe --out dir [--face f] [--skin s] [--hair h] [--poses rest,smile] [--cams CamFace,...] [--cell 640]
   python -P j4.py sheet --exe player.exe --out dir      the J-3b face against the J-4 face
   python -P j4.py sheet3 --exe player.exe --out dir     J-4b: J-3b / J-4 / J-4b; `dir` already holds the captures of `sheet`
Options of ../../phase_j3/tools/j3.py: --scene, --set (skin recipe values), --char, --scene-set, --validation."""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_j3b", "tools"))
import j3b  # noqa: E402  (poses)
import j3  # noqa: E402
from PIL import Image, ImageDraw, ImageFont  # noqa: E402

SCENE = os.path.join(j3.j1.REPO, "samples", "skyline42", "skyline42_j4_portrait.yun.scene.json")
POSES = {**j3b.POSES,
         "talk": {"jawOpen": 0.45, "mouthFunnel": 0.2, "browInnerUp": 0.2},
         "happy": j3b.both(mouthSmile=0.7, cheekSquint=0.45, eyeSquint=0.3, mouthUpperUp=0.25) | {"jawOpen": 0.16},
         "surprise": {"browInnerUp": 0.8, "jawOpen": 0.35, **j3b.both(browOuterUp=0.7, eyeWide=0.7)}}


def grid(files, out, cols, cell, labels=None):
    rows = -(-len(files) // cols)
    top = 34 if labels else 0
    im = Image.new("RGB", (cols * cell, rows * (cell + top)), (18, 18, 20))
    draw = ImageDraw.Draw(im)
    font = ImageFont.truetype("malgun.ttf", 22) if labels else None
    for i, f in enumerate(files):
        x, y = i % cols * cell, i // cols * (cell + top)
        if f:
            im.paste(Image.open(f).convert("RGB").resize((cell, cell), Image.LANCZOS), (x, y + top))
        if labels:
            draw.text((x + 10, y + 3), labels[i], font=font, fill=(235, 235, 235))
    im.save(out, quality=93)


def capture(a, tag, face, skin, hair, shots, frames):
    """shots: (pose, camera) in order; returns the files."""
    a.char = [f"face={face}", f"hair={hair}"] + a.more_char
    files = []

    def body(m):
        st = m.call("character.status")["list"][0]
        if st.get("face"):
            print("face", json.dumps(st["face"]))
        last = "rest"
        for pose, cam in shots:
            if pose != last:
                m.call("facial.set", weights={**{k: 0.0 for k in POSES[last]}, **POSES[pose]}, fade_in_s=0.0)
                last = pose
            files.append(os.path.join(a.out, f"{tag}{pose}_{cam[3:].lower()}.png"))
            m.shot(files[-1], cam, frames)
    j3.run(a, skin, None, body)
    return files


def look(a):
    files = capture(a, a.tag, a.face, a.skin, a.hair, [(p, c) for p in a.poses.split(",") for c in a.cams.split(",")], a.frames)
    grid(files, os.path.join(a.out, a.tag + "sheet.jpg"), a.cols, a.cell)


def sheet(a):
    """Same scene, lights, cameras and lens; only face, skin and hair differ. Both players of a pair run one after the other."""
    old = ("", "skin/j3b_expressive.skin.json")
    new = (a.face, a.skin)
    shots = [("rest", "CamFace"), ("rest", "CamFace45"), ("rest", "CamSide"), ("smile", "CamFace"), ("surprise", "CamFace")]
    names = ["정면", "45도", "측면", "표정: 미소", "표정: 놀람"]
    bob = [("rest", "CamFront"), ("rest", "CamQuarter"), ("rest", "CamFace"), ("rest", "CamSide"), ("rest", "CamBack")]
    rows = [("J-3b", capture(a, "old_", *old, "", shots, a.frames), names),
            ("J-4", capture(a, "new_", *new, "", shots, a.frames), names),
            ("J-3b + 긴 머리", capture(a, "oldhair_", *old, "hair/j3b_long_wavy_fast.hair.json", bob, a.frames), ["정면", "45도", "얼굴", "측면", "뒤"]),
            ("J-4 + 레이어드 단발", capture(a, "newhair_", *new, "hair/j4_layered_bob.hair.json", bob, a.frames), ["정면", "45도", "얼굴", "측면", "뒤"])]
    files = [f for _, r, _ in rows for f in r]
    grid(files, os.path.join(a.out, "j4_sheet.jpg"), len(shots), a.cell, [f"{t} · {n}" for t, _, ns in rows for n in ns])


def sheet3(a):
    """The J-3b and J-4 rows are the captures `sheet` made with the J-4 player (same scene, cameras, lens)."""
    face = [("rest", "CamFace"), ("rest", "CamFace45"), ("rest", "CamSide"), ("smile", "CamFace"), ("surprise", "CamFace")]
    bob = [("rest", "CamFront"), ("rest", "CamQuarter"), ("rest", "CamFace"), ("rest", "CamSide"), ("rest", "CamBack")]
    names, hair_names = ["정면", "45도", "측면", "표정: 미소", "표정: 놀람"], ["정면", "45도", "얼굴", "측면", "뒤"]

    def kept(tag, shots):
        return [os.path.join(a.out, f"{tag}{p}_{c[3:].lower()}.png") for p, c in shots]
    rows = [("J-3b", kept("old_", face), names), ("J-4", kept("new_", face), names),
            ("J-4b", capture(a, "b_", a.face, a.skin, "", face, a.frames), names),
            ("J-3b + 긴 머리", kept("oldhair_", bob), hair_names), ("J-4 + 단발", kept("newhair_", bob), hair_names),
            ("J-4b + 단발", capture(a, "bhair_", a.face, a.skin, "hair/j4_layered_bob.hair.json", bob, a.frames), hair_names)]
    grid([f for _, r, _ in rows for f in r], os.path.join(a.out, "j4b_sheet.jpg"), 5, a.cell, [f"{t} · {n}" for t, _, ns in rows for n in ns])


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["look", "sheet", "sheet3"])
    ap.add_argument("--exe", default=os.path.join(j3.j1.REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe"))
    ap.add_argument("--scene", default=SCENE)
    ap.add_argument("--face", default="face/ea_youth_natural.face.json")
    ap.add_argument("--skin", default="skin/j4_youth.skin.json")
    ap.add_argument("--hair", default="")
    ap.add_argument("--poses", default="rest")
    ap.add_argument("--cams", default="CamFace,CamEye,CamQuarter")
    ap.add_argument("--tag", default="")
    ap.add_argument("--set", action="append", default=[])
    ap.add_argument("--char", dest="more_char", action="append", default=[])
    ap.add_argument("--scene-set", action="append", default=[])
    ap.add_argument("--frames", type=int, default=16)
    ap.add_argument("--width", type=int, default=1080)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--cols", type=int, default=3)
    ap.add_argument("--cell", type=int, default=640)
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    args.scene = os.path.abspath(args.scene)
    os.makedirs(args.out, exist_ok=True)
    {"look": look, "sheet": sheet, "sheet3": sheet3}[args.what](args)
