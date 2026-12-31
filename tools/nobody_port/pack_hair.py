"""Builds the hair package of a portrait (.yrnb, input of yhuman.py) from GPU buffers recorded in a headless run of the MIT web demo.

usage: python pack_hair.py <capture folder> <out file>      (needs numpy, zstandard)

The demo grows its strands from code when it starts (src/kil); the strand buffer holds one 12-word row per strand (struct
Strand in hair.slang): first the strands of the 58-year-old, then rows of other ages, and at the very end, counted backwards,
the close-up forms of beard strands and one row of age weights. Only the 58-year-old and the close-up forms that belong to
him are kept. Word 8 is a running point number, which the engine computes again; its upper bits (close-up form) stay.
The point and segment tables follow from the strand rows (portrait_hair.cpp).
"""
import sys
from pathlib import Path

import numpy as np

from capture import Capture
from yrnb import Package

cap = Capture(sys.argv[1])
rows = cap.first(cap.find("kil", "teller", -1), np.uint32).reshape(-1, 12)
fuzz = cap.data(cap.files(4 * 329984)[0], np.uint32)  # one word per triangle of the head
count = int(cap.first(cap.find("kıl hazır", "sayi"), np.uint32)[0])  # behind these come the strands of other ages
strands = rows[:count].copy()
points = (strands[:, 7] >> 8 & 255).astype(np.int64)
assert np.array_equal(strands[:, 8] & 0x1FFFFF, np.cumsum(points) - points) and points.max() < 64
form = strands[:, 8] >> 21
strands[:, 8] = form
close = int((strands[form > 0, 10] >> 16).max(initial=0)) + 1  # row 0, the last one of the buffer, holds the age weights
package = Package()
for k, name in enumerate(("triangle", "barycentric", "direction", "angle", "extent", "curve", "pigment", "kind", "form", "area", "rank", "tuft")):
    delta = name in ("triangle", "rank")
    package.put(f"strand_{name}", strands[:, k:k + 1] if delta else strands[:, k:k + 1].copy().view(np.uint16), "delta" if delta else "none")
package.put("close_up_strands", rows[::-1][:close].copy().view(np.uint16))
package.put("fuzz_table", fuzz.reshape(-1, 1))
package.write(Path(sys.argv[2]))
