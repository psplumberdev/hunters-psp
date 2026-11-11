# M5 RAM continuation v20 — 2026-10-26

The v19 host trace stopped after returning to ARM9 `0x02112F64`. The selected
overlay set contained the caller at `0x02112F60`, but not the verified
overlay-0 body spanning `0x02112F64..0x02112F70`. Adding that body alone moved
the bounded selector's frontier and exposed an earlier missing continuation at
`0x021242B0`; v20 makes both bodies explicit seeds and increases the breadth
budget by two. The final selection remains below the prior body count: 2,485
bodies with 59,424 packed guard bytes.

The full sanitized host suite passes: bank inventory, code-byte guard,
ARM9/ARM7 startup, IRQ resume, autoload, VRAM, IPC, cartridge reference, and
card transport. Six synthetic ELF/SFO RAM-boundary tests also pass. The fixed
workload now executes 41,108,035 ARM9 plus 7,557,228 ARM7 instructions with no
rejected entry. It completes 6,120 cartridge transfers, 90 volatile save-SPI
transfers, 76 DMA transfers (2,413 units), and 167,936 mapped VRAM writes.

The new honest boundary is `UNSUPPORTED_FALLTHROUGH`, ARM9
`0x0212521C -> 0x02125220`. Both scanouts remain uniform, so
`IMAGE_RESULT NO_ROM_SCREEN` still applies.

Three host runs of the exact 48,665,263-instruction workload produced a median
of 12,601,933 microseconds and 3,861 guest KIPS. This host number is only a
repeatability baseline; compare PSP results only with later PSP builds at the
same CPU clock.

The PSP build and package checks pass with `MEMSIZE=1`: EBOOT 34,845,359
bytes, ELF load footprint 40,595,628 bytes, and 12,881,724 bytes above the load
end in the expanded partition. EBOOT SHA-256 is
`1d0e22952171de5c05c2ebac4a49c52bcfab465bf90b19294303280330d18888`.
The complete local package is `build/MPH_M5_VRAM_CHECK.zip`. PSP hardware is
pending; v17 remains the hardware-confirmed baseline.

Repeat:

```sh
bash tools/check_m5_startup.sh
python3 -m unittest discover -s tools -p 'test_m5_memory.py' -v
bash tools/build_m5_psp.sh
python3 tools/package_m5.py
bash tools/benchmark_m5.sh 3
```
