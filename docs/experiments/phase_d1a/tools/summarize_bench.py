# Item 202: N-character cost table from results/bench_*.json (char_bench.py). Each row's delta is
# against the empty bench scene (skyline42_vat0) of the same mode (raster / RT refit / RT rebuild).
#   python -P docs/experiments/phase_d1a/tools/summarize_bench.py
import json
import os

R = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "results")


def load(name):
    with open(os.path.join(R, name), encoding="utf-8") as f:
        return json.load(f)


def group(p, prefix):
    return round(sum(v for k, v in p.items() if k.startswith(prefix)), 4)


def main():
    raster, lodfull = load("bench_raster.json"), load("bench_raster_lodfull.json")
    refit, rebuild = load("bench_rt_refit.json"), load("bench_rt_rebuild.json")
    rows = []
    for mode, runs, base_runs in (("raster auto", raster, raster), ("raster full", lodfull, raster),
                                  ("rt refit", refit, refit), ("rt rebuild", rebuild, rebuild)):
        base = next(r for r in base_runs if r["scene"] == "skyline42_vat0")
        for r in runs:
            if r["scene"] == "skyline42_vat0":
                continue
            p = r["passes"]
            rows.append({"mode": mode, "scene": r["scene"].replace("skyline42_", ""),
                         "characters": r["characters"], "vat_instances": r["vat_instances"],
                         "p50_ms": r["p50_ms"], "p99_ms": r["p99_ms"], "d_p50_ms": round(r["p50_ms"] - base["p50_ms"], 3),
                         "d_gpu_ms": round(r["gpu_ms"] - base["gpu_ms"], 3),
                         "skin_gpu_ms": p.get("character_skin", 0.0),
                         "d_csm_ms": round(group(p, "csm_") - group(base["passes"], "csm_"), 3),
                         "d_gbuffer_ms": round(p.get("pbr_gbuffer", 0) - base["passes"].get("pbr_gbuffer", 0), 3),
                         "d_rt_ms": round(group(p, "rt_") - group(base["passes"], "rt_"), 3),
                         "animate_cpu_ms": r["animate_ms"], "skinned_vertices": r["skinned_vertices"],
                         "validation_errors": r["validation_errors"]})
    with open(os.path.join(R, "bench_summary.json"), "w", encoding="utf-8") as f:
        json.dump(rows, f, indent=1)
    print("| 모드 | 장면 | p50 | Δp50 | ΔGPU | 스킨 GPU | ΔCSM | ΔG-버퍼 | ΔRT | 애니 CPU | 검증 |")
    print("| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for x in rows:
        print(f"| {x['mode']} | {x['scene']} | {x['p50_ms']:.2f} | {x['d_p50_ms']:+.2f} | {x['d_gpu_ms']:+.2f} | "
              f"{x['skin_gpu_ms']:.3f} | {x['d_csm_ms']:+.2f} | {x['d_gbuffer_ms']:+.2f} | {x['d_rt_ms']:+.2f} | "
              f"{x['animate_cpu_ms']:.3f} | {x['validation_errors']} |")


if __name__ == "__main__":
    main()
