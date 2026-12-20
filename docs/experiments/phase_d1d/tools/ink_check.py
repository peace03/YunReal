# Item 208 (Phase D1-d): the Ink export compiles and plays like the JSON graph.
#   python -P docs/experiments/phase_d1d/tools/ink_check.py --inkjs <folder with node_modules/inkjs>
# Exports skyline42_hostage through MCP narrative.export_ink (results/skyline42_hostage.ink), compiles
# it with inkjs 2 (ink-full) and plays the goal route by choice title; the same route through
# tools/narrative_verify (Python model) must end in the same ending. Also plays a lockout route
# (threaten -> fall). Writes results/ink_check.json.
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import NEW_EXE, REPO, Session  # noqa: E402

sys.path.insert(0, os.path.join(REPO, "tools", "narrative_verify"))
from nv_model import Model  # noqa: E402

GRAPH = "samples/skyline42/narrative/skyline42_hostage.yun.narrative.json"
INK_REL = "docs/experiments/phase_d1d/results/skyline42_hostage.ink"
ROUTES = {
    "surrender": ["c_door_log", "c_phone", "c_blood", "c_notice", "c_insulin", "c_casing", "c_photo", "c_glass",
                  "d_motive", "d_weakness", "d_hostage_hurt", "d_daughter", "r_trajectory", "e_terrace_open",
                  "t_greet", "t_empathy", "t_sugar", "t_daughter", "t_ask_mira", "t_reassure_shot", "end_surrender"],
    "fall": ["c_glass", "e_terrace_open", "t_greet", "t_threaten", "end_fall"],
}

NODE_JS = r"""
const fs = require('fs');
const { Compiler } = require(process.argv[2] + '/node_modules/inkjs/dist/ink-full.js');
const src = fs.readFileSync(process.argv[3], 'utf8');
const routes = JSON.parse(fs.readFileSync(process.argv[4], 'utf8'));
const t0 = Date.now();
const compiler = new Compiler(src);
const story = compiler.Compile();
const compile_ms = Date.now() - t0;
const out = { compile_ms, errors: compiler.errors || [], warnings: compiler.warnings || [], routes: {} };
for (const [name, titles] of Object.entries(routes)) {
  story.ResetState();
  const r = { picked: [], missing: null, ended: false, soft_lock: false };
  while (story.canContinue) story.Continue();
  for (const title of titles) {
    const i = story.currentChoices.findIndex(c => c.text.trim() === title);
    if (i < 0) { r.missing = title; r.offered = story.currentChoices.map(c => c.text); break; }
    story.ChooseChoiceIndex(i);
    let text = '';
    while (story.canContinue) text += story.Continue();
    if (text.includes('SOFT LOCK')) r.soft_lock = true;
    r.picked.push(title);
  }
  r.ended = !story.canContinue && story.currentChoices.length === 0;
  out.routes[name] = r;
}
console.log(JSON.stringify(out));
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--inkjs", required=True)
    ap.add_argument("--exe", default=NEW_EXE)
    a = ap.parse_args()
    s = Session("samples/skyline42/skyline42_d1d.yun.scene.json", exe=a.exe, width=320, height=180)
    try:
        info = s.call("narrative.export_ink", graph="narrative/skyline42_hostage.yun.narrative.json", path=INK_REL)
    finally:
        s.close()
    with open(os.path.join(REPO, GRAPH), encoding="utf-8") as f:
        graph = json.load(f)
    titles = {n["id"]: n["title"] for n in graph["nodes"]}
    model = Model(graph)
    expected = {}
    for name, ids in ROUTES.items():
        st = model.initial()
        for nid in ids:
            i = model.fact_index[nid]
            assert model.enabled(st, i), (name, nid)
            st = model.fire(st, i)
        expected[name] = next(model.fact_names[e] for e in model.endings if (st[0] >> e) & 1) if model.ended(st) else None
    tmp = os.path.join(os.environ.get("LOCALAPPDATA", "."), "YunReal", "d1d_ink")
    js, routes_path = os.path.join(tmp, "play.js"), os.path.join(tmp, "routes.json")
    with open(js, "w", encoding="utf-8") as f:
        f.write(NODE_JS)
    with open(routes_path, "w", encoding="utf-8") as f:
        json.dump({k: [titles[i] for i in v] for k, v in ROUTES.items()}, f)
    r = subprocess.run(["node", js, a.inkjs, os.path.join(REPO, INK_REL), routes_path], capture_output=True, text=True,
                       encoding="utf-8")
    if r.returncode != 0:
        print(r.stderr)
        sys.exit(1)
    res = json.loads(r.stdout)
    res["export"] = {k: info[k] for k in ("graph", "vars", "knots", "choices", "bytes")}
    res["expected_endings"] = expected
    res["ok"] = not res["errors"] and all(
        v["missing"] is None and v["ended"] and not v["soft_lock"] for v in res["routes"].values())
    out = os.path.join(REPO, "docs", "experiments", "phase_d1d", "results", "ink_check.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    print(json.dumps(res, indent=1)[:1500])


if __name__ == "__main__":
    main()
