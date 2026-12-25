"""pack:autorig environment builder, run by `yunreal setup --packs autorig` after the weights.

Sparse-fetches pinned VAST-AI-Research/UniRig WITHOUT src/model/michelangelo (GPL-3.0; the mesh
encoder is re-implemented in mesh_encoder.py) and builds a uv venv. `bpy` (GPL), `open3d`,
`pyrender`, `torch_cluster` and CUDA `flash_attn` from upstream's requirements are not installed.
"""
import argparse
import os
import sys

PACK = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(PACK), "_shared"))
from envtools import build_env, checkout  # noqa: E402

UNIRIG = ("https://github.com/VAST-AI-Research/UniRig.git", "6793c6640ff01c8fb389f3993434124bb43d2933")
EXCLUDE = ("src/model/michelangelo",)
TORCH_INDEX = "https://download.pytorch.org/whl/cu121"
TORCH = ["torch==2.4.1+cu121"]
SCATTER = "torch_scatter @ https://data.pyg.org/whl/torch-2.4.0%2Bcu121/torch_scatter-2.1.2%2Bpt24cu121-cp311-cp311-win_amd64.whl"


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack-dir", required=True)
    ap.add_argument("--with-optional", action="store_true")
    a = ap.parse_args(argv)
    try:
        src = os.path.join(a.pack_dir, "src", "UniRig")
        checkout(*UNIRIG, src, exclude=EXCLUDE)
        for p in EXCLUDE:
            if os.path.exists(os.path.join(src, p)):
                raise OSError(f"{p} (GPL) is present in the checkout; delete {src} and run setup again")
        build_env(a.pack_dir, os.path.join(PACK, "requirements.txt"), TORCH, TORCH_INDEX, (SCATTER,))
    except Exception as e:  # noqa: BLE001 - one message, nonzero exit
        print(f"environment setup failed: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
