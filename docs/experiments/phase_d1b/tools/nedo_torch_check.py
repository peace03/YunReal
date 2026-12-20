# Item 204 (Phase D1-b): reference output of the UPSTREAM NeDO network (zhojyu/nedo nedo/nn/network.py,
# LearnedOptimizer.forward with the public checkpoint) on a random graph, for the C++ CPU reference
# and the Vulkan port to compare against (yr_anim_vfx_tests "[d1b-nedo]" with YR_NEDO_TORCH_CHECK).
# Needs torch (CPU is enough) in a local venv OUTSIDE the work tree; imports only state.py and
# nn/network.py of the clone (no warp / triton).
#   <venv>/python -I nedo_torch_check.py <nedo clone> <checkpoint.pt> <out.json>
import importlib.util
import json
import sys
import types

import torch


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def main():
    clone, ckpt, out = sys.argv[1], sys.argv[2], sys.argv[3]
    for pkg in ("nedo", "nedo.nn"):
        m = types.ModuleType(pkg)
        m.__path__ = []
        sys.modules[pkg] = m
    state = load("nedo.state", f"{clone}/nedo/state.py")
    net_mod = load("nedo.nn.network", f"{clone}/nedo/nn/network.py")
    weights = torch.load(ckpt, map_location="cpu", weights_only=True)
    net = net_mod.LearnedOptimizer(width=96, depth=1, initial_scale=1e-4)
    net.load_state_dict(weights["network"] if "network" in weights else weights)
    net.eval()

    g = torch.Generator().manual_seed(204)
    n = 48
    edges = set()
    for i in range(n - 1):
        edges.add((i, i + 1))
    for _ in range(3 * n):
        a, b = torch.randint(0, n, (2,), generator=g).tolist()
        if a != b:
            edges.add((min(a, b), max(a, b)))
    edges = sorted(edges)
    e = torch.tensor(edges, dtype=torch.long).T
    loops = torch.arange(n).expand(2, -1)
    graph = net_mod.MeshGraph.build(torch.cat((e, e.flip(0), loops), dim=1), n)
    pinned = torch.rand(n, generator=g) < 0.25
    grad = torch.randn(1, n, 3, generator=g) * 3.0
    lg = torch.randn(1, n, 3, generator=g)
    lu = torch.randn(1, n, 3, generator=g) * 1e-3
    ls = torch.log(torch.full((1, 1, 3), 1e-3)) + 0.3 * torch.randn(1, 1, 3, generator=g)
    with torch.no_grad():
        update, hist = net(gradient=grad, history=state.History(lg, lu, ls), pinned=pinned, graph=graph)
    doc = {
        "n": n, "edges": [list(x) for x in edges], "pinned": [int(x) for x in pinned.tolist()],
        "gradient": grad[0].flatten().tolist(), "last_gradient": lg[0].flatten().tolist(),
        "last_update": lu[0].flatten().tolist(), "log_scale": ls.flatten().tolist(),
        "expect_update": update[0].flatten().tolist(), "expect_log_scale": hist.log_scale.flatten().tolist(),
        "torch": torch.__version__,
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    print(json.dumps({"n": n, "edges": len(edges), "update_abs_max": float(update.abs().max()),
                      "log_scale": doc["expect_log_scale"]}))


if __name__ == "__main__":
    main()
