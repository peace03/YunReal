"""Pictures of the generated mesh and the registered head for every square of views.py, and the sheet with the input and the renders.

usage: python -I sheet.py shapes <raw .npz> <refined .npz> <squares .json> <out folder>
       python -I sheet.py sheet <squares .json> <views.json> <shapes folder> <renders folder> <_soft or -> <out .png>
       python -I sheet.py compare <squares .json> <views.json> <before renders> <after renders> <_soft or -> <out .png>
Everything written shows or comes from the input pictures: local data.
"""
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mv_recon"))
SIZE, FINE = 720, 2
LABELS = {"front": "정면", "deg45": "45도", "side": "측면", "eye_1to1": "눈 1:1", "nose_1to1": "코 1:1", "skin_1to1": "피부 1:1", "hair_1to1": "헤어 1:1"}
TITLES = ["입력 (AI 생성 가상 인물)", "TRELLIS.2 원시 메시 (음영)", "TRELLIS.2 원시 메시 (법선)", "GNM 정합 형상 (음영)", "Nobody 최종 (실시간)"]


def picture(x, n, t, cam, box, eyes=None):
    """Clay and normals, both sides of a face look the same. x, n, t on the card."""
    import torch
    import cameras
    import raster
    big = SIZE * FINE
    c = torch.tensor(cam, dtype=torch.float32).cuda()
    r = cameras.FLIP.float() @ cameras.rotation(c[:3])
    p = x @ r.T + c[3:6]
    k = big / (box[3] - box[1])
    f = 3.54 * k * torch.exp(c[6])
    xy = torch.stack([f * p[:, 0] / p[:, 2] + (0.5 - box[0]) * k, f * p[:, 1] / p[:, 2] + (0.5 - box[1]) * k], 1)
    keep = torch.cat([((q > -40) & (q < big + 40)).all(1) for q in (xy[s].mean(1) for s in t.split(4_000_000))])
    t = t[keep]
    hit = raster.rasterize(xy, p[:, 2], t, big, big)
    w, v, b = raster.pixels(hit, xy, p[:, 2], t)
    norm = torch.nn.functional.normalize
    m = norm(raster.interpolate(n @ r.T, v, b), dim=1) * torch.tensor([1.0, -1, -1]).cuda()
    m = torch.where(m[:, 2:] < 0, -m, m)
    light, fill = (norm(torch.tensor(q), dim=0).cuda() for q in ([0.45, 0.45, 0.75], [-0.7, 0.1, 0.5]))
    clay, normal = torch.full((big, big, 3), 0.18).cuda(), torch.zeros((big, big, 3)).cuda()
    clay[w[:, 0], w[:, 1]] = (0.08 + 0.75 * (m @ light).clamp(0, 1) + 0.2 * (m @ fill).clamp(0, 1))[:, None] * torch.tensor([1.0, 0.93, 0.88]).cuda()
    normal[w[:, 0], w[:, 1]] = m * 0.5 + 0.5
    return [Image.fromarray((q.clamp(0, 1).cpu().numpy() * 255).astype("u1")).resize((SIZE, SIZE), Image.LANCZOS) for q in (clay ** (1 / 1.8), normal)]


def ball(e, rings=96):
    """A sphere as a mesh: the head has no eyeballs of its own."""
    a, b = np.meshgrid(np.linspace(0, np.pi, rings), np.linspace(0, 2 * np.pi, 2 * rings, endpoint=False), indexing="ij")
    n = np.stack([np.sin(a) * np.cos(b), np.cos(a), np.sin(a) * np.sin(b)], -1).reshape(-1, 3)
    i, j = (q.reshape(-1) for q in np.meshgrid(np.arange(rings - 1), np.arange(2 * rings), indexing="ij"))
    at = lambda r, s: r * 2 * rings + s % (2 * rings)  # noqa: E731
    return e[:3] + e[3] * n, n, np.concatenate([np.stack([at(i, j), at(i + 1, j), at(i, j + 1)], 1), np.stack([at(i, j + 1), at(i + 1, j), at(i + 1, j + 1)], 1)])


def shapes(source, refined, squares, out):
    import torch
    import raster
    os.makedirs(out, exist_ok=True)
    m, d = np.load(source), np.load(refined)
    data = json.load(open(squares, encoding="utf-8"))
    gpu = lambda a, kind=torch.float32: torch.tensor(a.astype("f4" if kind == torch.float32 else "i8")).cuda()  # noqa: E731
    x, t = gpu(d["x"]), gpu(d["tris"], torch.int64)
    parts = [(x, raster.vertex_normals(x, t), t)]
    for e in d["eyes"]:
        p, n, q = ball(e.astype(float))
        parts.append((gpu(p), gpu(n), gpu(q, torch.int64) + sum(len(a[0]) for a in parts)))
    head = [torch.cat(a) for a in zip(*parts)]
    raw = [gpu(m["x"]), gpu(m["n"]), gpu(m["tri"][m["seen"]], torch.int64)]
    for name, s in data.items():
        for kind, im in zip(("raw_clay", "raw_normal"), picture(*raw, s["cam"], s["box"])):
            im.save(f"{out}/{name}_{kind}.png")
        picture(*head, s["cam"], s["box"])[0].save(f"{out}/{name}_head.png")


def sheet(squares, config, folder, renders, end, out):
    data = json.load(open(squares, encoding="utf-8"))
    files = {v["name"]: v["image"] for v in json.load(open(config, encoding="utf-8"))["views"]}
    end = "" if end == "-" else end
    font, small = (ImageFont.truetype(os.path.join(os.environ["WINDIR"], "Fonts", "malgun.ttf"), s) for s in (24, 20))
    gap, bar, left = 6, 44, 110
    im = Image.new("RGB", (left + 5 * (SIZE + gap), bar + len(LABELS) * (SIZE + gap)), (18, 18, 18))
    draw = ImageDraw.Draw(im)
    for k, t in enumerate(TITLES):
        draw.text((left + k * (SIZE + gap) + 8, 6), t, font=font, fill=(235, 235, 235))
    for i, (name, label) in enumerate(LABELS.items()):
        y = bar + i * (SIZE + gap)
        draw.text((10, y + SIZE // 2), label, font=font, fill=(235, 235, 235))
        s = data[name]
        if s["picture"]:
            p = Image.open(files[s["picture"]]).convert("RGB")
            h, move = p.height, (p.width - p.height) / 2  # squares are measured in picture heights around the middle
            cell = p.transform((SIZE, SIZE), Image.EXTENT, [s["box"][0] * h + move, s["box"][1] * h, s["box"][2] * h + move, s["box"][3] * h], Image.BICUBIC, fillcolor=(40, 40, 40))
        else:
            cell = Image.new("RGB", (SIZE, SIZE), (40, 40, 40))
            ImageDraw.Draw(cell).text((180, SIZE // 2 - 20), "입력에 45도 그림이 없음 (3면도)", font=small, fill=(200, 200, 200))
        r = Image.open(f"{renders}/{name}{end}.png").convert("RGB")
        edge = (r.width - r.height) // 2
        cells = [cell] + [Image.open(f"{folder}/{name}_{k}.png") for k in ("raw_clay", "raw_normal", "head")]
        cells.append(r.crop((edge, 0, edge + r.height, r.height)).resize((SIZE, SIZE), Image.LANCZOS))
        for k, c in enumerate(cells):
            im.paste(c, (left + k * (SIZE + gap), y))
    im.save(out)


def compare(squares, config, before, after, end, out):
    data = json.loads(open(squares, encoding="utf-8").read())
    files = {v["name"]: v["image"] for v in json.loads(open(config, encoding="utf-8").read())["views"]}
    end = "" if end == "-" else end
    if end not in ("", "_soft"):
        raise ValueError("use - for studio or _soft for soft light")
    font = ImageFont.truetype(os.path.join(os.environ["WINDIR"], "Fonts", "malgun.ttf"), 21)
    gap, bar, left = 6, 44, 110
    canvas = Image.new("RGB", (left + 3 * (SIZE + gap), bar + len(LABELS) * (SIZE + gap)), (18, 18, 18))
    draw = ImageDraw.Draw(canvas)
    for col, title in enumerate(("3면도 입력", "옵션 1 이전 최종", "이번 최종")):
        draw.text((left + col * (SIZE + gap) + 8, 8), title, font=font, fill=(235, 235, 235))
    for row, (name, label) in enumerate(LABELS.items()):
        y = bar + row * (SIZE + gap)
        draw.text((8, y + SIZE // 2), "측면 90도" if name == "side" else label, font=font, fill=(235, 235, 235))
        view = data[name]
        if view["picture"]:
            with Image.open(files[view["picture"]]) as image:
                h, dx = image.height, (image.width - image.height) / 2
                extent = [v * h + (dx if k % 2 == 0 else 0) for k, v in enumerate(view["box"])]
                cell = image.convert("RGB").transform((SIZE, SIZE), Image.EXTENT, extent, Image.BICUBIC, fillcolor=(40, 40, 40))
                canvas.paste(cell, (left, y))
        for col, folder in enumerate((before, after), 1):
            with Image.open(os.path.join(folder, f"{name}{end}.png")) as image:
                side = min(image.size)
                x, top = (image.width - side) // 2, (image.height - side) // 2
                cell = image.crop((x, top, x + side, top + side)).convert("RGB").resize((SIZE, SIZE), Image.LANCZOS)
                canvas.paste(cell, (left + col * (SIZE + gap), y))
    canvas.save(out)


if __name__ == "__main__":
    {"shapes": shapes, "sheet": sheet, "compare": compare}[sys.argv[1]](*sys.argv[2:])
