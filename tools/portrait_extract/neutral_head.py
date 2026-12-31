"""The person-free head the shared pool of the engine is made from: the untouched template of the base mesh.

usage: python neutral_head.py <shape folder> <any fit.npz> <out.npz>      (needs numpy)
Only the cameras of the fit are kept, because make_tables.py wants some; no shape, eye or skin number of a person survives.
Go on with make_tables.py, bundle.mjs, headless/record.sh and pack_data.py as for a person, then `yhuman.py pool`, which takes
the cage, the skin cell fields and the tile list. Lower "per_cm2" of "hair_mm" in views.json to 60: the template has more scalp
than the strand generator can number at the usual density, and the pool holds no hair anyway.
"""
import sys

import numpy as np

from head_mesh import Shape

shape, fit = Shape(sys.argv[1]), dict(np.load(sys.argv[2]))
fit |= {"d1": 0 * fit["d1"], "h2": 0 * fit["h2"], "eyes": np.array(shape.info["eyes"]), "X": shape.template}
np.savez(sys.argv[3], **fit)
