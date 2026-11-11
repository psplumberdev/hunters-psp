#!/usr/bin/env python3
"""Inventory generated source banks, NOT linked/runtime coverage."""
import json
from pathlib import Path
import re


def main():
    root = Path(__file__).resolve().parents[1]
    repo = root / "vendor/MetroidPrimeHuntersRecomp"
    cmake = "\n".join(line.split("#", 1)[0] for line in
                       (repo / "CMakeLists.txt").read_text().splitlines())
    expected = set(re.findall(r"--bank\s+([A-Za-z0-9_]+)", cmake))
    for group in ("MPH_OVERLAY_BANKS", "MPH_RUNTIME_BANKS", "MPH_ARM7_ALIAS_BANKS"):
        match = re.search(r"set\(" + group + r"\s+(.*?)\)", cmake, re.S)
        if not match:
            raise SystemExit(f"Inventory parser failed: missing {group}")
        entries = re.findall(r'"([^"\n]+)"', match.group(1))
        if not entries:
            raise SystemExit(f"Inventory parser failed: empty {group}")
        expected.update(entry.split(":", 1)[0] for entry in entries)
    expected.update(path.stem for path in (repo / "config").glob("coverage_arm*.toml"))
    generated = repo / "generated/recomp"
    present = sorted(bank for bank in expected
                     if (generated / f"{bank}_dispatch.c").is_file()
                     and (generated / f"{bank}.stamp").is_file())
    missing = sorted(expected - set(present))
    overlay_manifest = json.loads((repo / "generated/inputs/overlays.json").read_text())
    # Independent check that preparation outputs still match the recorded identities.
    import hashlib
    for overlay in overlay_manifest:
        path = repo / "generated/inputs/overlays" / overlay["file"]
        if hashlib.sha1(path.read_bytes()).hexdigest() != overlay["sha1"]:
            raise SystemExit(f"Overlay hash mismatch: {path}")
    report = {
        "scope": "Generated sources only; no link, execution or gameplay claim",
        "rom_preparation_overlay_hashes_verified": len(overlay_manifest),
        "expected_bank_count": len(expected),
        "generated_bank_count": len(present),
        "missing_bank_count": len(missing),
        "all_declared_banks_generated": not missing,
        "generated_banks": present,
        "missing_banks": missing,
        "generated_c_bytes": sum(p.stat().st_size for p in generated.glob("*.c")),
    }
    (root / "logs/game-bank-inventory.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Overlay integrity: PASS ({len(overlay_manifest)} hashes)")
    print(f"Generated banks: {len(present)}/{len(expected)}; missing {len(missing)}")
    print("Complete bank set: " + ("PASS" if not missing else "INCOMPLETE"))


if __name__ == "__main__":
    main()
