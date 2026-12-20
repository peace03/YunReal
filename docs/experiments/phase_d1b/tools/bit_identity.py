# Item 204: soft tissue off = bit identical. Reuses phase_d1a/tools/bit_identity.py (base player vs
# this item's player, same MCP captures, per-pixel diff, plus a rerun of the new player) on its
# scenes (path D d12, Upsilon core / v2 / v3) and adds Skyline 42 with characters (soft tissue
# off by default: rooftop showcase and the QA pose scene). Base = origin/main 9da5166 player.
#   python -P docs/experiments/phase_d1b/tools/bit_identity.py --base <base yunreal_player.exe>
import importlib.util
import os

HERE = os.path.dirname(os.path.abspath(__file__))
D1B = os.path.dirname(HERE)
spec = importlib.util.spec_from_file_location("d1a_bit_identity", os.path.join(D1B, "..", "phase_d1a", "tools", "bit_identity.py"))
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)

m.C3 = D1B
m.OUT_REL = "docs/experiments/phase_d1b/out/bitcap"
m.SCENES["skyline42_d1a"] = ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewRamp"))
m.SCENES["skyline42_pose"] = ("samples/skyline42/skyline42_pose.yun.scene.json", ("ViewCross", "ViewArms"))

if __name__ == "__main__":
    os.makedirs(os.path.join(D1B, "results"), exist_ok=True)
    m.main()
