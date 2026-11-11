#!/usr/bin/env python3
"""Read-only Hunters ROM identification; nonzero exit for unsupported input."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import struct
import sys

EXPECTED = {
    "title": "MP HUNTERS",
    "game_code": "AMHE",
    "revision": 0,
    "size": 64 * 1024 * 1024,
    "sha1": "90164d1ac127ee5f9815ea4ae7de798c7b5fc629",
    "sha256": "7d0a98ff98e1b7c985d1f3d89b01730af1b2115061a4dfea847612d217a8b855",
}


def inspect(path):
    path = Path(path)
    report = {
        "checked_at_utc": datetime.now(timezone.utc).isoformat(),
        "path": str(path.resolve()),
        "expected": EXPECTED,
        "supported": False,
        "errors": [],
    }
    try:
        with path.open("rb") as rom:
            header = rom.read(512)
            if len(header) < 512:
                report["errors"].append("File is shorter than the 512-byte DS header.")
                return report
            sha1, sha256 = hashlib.sha1(), hashlib.sha256()
            rom.seek(0)
            size = 0
            while block := rom.read(1024 * 1024):
                sha1.update(block)
                sha256.update(block)
                size += len(block)
    except OSError as exc:
        report["errors"].append(str(exc))
        return report
    actual = {
        "title": header[:12].rstrip(b"\0").decode("ascii", "replace"),
        "game_code": header[12:16].decode("ascii", "replace"),
        "revision": header[30],
        "size": size,
        "sha1": sha1.hexdigest(),
        "sha256": sha256.hexdigest(),
    }
    report["actual"] = actual
    report["sections"] = {}
    for cpu, offset in (("arm9", 0x20), ("arm7", 0x30)):
        start, entry, address, length = struct.unpack_from("<4I", header, offset)
        report["sections"][cpu] = {
            "rom_offset": start, "entry_address": entry,
            "load_address": address, "size": length,
        }
        if start < 512 or not length or start + length > size:
            report["errors"].append(f"{cpu}: code section is empty or outside the ROM.")
    for key, expected in EXPECTED.items():
        if actual[key] != expected:
            report["errors"].append(f"{key}: got {actual[key]!r}; need {expected!r}.")
    report["supported"] = not report["errors"]
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rom", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    if args.report and args.report.resolve() == args.rom.resolve():
        parser.error("Report path must differ from the ROM path.")
    report = inspect(args.rom)
    output = json.dumps(report, indent=2) + "\n"
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(output)
    print(output, end="")
    return 0 if report["supported"] else 2


if __name__ == "__main__":
    sys.exit(main())
