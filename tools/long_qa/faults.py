"""Artificial defects the gate must catch. A scenario lists them as
  "faults": {name: {"kind": ..., "axis": <axis expected to FAIL>, "at": <action name>, ...}}

kind: patch (scene.patch ops before action `at`) | save_tamper (drop `entity` from the delta file) |
after_load_patch (ops right after load) |
after_load_tool (`tool`, `args` right after load) | rotate_patch (ops inside rotate_return) | rotate_short (turn back
`steps` steps less) | corrupt_capture (overwrite a block of one captured PNG with noise) |
drop_input | replace_keys (`keys`) | patch_args (`args`) | no_grab  (the last four change the input of action `at`).
A "control": true entry is a harmless patch that must still PASS (shows the patch itself does not fail the gate).
"""
from __future__ import annotations

import json
import os
import tempfile

import axes

KINDS = ("patch", "save_tamper", "after_load_patch", "after_load_tool", "rotate_patch", "rotate_short", "corrupt_capture",
         "drop_input", "replace_keys", "patch_args", "no_grab")


def _apply(run, ops):
    import run as runner  # late: run.py imports this module
    runner.qg.apply_ops(run.s, ops)
    run.phys.prev = None if any(o.get("path") == "/components/RigidBody" for o in ops) else run.phys.prev


class Fault:
    def __init__(self, name, spec):
        if spec["kind"] not in KINDS or spec.get("axis") not in axes.AXES + (None,):
            raise ValueError(f"bad fault {name}: {spec}")
        self.name, self.spec, self.kind, self.fired = name, spec, spec["kind"], False

    def on_action(self, run, action):
        if action["name"] != self.spec.get("at"):
            return action
        if self.kind == "patch":
            _apply(run, self.spec["ops"])
        elif self.kind == "drop_input":
            return dict(action, do="wait", keys=[])  # drive / keys never reach the engine
        elif self.kind == "replace_keys":
            return dict(action, keys=self.spec["keys"])
        elif self.kind == "patch_args":
            return dict(action, args=dict(action["args"], **self.spec["args"]))
        elif self.kind == "no_grab":
            return dict(action, grab=False, throw=False)
        return action

    def drop_back_steps(self, action):
        return self.spec["steps"] if self.kind == "rotate_short" and action["name"] == self.spec.get("at") else 0

    def during_rotate(self, run):
        if self.kind == "rotate_patch":
            _apply(run, self.spec["ops"])

    def on_saved_file(self, path):
        if self.kind == "save_tamper":
            with open(path, encoding="utf-8") as f:
                delta = json.load(f)
            if delta["entities"].pop(self.spec["entity"], None) is None:
                raise RuntimeError(f"fault {self.name}: {self.spec['entity']} is not in the delta")
            with open(path, "w", encoding="utf-8") as f:
                json.dump(delta, f)

    def after_load(self, run):
        if self.kind == "after_load_patch":
            _apply(run, self.spec["ops"])
        elif self.kind == "after_load_tool":
            run.render_tick()  # tool state is rebuilt by the first frame after a load
            run.s.call(self.spec["tool"], self.spec["args"])

    def on_capture(self, path, tag, camera):
        if self.kind == "corrupt_capture" and tag == self.spec["tag"] and camera == self.spec["camera"]:
            corrupt(path)
            self.fired = True


def corrupt(path):
    """A GPU-style tile corruption: a quarter of the frame replaced with per-pixel noise."""
    import numpy as np
    from PIL import Image
    a = np.asarray(Image.open(path).convert("RGB")).copy()
    h, w = a.shape[0] // 2, a.shape[1] // 2
    a[:h, :w] = np.random.default_rng(7).integers(0, 256, (h, w, 3), dtype=np.uint8)
    Image.fromarray(a).save(path)


def make(name, scenario):
    spec = scenario["faults"][name]
    if "at" in spec and spec["at"] not in {a["name"] for a in scenario["actions"]}:
        raise ValueError(f"fault {name}: no action named {spec['at']}")  # it would silently never fire
    return Fault(name, spec)


def self_test():
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "save.json")
        with open(p, "w", encoding="utf-8") as f:
            json.dump({"entities": {"A": {}, "B": {}}}, f)
        Fault("t", {"kind": "save_tamper", "axis": "consistency", "entity": "A"}).on_saved_file(p)
        with open(p, encoding="utf-8") as f:
            assert list(json.load(f)["entities"]) == ["B"]
    a = {"name": "walk", "do": "keys", "keys": ["w"]}
    assert Fault("d", {"kind": "drop_input", "at": "walk"}).on_action(None, a)["do"] == "wait"
    assert Fault("d", {"kind": "replace_keys", "at": "walk", "keys": ["s"]}).on_action(None, a)["keys"] == ["s"]
    assert Fault("d", {"kind": "rotate_short", "at": "walk", "steps": 9}).drop_back_steps(a) == 9
    try:
        Fault("x", {"kind": "nope"})
    except ValueError:
        print("long_qa faults self-test OK")
        return
    raise AssertionError("unknown fault kind accepted")
