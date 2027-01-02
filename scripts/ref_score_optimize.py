#!/usr/bin/env python3
"""YunReal의 카메라·조명·재질을 렌더 점수로 조정한다."""

import argparse
import copy
import hashlib
import json
from pathlib import Path
import shutil
import sys
from time import perf_counter

REPO = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(REPO / "tools/reference_score"), str(REPO / "scripts")]

from quality_gate import DEFAULT_EXE, Session, entities, to_patch


FIELDS = {
    "camera_x": ("camera", "/Transform/position/0"),
    "camera_y": ("camera", "/Transform/position/1"),
    "camera_z": ("camera", "/Transform/position/2"),
    "fov_deg": ("camera", "/Camera/fov_deg"),
    "ortho_height_m": ("camera", "/Camera/ortho_height_m"),
    "light_lux": ("look", "/DirectionalLight/intensity_lux"),
    "light_pitch": ("look", "/Transform/rotation_euler_deg/0"),
    "light_yaw": ("look", "/Transform/rotation_euler_deg/1"),
    "base_r": ("material", 0),
    "base_g": ("material", 1),
    "base_b": ("material", 2),
    "roughness": ("material", "roughness"),
}

EXIT = {"goal": 0, "budget": 1, "error": 2, "patience": 3}


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def pointer(obj, path):
    for key in path.strip("/").split("/"):
        obj = obj[int(key)] if isinstance(obj, list) else obj[key]
    return obj


def material_value(doc, slot, value=None):
    if slot == "roughness":
        values = doc.setdefault("scalars", {})
        if value is None:
            return values.get(slot, 0.5)
    else:
        values = doc.setdefault("vectors", {}).setdefault("base_color", [1.0] * 4)
        if value is None:
            return values[slot]
    values[slot] = value


class Scene:
    def __init__(self, session, scene, work, specifications, axis_type):
        self.session = session
        self.work = work
        self.entities = entities(session)
        self.bindings, self.materials = {}, {}
        self.initial, self.active = {}, None
        self.axes = {"camera": [], "look": []}
        by_id = {entity["id"]: entity["components"] for entity in self.entities}
        targets = set()
        for item in specifications:
            name, entity, field = item["name"], item["entity"], item["field"]
            kind, slot = FIELDS[field]
            if name in self.bindings or (entity, slot) in targets:
                raise ValueError(f"중복 파라미터: {name}")
            targets.add((entity, slot))
            components = by_id[entity]
            if kind == "material":
                if entity not in self.materials:
                    uri = components["MeshRenderer"]["material"]
                    source = scene.parent / uri
                    if not uri or not source.is_file():
                        raise ValueError(f".yun.mat.json 재질 파일 필요: {entity}")
                    self.materials[entity] = (uri, read(source))
                initial = material_value(self.materials[entity][1], slot)
            else:
                initial = pointer(components, slot)
                if kind == "look" and "DirectionalLight" not in components:
                    raise ValueError(f"DirectionalLight 필요: {entity}")
                if kind == "camera" and "Camera" not in components:
                    raise ValueError(f"Camera 필요: {entity}")
            axis = axis_type(name, item["min"], item["max"], item["step"], item["resolution"])
            if not axis.low <= initial <= axis.high:
                raise ValueError(f"초기값이 범위를 벗어남: {name}")
            if kind == "material" and not 0 <= axis.low < axis.high <= 1:
                raise ValueError(f"재질 파라미터 범위는 0~1이어야 함: {name}")
            self.axes["camera" if kind == "camera" else "look"].append(axis)
            self.bindings[name] = (entity, kind, slot)
            self.initial[name] = float(initial)
        if not all(self.axes.values()):
            raise ValueError("카메라와 조명·재질 파라미터를 각각 하나 이상 지정하세요.")
        self.active = self.initial.copy()

    def ops(self, previous, values):
        ops, changed = [], set()
        for name, (entity, kind, slot) in self.bindings.items():
            if previous[name] == values[name]:
                continue
            if kind == "material":
                changed.add(entity)
            else:
                ops.append(dict(op="replace", entity=entity, path="/components" + slot, value=values[name]))
        for entity in sorted(changed):
            uri, original = self.materials[entity]
            overrides = {slot: values[name] for name, (owner, kind, slot) in self.bindings.items()
                         if owner == entity and kind == "material" and values[name] != self.initial[name]}
            if overrides:
                material = copy.deepcopy(original)
                for slot, value in overrides.items():
                    material_value(material, slot, value)
                encoded = json.dumps(material, ensure_ascii=False, sort_keys=True).encode("utf-8")
                name = hashlib.sha256(encoded).hexdigest() + ".yun.mat.json"
                output = self.work / name
                if not output.exists():
                    output.write_bytes(encoded)
                uri = output.as_posix()
            ops.append(dict(op="replace", entity=entity, path="/components/MeshRenderer/material", value=uri))
        return ops

    def apply(self, values):
        ops = self.ops(self.active, values)
        if ops:
            # An RPC may fail after the engine has applied the patch. Track the attempted state
            # so the caller can still restore the last accepted values.
            self.active = values.copy()
            try:
                document = self.session.call("scene.patch", {"patch": to_patch(ops, self.entities)})
            except RuntimeError:
                self.entities = entities(self.session)
                raise
            self.entities = document["entities"]


class Target:
    def __init__(self, spec, scorer, camera=False):
        path, regions = scorer.areas(spec)
        self.scorer = scorer
        self.image = scorer.picture(path)
        self.ref = scorer.load(path)
        self.areas = regions["areas"]
        self.camera = camera
        for row in self.measure(path)["parts"]:
            if row["score"] != 100:
                raise ValueError(f"레퍼런스 자가검증 실패: {path} / {row['name']}")

    def measure(self, shot):
        image = self.scorer.load(shot)
        if image.shape != self.ref.shape:
            raise ValueError(f"캡처와 레퍼런스의 해상도가 다릅니다: {shot}")
        rows = []
        for area in self.areas:
            raw, _ = self.scorer.M.measure(self.ref, image, area)
            points = raw["shape"] if self.camera else self.scorer.M.points(raw)
            rows.append(dict(name=area["name"], score=points or 0.0, shape_iou=raw["shape"],
                             color_delta_e_score=raw["color"],
                             lab_bias={key: raw[key] for key in ("light", "red", "yellow")},
                             edge_px={key: raw[key] for key in ("left", "right", "top", "bottom")}))
        values = [row["score"] for row in rows]
        return dict(score=sum(values) / len(values), minimum=min(values), parts=rows)


def optimize(args, output, scorer, axis_type, search):
    started = perf_counter()
    spec = args.config.resolve()
    config = read(spec)
    path = lambda key: (spec.parent / config[key]).resolve()
    camera, look = Target(path("camera_reference"), scorer, camera=True), Target(path("reference"), scorer)
    if camera.image.size != look.image.size:
        raise ValueError("카메라·조명 기준 이미지의 해상도가 달라서는 안 됩니다.")
    width, height = look.image.size
    if args.benchmark and (width, height) != (512, 288):
        raise ValueError("벤치마크에는 512×288 레퍼런스가 필요합니다.")
    camera_goal, look_goal = config.get("camera_goal", 98), config.get("look_goal", 99.5)
    if not (90 <= camera_goal <= 100 and 90 <= look_goal <= 100):
        raise ValueError("목표 점수는 90~100이어야 합니다.")
    log = output / "player.log"
    scene_path = path("scene")
    session = Session(args.exe, str(scene_path), str(log), width, height, hide_window=True)
    history = []
    times = dict(setup=perf_counter() - started, patch=0.0, capture=0.0, scoring=0.0, alignment=0.0)
    live = output / "live"
    work = output / "materials"
    work.mkdir()
    best = None
    try:
        scene = Scene(session, scene_path, work, config["parameters"], axis_type)
        best = scene.initial

        def apply(values):
            t = perf_counter()
            scene.apply(values)
            times["patch"] += perf_counter() - t

        def evaluate(values, phase):
            apply(values)
            t = perf_counter()
            session.call("render.capture_aov", dict(width=width, height=height, aovs=["clay", "lit"],
                                                    frames=config.get("frames", 1), output_dir=live.as_posix(),
                                                    camera_entity=config["camera"]))
            times["capture"] += perf_counter() - t
            t = perf_counter()
            result = {"camera": camera.measure(live / "clay.png"), "look": look.measure(live / "lit.png")}
            times["scoring"] += perf_counter() - t
            return result

        def record(result, values, accepted, phase):
            history.append(dict(evaluation=len(history) + 1, phase=phase, accepted=accepted,
                                scores={key: item["score"] for key, item in result.items()},
                                parameters=values.copy()))
            if accepted:
                for aov in ("clay", "lit"):
                    shutil.copyfile(live / f"{aov}.png", output / f"best-{aov}.png")

        alignment = None

        def camera_ready(result):
            nonlocal alignment
            if result["camera"]["minimum"] < camera_goal:
                return False
            t = perf_counter()
            alignment = scorer.A.find(camera.image, scorer.picture(live / "clay.png"))
            times["alignment"] += perf_counter() - t
            return not alignment["off"]

        observation = evaluate(best, "camera")
        initial = observation
        for aov in ("clay", "lit"):
            shutil.copyfile(live / f"{aov}.png", output / f"start-{aov}.png")
        record(observation, best, True, "initial")
        limit = args.benchmark or args.max_evaluations
        stages = {}
        for phase, reached in (("camera", camera_ready), ("look", lambda data: data["look"]["minimum"] >= look_goal)):
            best, observation, count, idle, reason = search(
                scene.axes[phase], best, observation, evaluate=evaluate, restore=apply,
                reached=reached, budget=limit - len(history), patience=args.patience, phase=phase,
                record=record, fill=bool(args.benchmark))
            stages[phase] = dict(evaluations=count, idle_sweeps=idle, reason=reason)
            if reason != "goal":
                break
        end_search = perf_counter()
        apply(best)
        if phase == "camera" and alignment is None:
            t = perf_counter()
            alignment = scorer.A.find(camera.image, scorer.picture(output / "best-clay.png"))
            times["alignment"] += perf_counter() - t
        patch = to_patch(scene.ops(scene.initial, best), scene.entities)
        guards = [dict(op="test", path=f"/entities/{i}/id", value=row["id"]) for i, row in enumerate(scene.entities)
                  if any(op["path"].startswith(f"/entities/{i}/") for op in patch)]
        profile = session.call("render.profile_frame", {"frames": 1})
    finally:
        session.close()

    text = log.read_text(encoding="utf-8", errors="replace")
    errors = max(int(profile["validation_errors"]), sum(
        1 for line in text.splitlines()
        if "[error]" in line and ("Vulkan Validation:" in line or "NVRHI Error:" in line)))
    unresolved = []
    for row in observation[phase]["parts"]:
        if row["score"] >= (camera_goal if phase == "camera" else look_goal):
            continue
        causes = []
        if row["shape_iou"] is not None and row["shape_iou"] < 98:
            causes.append("silhouette_or_occlusion")
        if row["color_delta_e_score"] is not None and row["color_delta_e_score"] < look_goal:
            causes.append("lighting_material_or_reflection")
        unresolved.append(dict(**row, cause_candidates=causes))
    times.update(search_wall=end_search - started, total_wall=perf_counter() - started)
    active_validation = profile["validation_layer_active"]
    if errors or not active_validation or (args.benchmark and len(history) != args.benchmark):
        reason = "error"
    return dict(status=reason, stop_phase=phase, stages=stages, camera_alignment=alignment, llm_calls=0,
                evaluations=len(history), timings_seconds=times, baseline=initial, best=observation,
                parameters=best, patch=guards + patch, unresolved_parts=unresolved, history=history,
                needs_structural_edit=reason == "patience" and phase == "look",
                next_action={"patience": "review_camera" if phase == "camera" else "review_structure"}.get(reason),
                vulkan=dict(validation_errors=errors, validation_layer_active=active_validation))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("--out", type=Path, required=True, help="새 실행 결과 디렉터리")
    parser.add_argument("--exe", default=DEFAULT_EXE)
    parser.add_argument("--patience", type=int, default=5, help="최고점 갱신 없는 전체 탐색 라운드 수")
    parser.add_argument("--max-evaluations", type=int, default=120)
    parser.add_argument("--benchmark", type=int, metavar="N", help="기준 캡처를 포함해 N회 탐색")
    args = parser.parse_args()
    if args.patience < 1 or args.max_evaluations < 2 or (args.benchmark is not None and args.benchmark < 2):
        parser.error("patience는 1 이상이고 평가 횟수는 2 이상이어야 합니다.")
    import score
    from refscore.optimize import Axis, search

    out = args.out.resolve()
    try:
        out.mkdir(parents=True)
    except OSError as exc:
        parser.exit(2, f"{exc}\n")
    try:
        report = optimize(args, out, score, Axis, search)
    except (KeyError, OSError, ValueError, RuntimeError, SystemExit) as exc:
        report = dict(status="error", error=str(exc))
    score.put(out / "optimization.json", json.dumps(report, ensure_ascii=False, indent=2))
    print(json.dumps({k: report[k] for k in ("status", "error", "evaluations", "timings_seconds") if k in report},
                     ensure_ascii=False))
    return EXIT[report["status"]]


if __name__ == "__main__":
    sys.exit(main())
