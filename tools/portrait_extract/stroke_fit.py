"""Short strokes, spots and lines out of maps of the texture square (row 0 is v = 0, MM millimetres per texel)."""
import numpy as np
import torch
from scipy import ndimage

MM = 400 / 2048
TURNS = 16  # directions tried; the tables hold 64


def kernel(size, sigma, half, turn, kind, device):
    """Stroke as the map generator draws it: window (1 - u^2)^2 along, `even` groove, `odd` fold or `dot` profile across."""
    k = torch.fft.fftfreq(size, 1 / size, device=device) * MM
    y, x = torch.meshgrid(k, k, indexing="ij")
    c, s = np.cos(turn * np.pi / TURNS), np.sin(turn * np.pi / TURNS)
    u, q = (x * c + y * s) / half, (y * c - x * s) / sigma
    w = torch.clamp(1 - u * u, min=0) ** 2
    e = torch.exp(-0.5 * q * q)
    return w * {"even": e - 0.5 * torch.exp(-0.125 * q * q), "odd": q * e, "dot": e}[kind]


def strokes(target, trust, shapes, count, rounds=12, floor=0.0, near=1.6):
    """Matching pursuit. target (channels, n, n), trust (n, n); shapes [(sigma, half length, kind, code)].
    Returns rows x mm, y mm, turn, code, amplitude per channel, and what is left of the target."""
    dev = "cuda" if torch.cuda.is_available() else "cpu"
    n = target.shape[-1]
    R, W = torch.tensor(target, dtype=torch.float32, device=dev), torch.tensor(trust, dtype=torch.float32, device=dev)
    R = R * W
    bank = [(s, h, kind, code, turn) for s, h, kind, code in shapes for turn in range(TURNS)]
    norm = [float((kernel(n, s, h, t, kind, dev) ** 2).sum()) for s, h, kind, code, t in bank]
    rows, each = [], int(np.ceil(count / rounds * 1.4))
    for _ in range(rounds):
        F = torch.fft.rfft2(R)
        best, arg = torch.zeros((n, n), device=dev), torch.zeros((n, n), dtype=torch.long, device=dev)
        amp = torch.zeros_like(R)
        for i, (s, h, kind, code, turn) in enumerate(bank):
            K = torch.conj(torch.fft.rfft2(kernel(n, s, h, turn, kind, dev)))
            a = torch.fft.irfft2(F * K, s=(n, n)) / norm[i]
            g = (a * a).sum(0) * norm[i]
            m = g > best
            best = torch.where(m, g, best)
            arg = torch.where(m, i, arg)
            amp = torch.where(m, a, amp)
        r = max(1, round(near / MM))
        top = (best == torch.nn.functional.max_pool2d(best[None, None], 2 * r + 1, 1, r)[0, 0]) & (W > 0.35) & (best > floor)
        at = torch.nonzero(top.flatten())[:, 0]
        at = at[torch.argsort(best.flatten()[at], descending=True)[:each]]
        left = count - sum(map(len, rows))
        at = at[:left]
        if not len(at):
            break
        A, I = amp.flatten(1)[:, at], arg.flatten()[at]
        new = torch.zeros_like(F)
        for i in torch.unique(I).tolist():
            m = I == i
            d = torch.zeros((R.shape[0], n * n), device=dev)
            d[:, at[m]] = A[:, m]
            s, h, kind, code, turn = bank[i]
            new += torch.fft.rfft2(d.reshape(-1, n, n)) * torch.fft.rfft2(kernel(n, s, h, turn, kind, dev))
        D = torch.fft.irfft2(new, s=(n, n)) * W
        step = float(torch.clamp((R * D).sum() / (D * D).sum().clamp(min=1e-12), 0, 1))  # neighbours overlap: the best common step
        R = R - step * D
        A = A * step
        codes = torch.tensor([b[3] for b in bank], device=dev)[I]
        turns = torch.tensor([b[4] for b in bank], device=dev)[I]
        rows.append(torch.cat([torch.stack([(at % n + 0.5) * MM, (at // n + 0.5) * MM, turns, codes]).float(), A]).T.cpu().numpy())
    return np.concatenate(rows) if rows else np.zeros((0, 4 + target.shape[0])), R.cpu().numpy()


def spots(mel, blood, trust, least=1.0, most=60):
    """Round dark marks of 0.4 to 1.6 mm radius: x, y, radius, melanin times, blood times."""
    out, m = [], mel.copy()
    for _ in range(3):
        best, size = np.zeros_like(m), np.zeros_like(m)
        for r in (0.45, 0.65, 0.95, 1.35):
            s = r / MM / 1.4
            a = (ndimage.gaussian_filter(m, s) - ndimage.gaussian_filter(m, 1.9 * s)) * 2.6
            hold = a > best
            best[hold], size[hold] = a[hold], r
        # a line answers too: the mark must stand out against its surroundings in every direction
        ring = np.max([np.maximum(ndimage.shift(ndimage.gaussian_filter(m, 2), (dy, dx), order=0), ndimage.shift(ndimage.gaussian_filter(m, 2), (-dy, -dx), order=0))
                       for dy, dx in ((0, 12), (12, 0), (9, 9), (9, -9))], 0)
        top = (best == ndimage.maximum_filter(best, 25)) & (best > least) & (trust > 0.7) & (ring < 0.35 * best)
        for y, x in np.argwhere(top):
            if len(out) < most:
                r, b = size[y, x], max(0.0, float(blood[max(0, y - 1):y + 2, max(0, x - 1):x + 2].mean()))
                out.append([(x + 0.5) * MM, (y + 0.5) * MM, r, float(np.exp(min(1.5 * best[y, x], 3.2))), float(np.exp(min(b, 0.8)))])
                yy, xx = np.ogrid[:m.shape[0], :m.shape[1]]
                m -= best[y, x] * np.exp(-((yy - y) ** 2 + (xx - x) ** 2) * MM * MM / (1.2 * r * r))
    return np.array(out).reshape(-1, 5)


def lines(dark, trust, sigma=0.45, half=3.0, start=0.10, keep=0.055):
    """Long dark grooves of `dark` (positive = darker). Returns [points in mm (n, 2), mean strength], longest first."""
    dev = "cuda" if torch.cuda.is_available() else "cpu"
    n = dark.shape[0]
    F = torch.fft.rfft2(torch.tensor(dark * trust, dtype=torch.float32, device=dev))
    best, arg = torch.full((n, n), -1.0, device=dev), torch.zeros((n, n), dtype=torch.long, device=dev)
    for t in range(TURNS):
        k = kernel(n, sigma, half, t, "even", dev)
        k = k - k.sum() / (k != 0).sum() * (k != 0)
        a = torch.fft.irfft2(F * torch.conj(torch.fft.rfft2(k)), s=(n, n)) / (k * k).sum()
        m = a > best
        best, arg = torch.where(m, a, best), torch.where(m, t, arg)
    best, arg = best.cpu().numpy(), arg.cpu().numpy()
    th = arg * np.pi / TURNS
    dx, dy = -np.sin(th), np.cos(th)
    yy, xx = np.indices((n, n))
    side = [ndimage.map_coordinates(best, [yy + s * 1.5 * dy, xx + s * 1.5 * dx], order=1) for s in (1, -1)]
    ridge = (best >= side[0]) & (best >= side[1]) & (best > keep) & (trust > 0.6)
    lab, k = ndimage.label(ridge, np.ones((3, 3)))
    strong = ndimage.maximum(best, lab, np.arange(1, k + 1)) if k else []
    used, out = np.zeros((n, n), bool), []
    for i in np.argsort(-np.asarray(strong)):
        if strong[i] < start:
            break
        ys, xs = np.nonzero(lab == i + 1)
        if len(ys) < 12:
            continue
        j = np.argmax(best[ys, xs])
        halves = []
        for sgn in (1, -1):  # walk along the direction field
            p, d, pts = np.array([xs[j], ys[j]], float), None, []
            while len(pts) < 400:
                x, y = np.round(p).astype(int)
                if not (3 < x < n - 4 and 3 < y < n - 4) or best[y, x] < keep or trust[y, x] < 0.5 or (used[y, x] and len(pts) > 6):
                    break
                a = th[y, x]
                v = np.array([np.cos(a), np.sin(a)])
                if d is None:
                    d = v * sgn
                v = v if v @ d > 0 else -v
                if v @ d < 0.6:
                    break
                d = v * 0.6 + d * 0.4
                d /= np.linalg.norm(d)
                nrm = np.array([-d[1], d[0]])
                g = [best[tuple(np.round((p + nrm * o)[::-1]).astype(int))] for o in (-1, 0, 1)]
                p = p + nrm * (np.argmax(g) - 1) * 0.5
                pts.append(p.copy())
                p = p + d * 1.5
            halves.append(pts)
        q = np.array(halves[1][::-1] + halves[0][1:])
        if len(q) < 8:
            continue
        x, y = np.round(q).astype(int).T
        used[y, x] = True
        for o in range(-3, 4):
            used[np.clip(y + o, 0, n - 1), x] = used[y, np.clip(x + o, 0, n - 1)] = True
        out.append([(q + 0.5) * MM, float(best[y, x].mean())])
    length = lambda q: np.linalg.norm(np.diff(q, axis=0), axis=1).sum()  # noqa: E731
    return sorted(([q, s] for q, s in out if length(q) > 3.0), key=lambda e: -length(e[0]))


def direction(a, trust, fine=1.2, wide=14):
    """Grain direction from the structure tensor: (cos 2t, sin 2t) times how clear it is."""
    a = ndimage.gaussian_filter(a, fine)
    gy, gx = np.gradient(a)
    w = trust
    J = [ndimage.gaussian_filter(v * w, wide) for v in (gx * gx, gy * gy, gx * gy)]
    d = J[0] + J[1] + 1e-9
    return np.stack([-(J[0] - J[1]) / d, -2 * J[2] / d], -1)
