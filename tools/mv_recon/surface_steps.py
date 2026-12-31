"""Moving a surface by the pull of pictures without tearing it: Large Steps style spreading (Nicolet et al. 2021, own code), a softened
way back for outlines and landmarks, and an Adam with one step size for the whole surface."""
from __future__ import annotations

import numpy as np
import torch

F = torch.float32


def sparse(m):
    m = m.tocsr()
    return torch.sparse_csr_tensor(torch.tensor(m.indptr, dtype=torch.int64), torch.tensor(m.indices, dtype=torch.int64), torch.tensor(m.data, dtype=F),
                                   size=m.shape, check_invariants=False).cuda()


def laplacian(edges, n):
    """Umbrella operator I - D^-1 A."""
    from scipy import sparse as sp
    a = sp.coo_matrix((np.ones(2 * len(edges)), (np.r_[edges[:, 0], edges[:, 1]], np.r_[edges[:, 1], edges[:, 0]])), shape=(n, n)).tocsr()
    return sp.eye(n).tocsr() - sp.diags(1 / np.maximum(np.asarray(a.sum(1)).ravel(), 1)) @ a


def spread_matrix(edges, n, k):
    """I + k (D - A)."""
    from scipy import sparse as sp
    a = sp.coo_matrix((np.ones(2 * len(edges)), (np.r_[edges[:, 0], edges[:, 1]], np.r_[edges[:, 1], edges[:, 0]])), shape=(n, n)).tocsr()
    return (sp.eye(n) + k * (sp.diags(np.asarray(a.sum(1)).ravel()) - a)).tocsr()


def mirrored(x):
    """Partner of every vertex under x -> -x on a symmetric mesh."""
    from scipy.spatial import cKDTree
    d, i = cKDTree(x).query(x * [-1, 1, 1])
    return i, d


class Spread(torch.autograd.Function):
    """d = (I + k L)^-1 u by conjugate gradients, the same solve backwards: a push on one vertex moves its neighbourhood
    (Nicolet et al. 2021, "Large Steps in Inverse Rendering of Geometry", own implementation)."""

    @staticmethod
    def solve(a, u, start=None, steps=30):
        x = u.clone() if start is None else start.clone()
        r = u - torch.sparse.mm(a, x)
        p, rr = r, (r * r).sum(0)
        limit = 1e-16 * (u * u).sum().clamp_min(1e-20)
        for k in range(steps):
            ap = torch.sparse.mm(a, p)
            alpha = rr / (p * ap).sum(0).clamp_min(1e-30)
            x = x + alpha * p
            r = r - alpha * ap
            new = (r * r).sum(0)
            if k % 8 == 7 and bool(new.max() < limit):  # reading the number stops the card: not every round
                break
            p, rr = r + new / rr.clamp_min(1e-30) * p, new
        return x

    @staticmethod
    def forward(ctx, u, a):
        ctx.a = a
        return Spread.solve(a, u)

    @staticmethod
    def backward(ctx, g):
        return Spread.solve(ctx.a, g), None


class WidePull(torch.autograd.Function):
    """Passes positions on unchanged and spreads the pull that comes back over the neighbourhood (low pass (I + k L)^-1)."""

    @staticmethod
    def forward(ctx, x, a):
        ctx.a = a
        return x.view_as(x)

    @staticmethod
    def backward(ctx, g):
        return Spread.solve(ctx.a, g, steps=48), None


class EvenAdam:
    """Adam with one step size for the whole surface: vertices that hardly any pixel sees must not take full steps."""

    def __init__(self, var, rate, betas=(0.9, 0.99)):
        self.var, self.rate, self.betas, self.k = var, rate, betas, 0
        self.m = [torch.zeros_like(v) for v in var]
        self.v = [torch.zeros(()).cuda() for _ in var]

    def step(self, scale):
        self.k += 1
        a, b = self.betas
        with torch.no_grad():
            for i, x in enumerate(self.var):
                g = x.grad
                size = g.norm(dim=1)
                seen = size[size > 0]
                top = torch.kthvalue(seen, max(1, int(0.98 * len(seen)))).values if len(seen) else size.max()
                g = g * (top / size.clamp_min(1e-30)).clamp_max(1)[:, None]  # a few torn vertices must not set the pace
                self.m[i] = a * self.m[i] + (1 - a) * g
                self.v[i] = b * self.v[i] + (1 - b) * top ** 2
                x -= self.rate[i] * scale * (self.m[i] / (1 - a ** self.k)) / (torch.sqrt(self.v[i] / (1 - b ** self.k)) + 1e-12)
                x.grad = None
