"""Declarative PROPS table -> scene patch ops, one shared factory for every scenario prop.

A row is {"id", "position"} plus optional "size" (cube edge, m), "mass", "motion_type", "tags"; the
scenario's "prop_defaults" fills what a row leaves out. Each row becomes a body entity `<id>` (transform,
rigid body, box collider) and a child `<id>Mesh` cube of the same size.
"""
from __future__ import annotations

DEFAULTS = {"size": 0.3, "mass": 1.0, "motion_type": "dynamic", "tags": ["qa"]}


def prop_ops(props, defaults=None):
    ops = []
    for row in props:
        p = {**DEFAULTS, **(defaults or {}), **row}
        body = {"id": p["id"], "components": {
            "Transform": {"position": p["position"]},
            "RigidBody": {"motion_type": p["motion_type"], "mass": p["mass"]},
            "Collider": {"shape": "box", "half_extents": [p["size"] / 2] * 3}}, "tags": p["tags"]}
        mesh = {"id": p["id"] + "Mesh", "parent": p["id"], "components": {
            "Transform": {"scale": [p["size"]] * 3}, "MeshRenderer": {"mesh": "procedural://cube"}}}
        ops += [{"op": "add", "path": "/entities/-", "value": v} for v in (body, mesh)]
    return ops


def self_test():
    body, mesh = prop_ops([{"id": "A", "position": [1, 2, 3]}], {"size": 0.4, "mass": 3.0})
    assert body["value"]["components"]["Collider"]["half_extents"] == [0.2] * 3
    assert body["value"]["components"]["RigidBody"] == {"motion_type": "dynamic", "mass": 3.0}
    assert mesh["value"]["parent"] == "A" and mesh["value"]["components"]["Transform"]["scale"] == [0.4] * 3
    print("props self-test OK")
