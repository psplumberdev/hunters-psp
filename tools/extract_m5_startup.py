#!/usr/bin/env python3
"""Extract private startup data from the pinned user-supplied ROM."""
from pathlib import Path
import hashlib
import struct
import sys
rom = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(rom).hexdigest() != '7d0a98ff98e1b7c985d1f3d89b01730af1b2115061a4dfea847612d217a8b855':
    raise SystemExit('Wrong ROM: expected AMHE rev-0 SHA-256')
out = Path(__file__).resolve().parents[1] / 'm5-probe/data'
out.mkdir(exist_ok=True)
(out / 'header.bin').write_bytes(rom[:0x170])
(out / 'game.nds').write_bytes(rom)
for cpu, header in [(9, 0x20), (7, 0x30)]:
    offset, entry, address, size = struct.unpack_from('<4I', rom, header)
    image = rom[offset:offset+size]
    assert len(image) == size
    (out / f'arm{cpu}.bin').write_bytes(image)
    print(f'ARM{cpu}: address={address:08X} size={size:X} sha256={hashlib.sha256(image).hexdigest()}')
