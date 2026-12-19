# Item 181: MCP step lists for the weather captures on path D d12 (player + review_cam, 1080p, 48
# frames each). One fresh `yunreal_player --mcp` session per list (run_caps.ps1).
#   python -P docs/experiments/phase_b3/tools/make_steps.py
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
B3 = os.path.dirname(HERE)
OUT = "docs/experiments/phase_b3/out/cap"


def capture(tag, cams=("player", "review_cam"), frames=48):
    return [{"tool": "render.capture_aov",
             "args": {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames,
                      "output_dir": f"{OUT}/{tag}/{cam}", "camera_entity": cam}} for cam in cams]


def weather(state, intensity=1.0, density=1.0):
    return {"tool": "weather.set", "args": {"state": state, "intensity": intensity, "transition_s": 0,
                                            "particle_density": density}}


LISTS = {
    # Bit identity: the same steps on the base (origin/main) and the new player, and a settled clear
    # Weather component added by scene.patch.
    "cap_none": capture("none"),
    "cap_clear_component": [{"tool": "scene.patch", "args": {"patch": [
        {"op": "add", "path": "/entities/-", "value": {"id": "Weather", "components": {"Weather": {"state": "clear"}}}}]}}]
        + capture("clear_component"),
    "cap_states": [s for st in ("rain", "fog", "wind", "storm") for s in [weather(st)] + capture(st)],
    "cap_blend": [s for k in (0.25, 0.5, 0.75) for s in [weather("rain", k)] + capture(f"rain_{int(k * 100)}", ("player",))],
}

for name, steps in LISTS.items():
    with open(os.path.join(B3, "steps", name + ".json"), "w", encoding="utf-8") as f:
        json.dump(steps, f, indent=1)
print("wrote", ", ".join(LISTS))
