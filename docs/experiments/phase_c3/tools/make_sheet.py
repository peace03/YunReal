# Item 196 (Phase C3): contact sheets + 960x540 JPEG copies of the Upsilon v3 slice captures. Raw 1080p
# PNGs stay outside the work tree (%LOCALAPPDATA%/YunReal/phase_c3_shots/raw); the "before" views are
# the item 195 v2 captures (%LOCALAPPDATA%/YunReal/phase_c2_shots/raw).
#   python -P docs/experiments/phase_c3/tools/make_sheet.py
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(os.path.dirname(HERE), "shots")
BASE = os.path.join(os.environ["LOCALAPPDATA"], "YunReal")
RAW = os.path.join(BASE, "phase_c3_shots", "raw")
RAW_C2 = os.path.join(BASE, "phase_c2_shots", "raw")

SHEETS = {
    "upsilon_v3_slice": (3, [
        ("s1_intro", "1 intro: corridor, door B-2 lit at the end"),
        ("s2_valve", "2 valve (first person, walked there)"),
        ("s2_door_cycle", "2 door cycles: the stalker hears it"),
        ("s3_stalker_door", "3 stalker investigates the door noise"),
        ("s3_stalker_far", "3 player view from the corridor end"),
        ("s4_machine_room", "4 machine room: pump housing as cover"),
        ("s4_terminal", "4 cable plugged: airlock equalizing, MOTION line"),
        ("s5_escape_back", "5 escape run (entry view back down)"),
        ("s5_airlock_open", "5 airlock A-1 open, red bay"),
        ("s6_airlock_lookback", "6 in the bay, looking back"),
    ]),
    "upsilon_v3_value_check": (2, [
        ("v3_ViewEntry", "entry lit"), ("v3_ViewEntry_dv1", "entry debug_view 1 (L*)"),
        ("v3_ViewDoorApproach", "door approach lit"), ("v3_ViewDoorApproach_dv1", "door approach L*"),
        ("v3_ViewMachineRoom", "machine room lit"), ("v3_ViewMachineRoom_dv1", "machine room L*"),
        ("v3_ViewAirlock", "airlock view lit"), ("v3_ViewAirlock_dv1", "airlock view L*"),
    ]),
    "upsilon_v2_v3_before_after": (2, [
        ("c2:v2_ViewEntry", "before (item 195 v2): entry"), ("v3_ViewEntry", "after (item 196 v3): entry"),
        ("c2:v2_ViewMachineRoom", "before: machine room"), ("v3_ViewMachineRoom", "after: pump housing, stalker"),
        ("c2:v2_ViewTerminalRoom", "before: terminal"), ("v3_ViewTerminalRoom", "after: airlock + motion lines"),
    ]),
}
COPIES = ["s1_intro", "s2_door_cycle", "s3_stalker_door", "s4_machine_room", "s4_terminal", "s5_escape_back",
          "s5_airlock_open", "v3_ViewAirlock", "v3_ViewDoorApproach_dv1"]


def lit(name):
    root = RAW
    if name.startswith("c2:"):
        root, name = RAW_C2, name[3:]
    return Image.open(os.path.join(root, name, "lit.png")).convert("RGB")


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
