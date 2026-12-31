#!/usr/bin/env python3
"""Automated deterministic/checkpoint validation for the pinned melonDS capture."""
import argparse
import hashlib
import json
import shutil
import struct
import subprocess
from pathlib import Path


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def check_png(path: Path) -> None:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError(f"not a PNG: {path}")
    if len(data) < 24 or data[12:16] != b"IHDR":
        raise RuntimeError(f"PNG has no IHDR: {path}")
    width, height = struct.unpack(">II", data[16:24])
    if (width, height) != (256, 192):
        raise RuntimeError(f"unexpected dimensions in {path}: {width}x{height}")


def run_capture(exe: Path, rom: Path, out: Path, frames: int, checkpoints: str) -> str:
    out.mkdir(parents=True, exist_ok=True)
    cmd = [str(exe), str(rom), str(out), str(frames), checkpoints]
    result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, check=False)
    (out / "capture.log").write_text(result.stdout)
    if result.returncode:
        raise RuntimeError(f"capture failed ({result.returncode}); see {out / 'capture.log'}")
    return result.stdout


def inspect_run(out: Path, checkpoints: list[int]) -> dict:
    manifest = out / "manifest.csv"
    lines = manifest.read_text().splitlines()
    expected_header = ("frame,front,arm9_cpsr,arm9_pc,arm9_halted,arm7_cpsr,arm7_pc,"
                       "arm7_halted,ime9,ie9,if9,ime7,ie7,if7,romcnt,spicnt,"
                       "ipcsync9,ipcsync7,ipcfifo9,ipcfifo7,top_png,bottom_png")
    if not lines or lines[0] != expected_header:
        raise RuntimeError(f"bad checkpoint manifest: {manifest}")
    records = {}
    for line in lines[1:]:
        (frame, front, arm9_cpsr, arm9_pc, arm9_halted, arm7_cpsr, arm7_pc,
         arm7_halted, ime9, ie9, if9, ime7, ie7, if7, romcnt, spicnt,
         ipcsync9, ipcsync7, ipcfifo9, ipcfifo7, top_name, bottom_name) = line.split(",")
        frame_i = int(frame)
        top = out / top_name
        bottom = out / bottom_name
        for image in (top, bottom):
            check_png(image)
        records[frame_i] = {
            "front": int(front),
            "arm9_cpsr": arm9_cpsr,
            "arm9_pc": arm9_pc,
            "arm9_halted": int(arm9_halted),
            "arm7_cpsr": arm7_cpsr,
            "arm7_pc": arm7_pc,
            "arm7_halted": int(arm7_halted),
            "ime9": ime9, "ie9": ie9, "if9": if9,
            "ime7": ime7, "ie7": ie7, "if7": if7,
            "romcnt": romcnt,
            "spicnt": spicnt,
            "ipcsync9": ipcsync9, "ipcsync7": ipcsync7,
            "ipcfifo9": ipcfifo9, "ipcfifo7": ipcfifo7,
            "top": sha256(top),
            "bottom": sha256(bottom),
            "top_file": top.name,
            "bottom_file": bottom.name,
        }
    if sorted(records) != checkpoints:
        raise RuntimeError(f"checkpoint mismatch: expected {checkpoints}, got {sorted(records)}")
    return records


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", type=Path, default=Path("m5-probe/data/game.nds"))
    ap.add_argument("--frames", type=int, default=1800)
    ap.add_argument("--checkpoints", default="120,600,900,1800")
    ap.add_argument("--build-dir", type=Path, default=Path("build/m5-oracle"))
    ap.add_argument("--out", type=Path, default=Path("build/melon-validation"))
    args = ap.parse_args()
    root = Path(__file__).resolve().parents[1]
    rom = (root / args.rom).resolve() if not args.rom.is_absolute() else args.rom
    out = (root / args.out).resolve() if not args.out.is_absolute() else args.out
    build_dir = (root / args.build_dir).resolve() if not args.build_dir.is_absolute() else args.build_dir
    checkpoints = sorted({int(x) for x in args.checkpoints.split(",") if x})
    if not checkpoints or checkpoints[-1] > args.frames:
        raise SystemExit("checkpoints must be nonempty and <= --frames")

    cmake = root / ".venv/bin/cmake"
    subprocess.run([str(cmake), "-S", str(root / "tools/m5_oracle"), "-B", str(build_dir),
                    "-DCMAKE_BUILD_TYPE=Release"], check=True)
    subprocess.run([str(cmake), "--build", str(build_dir), "--target", "m5_image_capture", "-j2"],
                   check=True)
    exe = build_dir / "m5_image_capture"
    if out.exists():
        shutil.rmtree(out)
    run_a, run_b = out / "run-a", out / "run-b"
    run_capture(exe, rom, run_a, args.frames, ",".join(map(str, checkpoints)))
    run_capture(exe, rom, run_b, args.frames, ",".join(map(str, checkpoints)))
    a = inspect_run(run_a, checkpoints)
    b = inspect_run(run_b, checkpoints)
    deterministic = a == b
    if not deterministic:
        raise RuntimeError("independent melonDS runs differ")
    top_unique = len({a[f]["top"] for f in checkpoints})
    bottom_unique = len({a[f]["bottom"] for f in checkpoints})
    screen_differences = sum(a[f]["top"] != a[f]["bottom"] for f in checkpoints)
    if top_unique < 2 or screen_differences < 1:
        raise RuntimeError("different-frame/screen test did not observe a difference")
    report = {
        "status": "PASS",
        "rom_sha256": sha256(rom),
        "frames": args.frames,
        "checkpoints": checkpoints,
        "deterministic_two_run": deterministic,
        "unique_top_frames": top_unique,
        "unique_bottom_frames": bottom_unique,
        "screen_difference_checkpoints": screen_differences,
        "runs": {"a": a, "b": b},
    }
    report_path = out / "melonds-capture-validation.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"MELONDS_VALIDATION PASS checkpoints={len(checkpoints)} top_variants={top_unique} "
          f"screen_differences={screen_differences} report={report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
