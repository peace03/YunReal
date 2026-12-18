# Summary of an mcp_bench result for the 2026 lighting passes (rtl_*).
#   python -P bench_summary.py <result.bench.json>
import json
import sys

d = json.load(open(sys.argv[1], encoding="utf-8"))
for name, v in d["summary"].items():
    passes = v.get("passes", {})
    rtl = {k: x for k, x in passes.items() if k.startswith("rtl_")}
    gi = sum(x for k, x in rtl.items() if k.startswith(("rtl_ddgi", "rtl_hc")))
    ml = sum(x for k, x in rtl.items() if k.startswith("rtl_restir"))
    print(f"{name:20s} p50 {v['p50_ms']:6.2f}  gpu {v['gpu_ms']:5.2f}  deferred {passes.get('pbr_deferred_lighting', 0):.3f}"
          f"  gi {gi:.3f}  restir {ml:.3f}  upsample {rtl.get('rtl_upsample', 0):.3f}")
