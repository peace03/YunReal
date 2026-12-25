"""pack:garment environment builder, run by `yunreal setup --packs garment`.

Fetches pinned maria-korosteleva/GarmentCode (without the bundled Cairo DLLs, sample body meshes and
web GUI) and builds a uv venv with the pattern-program dependencies only: no CGAL (GPL), no CairoSVG
(LGPL), no libigl / pyrender / nicegui and no NVIDIA Warp fork.
"""
import argparse
import os
import sys

PACK = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(PACK), "_shared"))
from envtools import build_env, checkout  # noqa: E402

GARMENTCODE = ("https://github.com/maria-korosteleva/GarmentCode.git", "3b3c23cff7fb541238da3bfa3dbe8263ab8a97eb")
EXCLUDE = ("pygarment/pattern/cairo_dlls", "assets/bodies/*.obj", "assets/bodies/*.stl", "assets/img", "docs", "gui")


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack-dir", required=True)
    ap.add_argument("--with-optional", action="store_true")
    a = ap.parse_args(argv)
    try:
        checkout(*GARMENTCODE, os.path.join(a.pack_dir, "src", "GarmentCode"), exclude=EXCLUDE)
        build_env(a.pack_dir, os.path.join(PACK, "requirements.txt"))
    except Exception as e:  # noqa: BLE001 - one message, nonzero exit
        print(f"environment setup failed: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
