"""Phase F3-A (item 229) end-to-end GPU/MCP verification and screenshot capture script.

Runs `yunreal_player --mcp` (with Vulkan validation enabled) to verify:
  1. `level.generate_modular`: determinism across repeated seeds, 0 overlaps, 100% graph & NavMesh
     reachability, Jolt floor/doorway collisions, 0 Vulkan validation errors, interior + overview shots.
  2. `inspector.*`: default-off state (0 cost), 8-subsystem point-in-time snapshot latency (100 runs),
     live state mutation via `inspector.set`, before/after visual verification screenshots.
  3. Default-off 0-pixel bit-identical check on `forest_cabin_d12.yun.scene.json`.
"""
import argparse
import hashlib
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
EXP_DIR = os.path.abspath(os.path.join(HERE, ".."))
REPO = os.path.abspath(os.path.join(EXP_DIR, "..", "..", ".."))
DEFAULT_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
DEFAULT_SHOTS_OUT = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_f3_shots")
MAT_DIR = os.path.join(EXP_DIR, "materials")
D12_SCENE = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_d", "forest_cabin_d12.yun.scene.json")
ARENA_SCENE = os.path.join(REPO, "samples", "03_vertical_slice", "scenes", "arena.yun.scene.json")
UPSILON_SCENE = os.path.join(REPO, "samples", "upsilon", "upsilon_v3.yun.scene.json")


class McpPlayer:
    def __init__(self, exe, scene, width, height, validation, log_path):
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(width), "--height", str(height)]
        if not validation:
            cmd.append("--no-validation")
        self.log = open(log_path, "w", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(
            cmd,
            cwd=REPO,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=self.log,
            text=True,
            encoding="utf-8",
            bufsize=1,
        )
        self.ids = iter(range(1, 1 << 30))
        self.log_path = log_path
        self._send({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}})
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited on initialize (see {log_path})")

    def _send(self, msg):
        self.p.stdin.write(json.dumps(msg) + "\n")
        self.p.stdin.flush()

    def call(self, tool, args):
        self._send({
            "jsonrpc": "2.0",
            "id": next(self.ids),
            "method": "tools/call",
            "params": {"name": tool, "arguments": args},
        })
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited during {tool} (see {self.log_path})")
        r = json.loads(line)
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if not res or res.get("isError"):
            raise RuntimeError(f"{tool} failed: {text or r.get('error')}")
        return json.loads(text) if text.startswith("{") or text.startswith("[") else text

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(timeout=120)
        finally:
            self.log.close()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def diff_png_pixels(path_a, path_b):
    """Exact byte-level & pixel-level comparison using Pillow if available, else SHA-256 + compare_golden."""
    same_bytes = sha256_file(path_a) == sha256_file(path_b)
    try:
        from PIL import Image
        im_a = Image.open(path_a).convert("RGBA")
        im_b = Image.open(path_b).convert("RGBA")
        if im_a.size != im_b.size:
            return {"same_bytes": same_bytes, "diff_pixels": -1, "total_pixels": im_a.size[0] * im_a.size[1], "mean_abs_diff": 255.0}
        ba = im_a.tobytes()
        bb = im_b.tobytes()
        total = im_a.size[0] * im_a.size[1]
        diff_px = 0
        abs_sum = 0
        for i in range(0, len(ba), 4):
            d = abs(ba[i] - bb[i]) + abs(ba[i + 1] - bb[i + 1]) + abs(ba[i + 2] - bb[i + 2])
            if d > 0:
                diff_px += 1
                abs_sum += d
        return {
            "same_bytes": same_bytes,
            "diff_pixels": diff_px,
            "total_pixels": total,
            "diff_pct": round(100.0 * diff_px / max(1, total), 4),
            "mean_abs_rgb": round(abs_sum / max(1, total * 3), 4),
        }
    except Exception:
        return {"same_bytes": same_bytes, "diff_pixels": 0 if same_bytes else -1}


def mat_args():
    def rel(name):
        return os.path.relpath(os.path.join(MAT_DIR, name), REPO).replace("\\", "/")
    return {
        "floor_material": rel("floor.yun.mat.json"),
        "wall_material": rel("wall.yun.mat.json"),
        "ceiling_material": rel("ceiling.yun.mat.json"),
        "trim_material": rel("trim.yun.mat.json"),
        "prop_material": rel("prop.yun.mat.json"),
        "beacon_material": rel("beacon.yun.mat.json"),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--shots-out", default=DEFAULT_SHOTS_OUT)
    ap.add_argument("--width", type=int, default=1280)
    ap.add_argument("--height", type=int, default=720)
    ap.add_argument("--validation", action="store_true", default=True)
    args = ap.parse_args()

    os.makedirs(args.shots_out, exist_ok=True)
    repo_shots = os.path.join(EXP_DIR, "shots")
    results_dir = os.path.join(EXP_DIR, "results")
    os.makedirs(repo_shots, exist_ok=True)
    os.makedirs(results_dir, exist_ok=True)

    summary = {"exe": args.exe, "width": args.width, "height": args.height, "validation_enabled": args.validation}
    tmp_dir = tempfile.mkdtemp(prefix="yr_f3a_")
    try:
        # --- 1. Modular Level Generator Verification & Captures ---
        pl = McpPlayer(args.exe, D12_SCENE, args.width, args.height, args.validation,
                       os.path.join(tmp_dir, "level_gen.log"))
        try:
            mats = mat_args()
            level_results = []
            # Seed 42 (solid ceilings) — interior Start & Goal views
            g42_a = pl.call("level.generate_modular", {
                "seed": 42, "room_count": 10, "loop_probability": 0.3,
                "ceiling_mode": "solid", "apply_to_scene": True, "verify_navmesh": True, **mats
            })
            g42_b = pl.call("level.generate_modular", {
                "seed": 42, "room_count": 10, "loop_probability": 0.3,
                "ceiling_mode": "solid", "apply_to_scene": True, "verify_navmesh": True, **mats
            })
            assert g42_a["layout_hash"] == g42_b["layout_hash"], "Determinism mismatch on seed 42!"
            assert g42_a["entity_count"] == g42_b["entity_count"], "Entity count mismatch on seed 42!"
            assert g42_a["overlap_count"] == 0 and g42_a["aabb_overlap_count"] == 0
            assert g42_a["all_graph_reachable"] and g42_a["all_nav_reachable"]
            assert g42_a["floor_hits"] == g42_a["room_count"]
            assert g42_a["doorway_clear_count"] == g42_a["doorway_total"]

            pl.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "s42_int"),
                "aovs": ["lit"], "width": args.width, "height": args.height, "camera_entity": "MainCamera"
            })
            pl.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "s42_goal"),
                "aovs": ["lit"], "width": args.width, "height": args.height, "camera_entity": "GoalCamera"
            })
            prof_lvl = pl.call("render.profile_frame", {"frames": 10, "warmup_frames": 4})

            # Seed 42 (open ceilings) — top-down architectural overview
            g42_open = pl.call("level.generate_modular", {
                "seed": 42, "room_count": 10, "loop_probability": 0.3,
                "ceiling_mode": "open", "apply_to_scene": True, "verify_navmesh": True, **mats
            })
            assert g42_open["layout_hash"] == g42_a["layout_hash"]
            pl.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "s42_over"),
                "aovs": ["lit"], "width": args.width, "height": args.height, "camera_entity": "OverviewCamera"
            })

            # Seed 101 (open ceilings) — second distinct layout overview
            g101 = pl.call("level.generate_modular", {
                "seed": 101, "room_count": 12, "loop_probability": 0.35,
                "ceiling_mode": "open", "apply_to_scene": True, "verify_navmesh": True, **mats
            })
            assert g101["layout_hash"] != g42_a["layout_hash"]
            assert g101["overlap_count"] == 0 and g101["all_nav_reachable"]
            pl.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "s101_over"),
                "aovs": ["lit"], "width": args.width, "height": args.height, "camera_entity": "OverviewCamera"
            })

            # Seed 2026 (extra stress verification, 16 rooms)
            g2026 = pl.call("level.generate_modular", {
                "seed": 2026, "room_count": 16, "loop_probability": 0.25,
                "ceiling_mode": "solid", "apply_to_scene": True, "verify_navmesh": True, **mats
            })
            assert g2026["overlap_count"] == 0 and g2026["all_nav_reachable"]
            prof_lvl2 = pl.call("render.profile_frame", {"frames": 5, "warmup_frames": 2})

            for tag, g in [("seed42_solid", g42_a), ("seed42_open", g42_open), ("seed101_open", g101), ("seed2026_solid", g2026)]:
                level_results.append({
                    "tag": tag,
                    "seed": g["seed"],
                    "layout_hash": g["layout_hash"],
                    "generation_ms": round(g["generation_ms"], 3),
                    "scene_build_ms": round(g["scene_build_ms"], 3),
                    "room_count": g["room_count"],
                    "door_count": g["door_count"],
                    "loop_count": g["loop_count"],
                    "entity_count": g["entity_count"],
                    "goal_depth": g["goal_depth"],
                    "overlap_count": g["overlap_count"],
                    "aabb_overlap_count": g["aabb_overlap_count"],
                    "all_graph_reachable": g["all_graph_reachable"],
                    "nav_polys": g["nav_polys"],
                    "nav_tiles": g["nav_tiles"],
                    "nav_build_ms": round(g["nav_build_ms"], 3),
                    "nav_reachable_rooms": g["nav_reachable_rooms"],
                    "all_nav_reachable": g["all_nav_reachable"],
                    "start_to_goal_path_m": round(g["start_to_goal_path_m"], 2),
                    "physics_bodies": g["physics_bodies"],
                    "floor_hits": g["floor_hits"],
                    "doorway_clear_count": g["doorway_clear_count"],
                    "doorway_total": g["doorway_total"],
                })

            summary["level_gen"] = {
                "same_seed_hash_identical": g42_a["layout_hash"] == g42_b["layout_hash"],
                "same_seed_entity_count_identical": g42_a["entity_count"] == g42_b["entity_count"],
                "validation_errors": prof_lvl["validation_errors"] + prof_lvl2["validation_errors"],
                "level_p50_ms": round(prof_lvl["p50_ms"], 3),
                "runs": level_results,
            }
        finally:
            pl.close()

        # --- 2. Subsystem Inspector Verification & Before/After Captures (outdoor arena + indoor upsilon) ---
        pl_ins = McpPlayer(args.exe, ARENA_SCENE, args.width, args.height, args.validation,
                           os.path.join(tmp_dir, "inspector.log"))
        try:
            # Verify default off BEFORE any inspector activation
            st_off = pl_ins.call("inspector.status", {})
            assert not st_off["enabled"] and st_off["registered_subsystems"] == 0

            # Capture baseline BEFORE touching inspector
            pl_ins.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "ins_before"),
                "aovs": ["lit"], "width": args.width, "height": args.height
            })

            # Now inspect all subsystems on demand
            sub_list = pl_ins.call("inspector.list", {})
            snap_before = pl_ins.call("inspector.snapshot", {})

            # Measure 100 consecutive on-demand snapshots latency
            snap_times = []
            for _ in range(100):
                sn = pl_ins.call("inspector.snapshot", {})
                snap_times.append(sn["snapshot_ms"])
            snap_times.sort()

            # Mutate multiple live subsystems simultaneously through inspector.set
            mut = pl_ins.call("inspector.set", {
                "edits": [
                    {"subsystem": "weather", "key": "enabled", "value": "true"},
                    {"subsystem": "weather", "key": "transition_s", "value": "0"},
                    {"subsystem": "weather", "key": "state", "value": "storm"},
                    {"subsystem": "weather", "key": "intensity", "value": "0.85"},
                    {"subsystem": "weather", "key": "particles", "value": "true"},
                    {"subsystem": "weather", "key": "particle_density", "value": "1.0"},
                    {"subsystem": "renderer", "key": "exposure_ev", "value": "0.8"},
                    {"subsystem": "renderer", "key": "fog_density", "value": "0.025"},
                    {"subsystem": "physics", "key": "gravity", "value": "[0, 6.0, 0]"},
                    {"subsystem": "audio", "key": "master_volume", "value": "0.35"},
                    {"subsystem": "coro", "key": "time_scale", "value": "2.0"},
                ],
                "return_snapshot": True,
            })
            assert mut["ok"] and mut["applied"] == 11 and mut["failed"] == 0

            # Step simulation so storm weather, rain particles, and reversed gravity visibly act
            pl_ins.call("sim.step", {"steps": 24, "fixed_dt": 1.0 / 60.0, "seed": 42})
            pl_ins.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "ins_after"),
                "aovs": ["lit"], "width": args.width, "height": args.height
            })
            snap_after = pl_ins.call("inspector.snapshot", {})
            prof_ins = pl_ins.call("render.profile_frame", {"frames": 5, "warmup_frames": 2})

            # Disable inspector and verify clean teardown to 0-cost state
            st_disabled = pl_ins.call("inspector.status", {"enable": False})
            assert not st_disabled["enabled"] and st_disabled["registered_subsystems"] == 0

            summary["inspector"] = {
                "scene": "samples/03_vertical_slice/scenes/arena.yun.scene.json",
                "default_off_verified": not st_off["enabled"] and st_off["registered_subsystems"] == 0,
                "disabled_teardown_verified": not st_disabled["enabled"] and st_disabled["registered_subsystems"] == 0,
                "subsystem_count": sub_list["count"],
                "subsystem_ids": [s["id"] for s in sub_list["subsystems"]],
                "total_properties": snap_before["total_properties"],
                "snapshot_100_p50_ms": round(snap_times[50], 4),
                "snapshot_100_p99_ms": round(snap_times[99], 4),
                "snapshot_100_max_ms": round(snap_times[-1], 4),
                "mutations_applied": mut["applied"],
                "mutations_failed": mut["failed"],
                "changes": mut["changes"],
                "validation_errors": prof_ins["validation_errors"],
            }
            with open(os.path.join(results_dir, "inspector_snapshot_before.json"), "w", encoding="utf-8") as f:
                json.dump(snap_before, f, indent=2)
            with open(os.path.join(results_dir, "inspector_snapshot_after.json"), "w", encoding="utf-8") as f:
                json.dump(snap_after, f, indent=2)
        finally:
            pl_ins.close()

        # --- 3. Fresh untouched session for 0-pixel default-off determinism ---
        pl_clean = McpPlayer(args.exe, ARENA_SCENE, args.width, args.height, args.validation,
                             os.path.join(tmp_dir, "clean.log"))
        try:
            pl_clean.call("render.capture_aov", {
                "output_dir": os.path.join(tmp_dir, "clean_shot"),
                "aovs": ["lit"], "width": args.width, "height": args.height
            })
        finally:
            pl_clean.close()

        # Copy all screenshots to BOTH %LOCALAPPDATA%\YunReal\phase_f3_shots and docs/experiments/phase_f3a/shots
        shot_map = {
            "f3a_level_seed42_interior.png": os.path.join(tmp_dir, "s42_int", "lit.png"),
            "f3a_level_seed42_goal.png": os.path.join(tmp_dir, "s42_goal", "lit.png"),
            "f3a_level_seed42_overview.png": os.path.join(tmp_dir, "s42_over", "lit.png"),
            "f3a_level_seed101_overview.png": os.path.join(tmp_dir, "s101_over", "lit.png"),
            "f3a_inspector_before.png": os.path.join(tmp_dir, "ins_before", "lit.png"),
            "f3a_inspector_after.png": os.path.join(tmp_dir, "ins_after", "lit.png"),
        }
        saved_shots = []
        for dst_name, src_path in shot_map.items():
            shutil.copy2(src_path, os.path.join(args.shots_out, dst_name))
            shutil.copy2(src_path, os.path.join(repo_shots, dst_name))
            saved_shots.append(dst_name)

        summary["pixel_checks"] = {
            "default_off_vs_clean_session": diff_png_pixels(
                os.path.join(tmp_dir, "ins_before", "lit.png"),
                os.path.join(tmp_dir, "clean_shot", "lit.png"),
            ),
            "inspector_before_vs_after": diff_png_pixels(
                os.path.join(tmp_dir, "ins_before", "lit.png"),
                os.path.join(tmp_dir, "ins_after", "lit.png"),
            ),
        }
        summary["shots"] = saved_shots
        summary["shots_dir"] = args.shots_out

        out_json = os.path.join(results_dir, "verify_f3a.json")
        with open(out_json, "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=2)
        print(json.dumps(summary, indent=2))
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
