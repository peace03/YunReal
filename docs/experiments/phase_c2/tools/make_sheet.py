# Item 195 (Phase C2): contact sheets + 960x540 JPEG copies of the Upsilon v1 / v2 captures (raw 1080p PNGs
# stay outside the work tree in %LOCALAPPDATA%/YunReal/phase_c2_shots/raw).
#   python -P docs/experiments/phase_c2/tools/make_sheet.py
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(os.path.dirname(HERE), "shots")
RAW = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c2_shots", "raw")

SHEETS = {
    # before (item 194 greybox) | after (item 195 kit, light pools, status lamps)
    "upsilon_before_after": (2, [
        ("v1_ViewEntry", "v1 (item 194) entry"), ("v2_ViewEntry", "v2 (item 195) entry: lit goal at the end"),
        ("v1_ViewDoorApproach", "v1 door approach"), ("v2_ViewDoorApproach", "v2 door approach: valve, status lamps"),
        ("v1_ViewTerminalRoom", "v1 terminal room"), ("v2_ViewTerminalRoom", "v2 terminal room: diegetic MSDF screen"),
    ]),
    "upsilon_door_sequence": (3, [
        ("door_t0_equalizing", "1 command open: equalizing (amber)"), ("door_t1_steam", "2 steam vents"),
        ("door_t2_unlocking", "3 bolts retract"), ("door_t3_opening", "4 slider motors + pistons"),
        ("door_t4_open", "5 open (green), terminal framed"), ("door_terminal_after", "6 terminal shows OPEN"),
    ]),
    "upsilon_first_person": (3, [
        ("fp_0_aim", "1 aim at the valve"), ("fp_1_turning", "2 grab + turn (two-bone IK arm)"),
        ("fp_3_door_reacts", "3 valve done -> door opens"),
    ]),
    "upsilon_gaze_views": (4, [
        ("v2_ViewDoorApproach", "lit"), ("v2_ViewDoorApproach_dv1", "debug_view 1: value (L*)"),
        ("v2_ViewDoorApproach_dv2", "debug_view 2: saturation"), ("v2_ViewDoorApproach_dv3", "debug_view 3: 5 zones"),
        ("v2_ViewEntry", "lit"), ("v2_ViewEntry_dv1", "value"), ("v2_ViewEntry_dv2", "saturation"),
        ("v2_ViewEntry_dv3", "zones"),
    ]),
}
COPIES = ["v2_ViewEntry", "v2_ViewDoorApproach", "v2_ViewValve", "v2_ViewMachineRoom", "v2_ViewTerminalRoom",
          "door_t1_steam", "door_t4_open", "fp_1_turning", "v2_ViewDoorApproach_dv1", "v2_ViewDoorApproach_dv2"]


def lit(name):
    return Image.open(os.path.join(RAW, name, "lit.png")).convert("RGB")


def main():
    os.makedirs(SHOTS, exist_ok=True)
    for name in COPIES:
        lit(name).resize((960, 540), Image.LANCZOS).save(os.path.join(SHOTS, f"upsilon_{name}.jpg"), quality=88)
    for sheet_name, (cols, views) in SHEETS.items():
        tiles = []
        for name, label in views:
            t = lit(name).resize((640, 360), Image.LANCZOS)
            d = ImageDraw.Draw(t)
            d.rectangle([0, 0, 640, 24], fill=(0, 0, 0))
            d.text((8, 5), label, fill=(255, 255, 255))
            tiles.append(t)
        rows = (len(tiles) + cols - 1) // cols
        sheet = Image.new("RGB", (640 * cols, 360 * rows), (20, 20, 20))
        for i, t in enumerate(tiles):
            sheet.paste(t, ((i % cols) * 640, (i // cols) * 360))
        sheet.save(os.path.join(SHOTS, f"{sheet_name}.jpg"), quality=88)
    print("wrote", len(COPIES), "copies +", len(SHEETS), "sheets to", SHOTS)


if __name__ == "__main__":
    main()
