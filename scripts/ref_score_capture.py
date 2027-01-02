#!/usr/bin/env python3
"""YunReal 헤드리스 캡처와 레퍼런스를 비교하고 gate.json을 쓴다."""

import argparse
import contextlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(REPO / "tools/reference_score"), str(REPO / "scripts")]

from quality_gate import DEFAULT_EXE, project_root, vk_env


IDENTITY = dict(scale=1.0, x=0.0, y=0.0, gain=0.0, off=False)


@contextlib.contextmanager
def gate_lock(out):
    out.mkdir(parents=True, exist_ok=True)
    lock = out / ".running"
    with lock.open("x", encoding="utf-8"):
        pass
    try:
        yield
    finally:
        lock.unlink()


def capture(args, reference_size, report):
    run = Path(tempfile.mkdtemp(prefix="capture-", dir=args.out))
    w, h = reference_size
    scale = min(1, args.long_edge / max(w, h))
    cmd = [str(args.exe.resolve()), "--headless", "--scene", str(args.scene.resolve()),
           "--frames", str(args.frames), "--aov", args.aov, "--out", str(run),
           "--width", str(max(1, round(w * scale))), "--height", str(max(1, round(h * scale)))]
    project = project_root(str(args.scene.parent))
    if project:
        cmd += ["--project", project]
    proc = subprocess.run(cmd, cwd=REPO, env=vk_env(), capture_output=True, text=True,
                          encoding="utf-8", errors="replace",
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    log = run / "player.log"
    log.write_text(proc.stdout + "\n" + proc.stderr, encoding="utf-8")
    report["player_log"] = str(log)
    for line in reversed(proc.stdout.splitlines()):
        if line.startswith("{"):
            data = json.loads(line)
            if "validation_layer_active" in data:
                report["vulkan"] = {k: data[k] for k in (
                    "validation_errors", "validation_layer_active", "adapter",
                    "render_width", "render_height")}
                break
    if proc.returncode or not report.get("vulkan", {}).get("validation_layer_active"):
        raise RuntimeError("헤드리스 캡처 또는 Vulkan 검증 레이어 초기화 실패. player.log를 확인하세요.")
    return run / f"{args.aov}.png"


def summarize(rows, score):
    # 명시한 부위와 배경을 포함한 자동 부위의 원본 측정값을 모두 남긴다.
    return [dict(name=r["name"], plain=r.get("plain", False),
                 shape_iou_score=r["shape"], color_delta_e_score=r["color"],
                 edge_error_px={key: r[key] for key in ("left", "right", "top", "bottom")},
                 score=score.M.points(r), goal=max(90, r["goal"])) for r in rows]


def measure(args, report, score):
    spec = args.reference.resolve()
    ref = score.areas(spec)[0] if spec.suffix.lower() == ".json" else spec
    ref_image = score.picture(ref)
    if not args.self_check:
        shot = args.image.resolve() if args.image else capture(args, ref_image.size, report)
        report["capture"] = str(shot)
        now = score.picture(shot)
        if abs(now.width / now.height / (ref_image.width / ref_image.height) - 1) > .01:
            report.update(status="camera", warning="레퍼런스와 캡처의 화면비를 먼저 맞추세요.",
                          camera=dict(off=True, reference_size=ref_image.size, capture_size=now.size))
            return
        camera = score.A.find(ref_image, now)
        report["camera"] = camera
        if camera["off"]:
            report.update(status="camera", warning="부위를 수정하기 전에 카메라 위치와 배율을 맞추세요.")
            return

    ref_key = (str(ref), str(ref))
    calibration, *_ = score.run([(spec, ref)], seen={ref_key: IDENTITY})
    values = [score.M.points(row) for row in calibration]
    report["self_check_score"] = min((value for value in values if value is not None), default=None)
    if not values or any(value != 100 for value in values):
        raise ValueError("레퍼런스 자가검증 실패. 영역과 색 표본을 확인하세요.")
    if args.self_check:
        report.update(status="pass", score=100, parts=summarize(calibration, score))
        return

    shelf = args.out / "score"
    flags = [str(spec), str(shot), "--out", str(shelf), "--note", args.note,
             "--patience", str(args.patience)]
    for file in args.file:
        flags += ["--file", str(file)]
    if args.depth:
        flags.append("--depth")
    score.main(flags, seen={(str(ref), str(shot)): camera}, keep_identical=True,
               check_goal=False, verbose=False)
    result = json.loads((shelf / "scores.json").read_text(encoding="utf-8"))
    rows, judge = result["rows"], result["judge"]
    parts = summarize(rows, score)
    scored = [part for part in parts if not part["plain"]] or parts
    passed = all(part["score"] is not None and part["score"] >= part["goal"] for part in scored)
    total = score.W.mean(rows) if rows[0]["whole"] else min((part["score"] or 0) for part in parts)
    rejected = judge["state"] == "不合格"
    report.update(status="pass" if passed and not rejected else "fail", score=round(total, 2),
                  parts=parts, judge=judge, visual_review_required=True,
                  needs_human=bool(judge["stop"] and (not passed or rejected)))
    if rejected:
        best = score.K.read(shelf, judge["box"])
        saved = {item["path"] for item in best["files"]}
        files = [str(f.resolve()) for f in args.file]
        if files and set(files) == saved:
            rollback = [sys.executable, "-B", str(Path(__file__).resolve()), "--back",
                        "--out", str(args.out), "--box", judge["box"]]
            for file in files:
                rollback += ["--file", file]
            report["rollback_argv"] = rollback
            if not args.manual_back:
                _, restored, backup = score.K.back(shelf, files, judge["box"])
                report["rollback"] = dict(restored=restored, rejected_backup=str(backup))
        else:
            report["rollback_warning"] = "최고점 기록의 전체 파일을 같은 경로로 --file에 지정하세요."


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--scene", type=Path, help="YunReal 장면과 주 카메라")
    source.add_argument("--image", type=Path, help="기존 캡처")
    source.add_argument("--self-check", action="store_true")
    source.add_argument("--back", action="store_true")
    parser.add_argument("--reference", type=Path, help="레퍼런스 이미지 또는 부위 JSON")
    parser.add_argument("--out", type=Path, default=REPO / "qa/gates/reference-score")
    parser.add_argument("--exe", type=Path, default=Path(DEFAULT_EXE))
    parser.add_argument("--aov", choices=("lit", "clay", "albedo", "normal"), default="lit")
    parser.add_argument("--frames", type=int, default=10)
    parser.add_argument("--long-edge", type=int, default=512)
    parser.add_argument("--patience", type=int, default=5)
    parser.add_argument("--file", type=Path, action="append", default=[], help="자동 롤백할 원본 파일")
    parser.add_argument("--manual-back", action="store_true", help="자동 복원 대신 --back 인자만 기록")
    parser.add_argument("--box", help="복원할 최고점 기록 ID")
    parser.add_argument("--note", default="")
    parser.add_argument("--depth", action="store_true")
    args = parser.parse_args()
    if args.back and not args.file:
        parser.error("--back에는 --file이 필요합니다.")
    if not args.back and not args.reference:
        parser.error("--reference가 필요합니다.")
    if min(args.patience, args.frames, args.long_edge) < 1:
        parser.error("--patience, --frames, --long-edge는 양수여야 합니다.")
    args.out = args.out.resolve()
    try:
        import score
    except ImportError as exc:
        parser.exit(2, f"채점 의존성 설치: python -m pip install -r tools/reference_score/requirements.txt ({exc})\n")

    report = dict(status="error")
    try:
        with gate_lock(args.out):
            if args.back:
                _, restored, backup = score.K.back(args.out / "score", args.file, args.box)
                print(json.dumps(dict(restored=restored, rejected_backup=str(backup)), ensure_ascii=False))
                return 0
            try:
                measure(args, report, score)
            except (SystemExit, OSError, ValueError, RuntimeError) as exc:
                report.update(status="error", error=str(exc))
            score.put(args.out / "gate.json", json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    except (SystemExit, OSError, ValueError) as exc:
        parser.exit(2, f"{exc}\n")
    print(json.dumps(report, ensure_ascii=False))
    return {"pass": 0, "fail": 1, "camera": 1, "error": 2}[report["status"]]


if __name__ == "__main__":
    sys.exit(main())
