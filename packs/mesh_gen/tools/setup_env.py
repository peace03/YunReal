"""pack:mesh-gen environment builder, run by `yunreal setup --packs mesh-gen`.

Pinned microsoft/TRELLIS (without its renderers / trainers / datasets), MaxtirError/FlexiCubes and
facebookresearch/dinov2, plus a uv venv. Non-commercial code (Cell-DINO, X-Ray DINO, Inria Gaussian
Splatting) is excluded from the checkouts. Not installed: nvdiffrast, nvdiffrec,
diff-gaussian-rasterization, diffoctreerast (research-only licences), Kaolin, rembg, easydict (LGPL),
CUDA flash_attn / xformers.
"""
import argparse
import os
import sys

PACK = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(PACK), "_shared"))
from envtools import build_env, checkout  # noqa: E402

TRELLIS = ("https://github.com/microsoft/TRELLIS.git", "193e0502b5cb3eb5997ec457d5340e95d09b158e")
FLEXICUBES = ("https://github.com/MaxtirError/FlexiCubes.git", "815e075a2a400d06c48d94c347674344ed6ae5c5")
DINOV2 = ("https://github.com/facebookresearch/dinov2.git", "7764ea0f912e53c92e82eb78a2a1631e92725fc8")
EXCLUDE = ("trellis/renderers", "trellis/trainers", "trellis/datasets", "trellis/representations/gaussian",
           "assets", "extensions")
# Only the backbone is used. cell_dino (CC BY-NC) and xray_dino (research licence) must not reach the disk;
# utils holds a CC BY-NC file; hubconf imports both, so it goes too.
DINOV2_EXCLUDE = ("dinov2/data", "dinov2/eval", "dinov2/run", "dinov2/train", "dinov2/utils", "dinov2/hub/cell_dino",
                  "dinov2/hub/xray_dino", "docs", "notebooks", "scripts", "hubconf*", "LICENSE_CELL*", "LICENSE_XRAY*")
TORCH_INDEX = "https://download.pytorch.org/whl/cu121"
TORCH = ["torch==2.4.1+cu121", "torchvision==0.19.1+cu121"]


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack-dir", required=True)
    ap.add_argument("--with-optional", action="store_true")
    a = ap.parse_args(argv)
    try:
        src = os.path.join(a.pack_dir, "src", "TRELLIS")
        checkout(*TRELLIS, src, exclude=EXCLUDE)
        checkout(*FLEXICUBES, os.path.join(a.pack_dir, "src", "FlexiCubes"))
        checkout(*DINOV2, os.path.join(a.pack_dir, "src", "dinov2"), exclude=DINOV2_EXCLUDE)
        build_env(a.pack_dir, os.path.join(PACK, "requirements.txt"), TORCH, TORCH_INDEX)
    except Exception as e:  # noqa: BLE001 - one message, nonzero exit
        print(f"environment setup failed: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
