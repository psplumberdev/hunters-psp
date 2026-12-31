#!/usr/bin/env python3
"""Serial host A/B runs; never extrapolate these UBSan timings to PSP FPS."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import statistics
import subprocess

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("linked", type=Path)
    p.add_argument("unlinked", type=Path)
    p.add_argument("data", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--frames", type=int, default=180)
    p.add_argument("--pairs", type=int, default=3)
    args = p.parse_args()
    if args.frames < 1 or args.pairs < 1:
        p.error("frames and pairs must be positive")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    env = {k: v for k, v in os.environ.items() if not k.startswith("M5_")}
    rows = []
    signature = None
    for pair in range(args.pairs):
        order = ("unlinked", "linked") if pair % 2 == 0 else ("linked", "unlinked")
        for mode in order:
            work = output / f"{pair}-{mode}"
            (work / "build").mkdir(parents=True)
            (work / "data").symlink_to(args.data.resolve(), target_is_directory=True)
            with (work / "run.log").open("w") as log:
                subprocess.run([str(getattr(args, mode).resolve()), "--frames", str(args.frames)],
                               cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT,
                               check=True, timeout=600)
            text = (work / "run.log").read_text()
            assert "STOP=NONE CPU=ARM9" in text and "runtime error" not in text, work
            assert re.search(r"DISPLAY frames=(\d+)", text)[1] == str(args.frames), work
            match = re.search(r"BENCHMARK startup_us=(\d+) guest_instructions=(\d+)", text)
            assert match, work
            state = [line for line in text.splitlines() if line.startswith(
                ("ARM9 PC=", "ARM7 PC=", "DISPCAP ", "GUARDED_CODE "))]
            # Existing report() uses a 240-byte buffer: a long preceding GX
            # diagnostic can lose its newline. Do not require line-start here.
            state.append(re.search(r"DISPLAY frames=[^\n]*", text)[0])
            # Compare the final pixels as well as guest counters and register state.
            image = work / "build/m5-rom-screens.ppm"
            assert image.is_file(), work
            image_hash = hashlib.sha256(image.read_bytes()).hexdigest()
            current = (match[2], state, image_hash)
            if signature is None:
                signature = current
            assert current == signature, f"A/B guest-state or pixel mismatch in {work}"
            row = {"pair": pair, "mode": mode, "startup_us": int(match[1]),
                   "guest_instructions": int(match[2]), "image_sha256": image_hash}
            rows.append(row)
            print(json.dumps(row), flush=True)
    medians = {mode: statistics.median(r["startup_us"] for r in rows if r["mode"] == mode)
               for mode in ("linked", "unlinked")}
    result = {"frames": args.frames, "pairs": args.pairs, "runs": rows,
              "median_startup_us": medians,
              "linked_time_reduction_percent": 100 * (1 - medians["linked"] / medians["unlinked"]),
              "equivalence": "guest instructions, PCs, display/capture/guard diagnostics and final pixels match",
              "scope": "host UBSan startup workload only; not PSP FPS or gameplay speed"}
    (output / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps({k: v for k, v in result.items() if k != "runs"}), flush=True)

if __name__ == "__main__":
    main()
