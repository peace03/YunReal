"""Calibrate the fitted material against actual before/draft engine renderings.

usage: python -I calibrate_skin.py <fit.npz> <fit-report.json> <input folder>
                                   <front mask.npz> <squares.json> <Nobody data>
                                   <before renders> <draft renders> <calibrated.npz> <calibration.json>
All values, including patch colours and the effective reflectance, are local.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.optimize import least_squares

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "portrait_extract"))
from skin_model import Skin, lab, linear

LANDMARKS = (151, 50, 280, 205, 425)
WEIGHT = np.array([0.45, 1.0, 1.0, 1.0, 1.0])
LUMINANCE = np.array([0.2126, 0.7152, 0.0722])


def patches(picture, centre, radius):
    rgb = linear(np.asarray(picture.convert("RGB")) / 255.0)
    median, contrasts = [], []
    for x, y in centre:
        x, y = round(x), round(y)
        texels = rgb[max(0, y-radius):y+radius+1, max(0, x-radius):x+radius+1].reshape(-1, 3)
        if len(texels) < 64:
            raise ValueError("not enough pixels in a colour calibration patch")
        median.append(np.median(texels, axis=0))
        luminance = np.log(np.maximum(texels @ LUMINANCE, 1e-6))
        centre_luma, highlight = np.quantile(luminance, [0.5, 0.95])
        contrasts.append(highlight - centre_luma)
    return np.stack(median), np.array(contrasts)


def render_patches(folder, centre):
    values, contrast = [], []
    for suffix in ("", "_soft"):
        with Image.open(Path(folder) / f"front{suffix}.png") as image:
            dx = (image.width - image.height) / 2
            rgb, spread = patches(image, centre * image.height + [dx, 0], max(5, round(image.height * 0.018)))
            values.append(rgb)
            contrast.append(spread)
    return np.stack(values), np.stack(contrast)


def main(fit_path, fit_report, input_path, front_mask, squares, nobody, before, draft, out, report):
    file = json.loads(Path(fit_report).read_text(encoding="utf-8"))
    box = np.asarray(json.loads(Path(squares).read_text(encoding="utf-8"))["front"]["box"])
    with np.load(front_mask) as mask, Image.open(Path(input_path) / "front.png") as source:
        marks = mask["landmarks"][list(LANDMARKS)]
        target, ref_contrast = patches(source, marks, max(5, round(source.height * 0.018)))
        horizontal = (source.width - source.height) / 2
        centre = ((marks - [horizontal, 0]) / source.height - box[:2]) / (box[2:] - box[:2])
    base, contrast = render_patches(before, centre)
    interim, contrast_draft = render_patches(draft, centre)
    skin = Skin(nobody)
    old = np.asarray(file["baseline_proxy"]["log_pigment"])
    fitted = np.asarray(file["selected"]["log_pigment"])
    def to_rgb(p):
        return np.exp(skin.log(p)[0])

    original = to_rgb(old)
    step = to_rgb(fitted) - original
    # Estimate the engine's channel response with two renders, retaining a conservative slope
    # for channels whose direction is too weak to measure with the draft.
    measured = np.median(interim - base, axis=(0, 1))
    gain = np.clip(np.divide(measured, step, out=np.ones(3), where=np.abs(step) > 0.025), 0.3, 2.0)
    observed_lab = lab(target)

    def residual(pigment):
        predicted = np.maximum(base + gain * (to_rgb(pigment) - original), 1e-5)
        diff = (lab(predicted) - observed_lab) * [1.0, 1.2, 0.7]
        return np.r_[((diff * WEIGHT[None, :, None]).reshape(-1) / 6.0), 0.5 * (pigment - fitted)]

    result = least_squares(residual, fitted, bounds=(skin.LOW, skin.HIGH), loss="soft_l1")
    if not result.success or not np.isfinite(result.x).all():
        raise ValueError("could not calibrate the fitted skin against the engine captures")
    # Within each small patch, log-luminance spread is an exposure-invariant proxy for sheen.
    ratio = np.median((ref_contrast[None] + 0.025) / (contrast + 0.025))
    effective_specular = 0.028 * np.clip(ratio, 0.45, 1.15)
    with np.load(fit_path) as fit:
        calibrated = dict(fit) | {"log_pigment": result.x, "specular": effective_specular}
    np.savez_compressed(out, **calibrated)
    Path(report).write_text(json.dumps(dict(log_pigment=result.x.tolist(), roughness=float(calibrated["roughness"]),
                                            effective_specular=float(effective_specular), response_gain=gain.tolist(),
                                            reference_patch_lab=observed_lab.tolist(),
                                            before_spread=contrast.tolist(), draft_spread=contrast_draft.tolist()),
                                       indent=2, allow_nan=False), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:])
