#!/usr/bin/env python3
"""Relink a runtime against an existing frontier's bank set without admission.

This is deliberately distinct from frontier_loop.py: it never regenerates,
prunes, or recompiles guest code, and never changes the source frontier.
The cached objects must already match that frontier (as built by its loop).
"""
import argparse
import os
import json
from pathlib import Path
import re
import shutil
import subprocess

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frontier", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--no-direct-link", action="store_true")
    parser.add_argument("--interp", action="store_true",
                        help="link the reference interpreter fallback (m5-probe/interp_glue.cpp)")
    parser.add_argument("--lean", type=Path,
                        help="directory of host-compiled lean bank objects (tools/lean_banks.py copies) to use instead of build/m5-link")
    parser.add_argument("--m5x", type=Path,
                        help="m5x extra bank directory (tools/build_m5x_bank.py output, bodies leaned)")
    parser.add_argument("--psp-set", type=Path,
                        help="directory of host-compiled ov0_p*/itcm_p* objects (the PSP build's overlay-0/ITCM set) linked instead of the frontier's extra objects")
    parser.add_argument("--stage", type=Path,
                        help="take the .inc code-set files from this directory instead of FRONTIER/stage-loop")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    frontier, output = args.frontier.resolve(), args.output.resolve()
    if output.exists():
        parser.error("use a new output directory to preserve earlier builds")
    source = args.stage.resolve() if args.stage else frontier / "stage-loop"
    def symbols(path):
        return set(re.findall(r"M5_BANK\([^\n]*,\s*(\w+)\)", path.read_text()))
    cached = set(subprocess.check_output(
        ["nm", "--defined-only", str(root / "build/m5-link/overlay0.o")], text=True).split())
    changed = set((frontier / "overlay0-weak.txt").read_text().split())
    chosen = symbols(source / "overlay0_banks.inc")
    extra = sorted((chosen - cached) | (chosen & changed) | symbols(source / "itcm_banks.inc"))
    names = "arm9 arm9_04 arm9_05 arm9_06 arm9_07 arm9_08 arm9_09 arm9_10 arm9_11 arm9_12 arm9_15 arm7 arm7_03 arm7_01 arm7_wram_alias arm7_mainram_alias_00 arm7_mainram_alias_01".split()
    bank_dir = args.lean.resolve() if args.lean else root / "build/m5-link"
    objects = [bank_dir / f"{n}.o" for n in names]
    objects += [frontier / "host-full/division.o"]
    if args.psp_set:
        objects += sorted(args.psp_set.resolve().glob("ov0_p*.o")) + sorted(args.psp_set.resolve().glob("itcm_p*.o"))
        extra = []
    else:
        objects += [frontier / "overlay0-weak.o"]
        objects += [frontier / f"extra-objs/{n}.o" for n in extra]
    for obj in objects:
        if not obj.is_file():
            parser.error(f"missing cached object: {obj}")
    stage = output / "stage"
    stage.mkdir(parents=True)
    for path in source.glob("*.inc"):
        shutil.copy2(path, stage / path.name)
    for path in (root / "m5-probe").glob("*.h"):
        shutil.copy2(path, stage / path.name)
    shutil.copy2(root / "m5-probe/main.c", stage / "main.c")
    flags = ["-std=gnu99", "-O1", "-g0", "-ffunction-sections", "-fdata-sections",
             "-fsanitize=undefined", "-fno-sanitize-recover=all",
             f"-I{root}/vendor/ndsrecomp/recompiler/armv4t",
             f"-I{root}/vendor/ndsrecomp/external/arm-recomp-core/common"]
    defines = ["-DPROBE_HOST_TEST", "-DM5_PERF"] + os.environ.get("M5_HOST_MAIN_DEFINES", "").split()
    if args.no_direct_link:
        defines.append("-DM5_DISABLE_DIRECT_LINK")
    else:
        defines.append("-DM5_ENABLE_DIRECT_LINK")
    if args.lean:
        defines.append("-DM5_LEAN_BANKS_BUILT=1")
        flags.append(f"-I{root}/m5-probe")
    if args.m5x:
        mx = args.m5x.resolve()
        for name in ("m5x_banks.inc", "m5x_bytes.inc", "m5x_offsets.inc"):
            shutil.copy2(mx / name, stage / name)
        defines.append("-DM5_M5X")
        mobj = mx / "m5x_bodies.host.o"  # reused while newer than the bodies and prelude
        if not mobj.is_file() or mobj.stat().st_mtime < max((mx / "m5x_bodies.c").stat().st_mtime,
                                                           (root / "m5-probe/lean_prelude.h").stat().st_mtime):
          subprocess.run(["gcc", "-std=gnu99", "-O1", "-g0", "-ffunction-sections", "-fdata-sections",
                        "-DM5_PERF", "-DNDS_BUSF_PAGE_GEN_ONLY", "-DNDS_STATIC_CPU=0",
                        f"-I{root}/vendor/ndsrecomp/recompiler/armv4t",
                        f"-I{root}/vendor/ndsrecomp/external/arm-recomp-core/common", f"-I{mx}",
                        f"-I{root}/m5-probe",
                        "-c", str(mx / "m5x_bodies.c"), "-o", str(mobj)], check=True)
        objects.append(mobj)
    if args.interp:
        defines.append("-DM5_INTERP")
        common = root / "vendor/ndsrecomp/external/arm-recomp-core/common"
        cxx = ["g++", "-std=gnu++17", "-O2", "-g0", "-fno-exceptions", "-fno-rtti", f"-I{common}"]
        for src in [root / "m5-probe/interp_glue.cpp", common / "interpreter.cpp",
                    common / "arm_decode.cpp", common / "thumb_decode.cpp", common / "arm_ir.cpp"]:
            obj = output / (src.stem + ".o")
            subprocess.run([*cxx, "-c", str(src), "-o", str(obj)], check=True)
            objects.append(obj)
    subprocess.run(["gcc", *flags, *defines, "-c", str(stage / "main.c"),
                    "-o", str(output / "main.o")], check=True)
    command = ["gcc", *flags, "-Wl,--gc-sections,--no-keep-memory,--reduce-memory-overheads",
               str(output / "main.o"), *map(str, objects), "-o", str(output / "main")] + (["-lstdc++"] if args.interp else []) + ["-lm"]
    (output / "build-manifest.json").write_text(json.dumps({
        "frontier": str(frontier), "main_defines": defines, "cached_objects": list(map(str, objects)),
        "note": "guest objects reused unchanged; their compilation flags are not changed by main_defines",
    }, indent=2) + "\n")
    subprocess.run(command, check=True)
    print(f"BUILD PASS extra_objects={len(extra)} direct_link={not args.no_direct_link}", flush=True)

if __name__ == "__main__":
    main()
