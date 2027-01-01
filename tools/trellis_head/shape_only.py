"""Runs the shape half of TRELLIS.2 (MIT) with plain PyTorch on a small GPU.

The original needs CUDA extensions (FlexGEMM, CuMesh, O-Voxel) and imports two renderers that are not free for commercial use. None of
them is needed for a mesh without texture, so this module puts small PyTorch versions of the three functions the networks call in their
place and never imports the rest: a 3 x 3 x 3 convolution over sparse voxels, attention, and the mesh of a flexible dual grid.
Everything that grows with the number of voxels works in slices, so that the last level of a 1024 grid fits into 8 GB.
"""
import importlib
import math
import sys
import types

import torch
import torch.nn as nn
import torch.nn.functional as F

ROWS = 1 << 17  # voxels per slice


def _package(name, path=None):
    m = types.ModuleType(name)
    m.__path__ = [path] if path else []
    sys.modules[name] = m
    return m


def voxel_keys(coords, size):
    c = coords.long()
    key = c[:, 0]
    for k in range(1, 4):
        key = key * (size + 2) + c[:, k] + 1
    return key


def neighbours(coords):
    """Row of every one of the 27 voxels around each voxel, or the number of rows where there is none."""
    n, size = len(coords), int(coords[:, 1:].max()) + 1
    keys, order = voxel_keys(coords, size).sort()
    out = torch.full((n, 27), n, dtype=torch.int32, device=coords.device)
    for v in range(27):
        step = torch.tensor([0, v // 9 - 1, v // 3 % 3 - 1, v % 3 - 1], device=coords.device)
        k = voxel_keys(coords + step, size)
        at = torch.searchsorted(keys, k).clamp_(max=n - 1)
        hit = keys[at] == k
        out[hit, v] = order[at[hit]].int()
    return out


def conv_init(self, in_channels, out_channels, kernel_size, stride=1, dilation=1, padding=None, bias=True, indice_key=None):
    assert kernel_size == 3 and stride == 1 and dilation == 1 and padding is None
    self.weight = nn.Parameter(torch.empty(out_channels, 3, 3, 3, in_channels))
    self.bias = nn.Parameter(torch.zeros(out_channels)) if bias else None
    nn.init.kaiming_uniform_(self.weight, a=math.sqrt(5))


def conv_map(x):
    found = x.get_spatial_cache("neighbours")
    if found is None:
        found = neighbours(x.coords)
        x.register_spatial_cache("neighbours", found)
    return found


def conv_rows(self, feats, near):
    """The convolution for some voxels: `near` are their rows of the map."""
    got = feats[near.clamp(max=len(feats) - 1).long()]
    got *= (near < len(feats))[..., None]
    out = got.flatten(1) @ self.weight.flatten(1).T.to(got.dtype)
    return out if self.bias is None else out + self.bias.to(got.dtype)


def conv_forward(self, x):
    near = conv_map(x)
    step = max(1, ROWS * 64 // x.feats.shape[1])
    return x.replace(torch.cat([conv_rows(self, x.feats, near[i:i + step]) for i in range(0, len(near), step)]))


def block_forward(self, x):
    """ConvNeXt block in slices: only its input and its output are ever whole."""
    near = conv_map(x)
    out = torch.empty_like(x.feats)
    step = max(1, ROWS * 64 // x.feats.shape[1])
    for i in range(0, len(near), step):
        h = self.mlp(self.norm(conv_rows(self.conv, x.feats, near[i:i + step])))
        out[i:i + step] = h + x.feats[i:i + step]
    return x.replace(out)


def attention(*args, **kwargs):
    """Scaled dot product attention for a batch of one sparse tensor."""
    q, *rest = [*args, *kwargs.values()]
    plain = lambda t: t.feats if hasattr(t, "feats") else t[0]  # noqa: E731
    if not rest:
        a, k, v = plain(q).unbind(1)
    elif len(rest) == 1:
        a, (k, v) = plain(q), plain(rest[0]).unbind(1)
    else:
        a, k, v = plain(q), plain(rest[0]), plain(rest[1])
    a, k, v = (t.transpose(0, 1)[None] for t in (a, k, v))
    out = F.scaled_dot_product_attention(a, k.to(a.dtype), v.to(a.dtype))[0].transpose(0, 1)
    return q.replace(out) if hasattr(q, "feats") else out[None]


TILE = {}  # of decode(): the cells whose edges count, and the cells behind the vertices


def dual_grid_mesh(coords, points, crossed, weight, aabb, grid_size, train=False, **_):
    """Every crossed edge of the grid gives a quad between the points of the four voxels around it."""
    low = torch.tensor(aabb[0], device=coords.device, dtype=torch.float32)
    size = (torch.tensor(aabb[1], device=coords.device, dtype=torch.float32) - low) / grid_size
    place = (coords.float() + points.float()) * size + low
    c = torch.cat([torch.zeros_like(coords[:, :1]), coords], 1)
    keys, order = voxel_keys(c, grid_size).sort()
    around = torch.tensor([[[0, 0, 0], [0, 0, 1], [0, 1, 1], [0, 1, 0]], [[0, 0, 0], [1, 0, 0], [1, 0, 1], [0, 0, 1]],
                           [[0, 0, 0], [0, 1, 0], [1, 1, 0], [1, 0, 0]]], device=coords.device)
    quads = []
    for axis in range(3):
        base = c[crossed[:, axis]]
        if TILE:
            base = base[((base[:, 1:] >= TILE["low"]) & (base[:, 1:] < TILE["high"])).all(1)]
        corner = []
        good = torch.ones(len(base), dtype=torch.bool, device=c.device)
        for k in range(4):
            key = voxel_keys(base + F.pad(around[axis, k], (1, 0)), grid_size)
            at = torch.searchsorted(keys, key).clamp_(max=len(keys) - 1)
            good &= keys[at] == key
            corner.append(order[at])
        quads.append(torch.stack(corner, 1)[good])
    q = torch.cat(quads)
    w = weight[:, 0][q]
    if TILE:
        TILE["key"] = voxel_keys(c, grid_size)
        TILE["own"] = ((coords >= TILE["low"]) & (coords < TILE["high"])).all(1)
    first = (w[:, 0] * w[:, 2] > w[:, 1] * w[:, 3])[:, None]
    return place, torch.where(first, q[:, [0, 1, 2, 0, 2, 3]], q[:, [0, 1, 3, 3, 1, 2]]).reshape(-1, 3)


def decode(net, x, size, most=9000, overlap=5):
    """Mesh of a latent with any number of voxels. The decoder is a stack of small convolutions, so a box of the latent with a margin of
    `overlap` voxels gives the middle of the box as the whole does, up to the far end of its reach. Boxes are halved until they hold
    at most `most` voxels. A vertex comes from the box that holds its cell; faces across a border take it from there."""
    if len(x.coords) <= most:
        v, f = net(x)[0]
        return v.cpu(), f.cpu(), 1
    at = x.coords[:, 1:]
    boxes, tiles = [(at.amin(0), at.amax(0) + 1)], []
    while boxes:
        low, high = boxes.pop()
        if not ((at >= low) & (at < high)).all(1).any():
            continue
        if ((at >= low - overlap) & (at < high + overlap)).all(1).sum() <= most or (high - low).max() <= 4:
            tiles.append((low, high))
            continue
        axis = int((high - low).argmax())
        mid = (low[axis] + high[axis]) // 2
        for k in range(2):
            a, b = low.clone(), high.clone()
            (b if k == 0 else a)[axis] = mid
            boxes.append((a, b))
    grow = 16  # cells of the grid per voxel of the latent
    keys, own, place, faces, before = [], [], [], [], 0
    for low, high in tiles:
        part = ((at >= low - overlap) & (at < high + overlap)).all(1)
        TILE.update(low=low * grow, high=high * grow)
        v, f = net(type(x)(feats=x.feats[part], coords=x.coords[part]))[0]
        used = torch.zeros(len(v), dtype=torch.bool, device=v.device)
        used[f] = True
        row = used.cumsum(0) - 1
        keys.append(TILE["key"][used].cpu()), own.append(TILE["own"][used].cpu()), place.append(v[used].cpu())
        faces.append((row[f] + before).cpu())
        before += int(used.sum())
        del v, f, used, row
        torch.cuda.empty_cache()
    TILE.clear()
    keys, own, place, faces = (torch.cat(a) for a in (keys, own, place, faces))
    order = (keys * 2 + (~own).long()).argsort()  # the box that holds the cell first
    first = torch.ones(len(order), dtype=torch.bool)
    first[1:] = keys[order[1:]] != keys[order[:-1]]
    row = torch.empty(len(order), dtype=torch.int64)
    row[order] = first.cumsum(0) - 1
    step = torch.linalg.vector_norm(place[order[1:]] - place[order[:-1]], dim=1)[~first[1:]] * size
    print("tiles %d, the same vertex from two boxes: %.3f cells apart (median), %.3f at 99 %%" % (len(tiles), step.median(), step[::max(1, len(step) // 1000000)].quantile(0.99)))
    return place[order[first]], row[faces], len(tiles)


def load(source):
    """The model and sampler modules of the TRELLIS.2 checkout at `source`, without its packages' __init__ files that pull in the rest."""
    root = _package("trellis2", f"{source}/trellis2")
    _package("trellis2.pipelines", f"{source}/trellis2/pipelines")
    _package("trellis2.representations").Mesh = lambda v, f: (v, f)
    _package("o_voxel")
    _package("o_voxel.convert").flexible_dual_grid_to_mesh = dual_grid_mesh
    conv = types.ModuleType("trellis2.modules.sparse.conv.conv_flex_gemm")
    conv.sparse_conv3d_init, conv.sparse_conv3d_forward = conv_init, conv_forward
    sys.modules[conv.__name__] = conv
    importlib.import_module("trellis2.modules.attention").config.BACKEND = "sdpa"
    sparse = importlib.import_module("trellis2.modules.sparse")
    importlib.import_module("trellis2.modules.sparse.attention.modules")  # the packages load their files late
    for name, m in list(sys.modules.items()):
        if name.startswith("trellis2.modules.sparse") and hasattr(m, "sparse_scaled_dot_product_attention"):
            m.sparse_scaled_dot_product_attention = attention
    vae = importlib.import_module("trellis2.models.sc_vaes.sparse_unet_vae")
    vae.SparseConvNeXtBlock3d._forward = block_forward
    root.models = importlib.import_module("trellis2.models")
    return root.models, sparse, importlib.import_module("trellis2.pipelines.samplers")
