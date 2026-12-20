# Item 194: contact sheet + 960x540 copies of the Upsilon captures (raw 1080p PNGs stay outside the
# work tree in %LOCALAPPDATA%/YunReal/phase_c1_shots/raw).
#   python -P docs/experiments/phase_c1/tools/make_sheet.py
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(os.path.dirname(HERE), "shots")
RAW = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c1_shots", "raw")
VIEWS = [("closed_ViewEntry", "1 entry -> bulkhead (door closed)"),
         ("closed_ViewDoorApproach", "2 door approach: route blocked (sightline 0%)"),
         ("fp_1_mid_push", "3 first person: pushing the door (grab)"),
         ("fp_2_open", "4 first person: door open 1.50 rad"),
         ("open_ViewDoorApproach", "5 door approach: route clear (sightline 100%)"),
         ("closed_ViewValveRoom", "6 valve room: valve, drawer, terminal room beyond"),
         ("closed_ViewTerminalRoom", "7 terminal room: terminal + socket")]
os.makedirs(SHOTS, exist_ok=True)
tiles = []
for name, label in VIEWS:
    img = Image.open(os.path.join(RAW, name, "lit.png")).convert("RGB")
    small = img.resize((960, 540), Image.LANCZOS)
    small.save(os.path.join(SHOTS, f"upsilon_{name}.png"))
    t = img.resize((640, 360), Image.LANCZOS)
    d = ImageDraw.Draw(t)
    d.rectangle([0, 0, 640, 24], fill=(0, 0, 0))
    d.text((8, 5), label, fill=(255, 255, 255))
    tiles.append(t)
cols = 3
rows = (len(tiles) + cols - 1) // cols
sheet = Image.new("RGB", (640 * cols, 360 * rows), (20, 20, 20))
for i, t in enumerate(tiles):
    sheet.paste(t, ((i % cols) * 640, (i // cols) * 360))
sheet.save(os.path.join(SHOTS, "upsilon_sheet.png"))
print("wrote", len(tiles), "shots + sheet to", SHOTS)
