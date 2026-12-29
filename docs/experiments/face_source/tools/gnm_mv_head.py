"""The solved vertices of gnm_multiview.py -> <work>/gnm_<name>.npz for sculpt.py, scaled to a wanted distance between the outer eye corners.
python -I gnm_mv_head.py <face_source> <work> <solution .npz> <name> <outer corners mm>"""
import importlib.util, os, sys
import numpy as np

SRC, W, SOL, NAME, MM = sys.argv[1:6]; sp = importlib.util.spec_from_file_location("heads", os.path.join(os.path.dirname(os.path.abspath(__file__)), "heads.py")); sys.argv = ["heads.py", SRC, W]; heads = importlib.util.module_from_spec(sp); sp.loader.exec_module(heads)
s = np.load(SOL); v = s["vertices"].astype("f8"); L = [(lambda a: (v[a[0::2].astype(int)] * (a[1::2] / a[1::2].sum())[:, None]).sum(0))(np.array(l.split(), float)) for l in open(SRC + "/gnm/head_sparse_68.txt") if len(l.split()) == 6]
k = float(MM) * 1e-3 / np.linalg.norm(L[45] - L[36]); print("scale %.3f" % k); heads.gnm("gnm_" + NAME, s["identity"], vertices=(v * k).astype("f4"))
