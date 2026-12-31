# Metroid Prime Hunters on PSP — progress repository

Work in progress toward running recompiled Metroid Prime Hunters code on PSP.
The project currently runs startup diagnostics; **there is no game image or
playable game yet**.

Progress updated December 13, 2026. The latest implementation and validation
records are from the v27 CPU-frontier and graphics-bottleneck internal run.

## Current progress

| Milestone | Recorded result |
| --- | --- |
| Real ARM9 and ARM7 diagnostic blocks | Confirmed on PSP |
| Dual-CPU scheduling and controlled shared-memory diagnostic | Confirmed on PSP |
| v17 callback startup diagnostic | Confirmed on PSP: `STOP=0`, `STARTUP_FAULTS=none` within the 512-window budget |
| v20 startup continuation | Host checks passed; subsequent hardware report was black screen/shutdown, installed version unconfirmed |
| v24 continuation | 1,209 verified bodies, PSP package copied to Voxel, and owner-reported hardware pass as planned |
| v25 wide internal continuation | 2,233 verified bodies, full internal regression suite and 10 Python ROM/memory tests passed; host boundary `0212527C -> 02125288` |
| v26 graphics-conditioned wide internal | 2,307 verified bodies, full internal suite passed; `UNSUPPORTED_A=0`, `UNSUPPORTED_B=0`, host boundary `02124018 -> 0212401C` |
| v27 CPU-frontier and graphics-bottleneck | Slim PSP test boots and completes: 239 emulated frames, 3,364 DMA transfers, `STOP=NONE`; main display remains unsupported 3D+blend and no ROM screen is established |
| Game rendering, playable rooms, controls and audio | Not established |

v17 remains the hardware-confirmed baseline. It executed 105,878,468 ARM9 and
25,068,715 ARM7 instructions in the bounded diagnostic, with 6,120 completed
cartridge transfers and 167,936 mapped VRAM writes. Those writes do not establish
a rendered game frame.

The v25 wide host candidate preserves the observed startup paths. The V24
hardware package advanced the verified continuation to an unsupported ARM9
branch at `02140814 -> 02140840`.
It selected 1,209 bodies, produced a **32,893,659-byte** EBOOT, and had a
38,643,932-byte ELF load footprint with 14,833,420 bytes above the load end in
expanded PSP RAM.

The V25 wide candidate adds 1,024 bodies in two bounded 512-body batches and
advances the host trace to
an unsupported ARM9 branch at `0212527C -> 02125288` with zero rejected
entries. It remains host-only; no V25 PSP package was built or deployed.

The V25 wide host trace reaches `ARM9 0212527C -> 02125288` as an unsupported
branch. The full internal suite passes and the diagnostic still reports
`IMAGE_RESULT NO_ROM_SCREEN`; this does not establish a playable game.

The V26 graphics-conditioned candidate adds normal bounded OBJ scanout support,
clears the prior display-engine-B unsupported flag, and advances the host to
`02124018 -> 0212401C`. Both captured screens remain uniform, so no ROM screen
or playable game is claimed.

The V27 continuation admits the exact three-body ARM9 chain after
`0212401C`. The bounded run reaches `STOP=NONE` at 261,464,189 guest
instructions with no rejected entry or startup fault. The settled main display
uses 3D BG0 with blending (`UNSUPPORTED_A=72`), while the sub display has no
enabled BG layer and produces no OBJ pixels. The remaining graphics bottleneck
is therefore the native 3D/blend path; the remaining generated ARM9 inventory
is 17,415 unselected admissible bodies, not 17,415 proven reachable functions.
The first full-size V27 PSP image was built, but the owner reported a black
screen followed by power-off. A slim executed-path replacement retains the 839
overlay bodies reached by the validated host run; its EBOOT is 32,464,379 bytes
with a 38,214,756-byte ELF load footprint. It is checksum-verified in Voxel at
`/mnt/voxelrw/MPH_M5_CPU_GRAPHICS_TEST_V27/` and remains pending hardware
retest. The slim test then completed on PSP with 239 emulated display frames,
3,364 DMA transfers, `STOP=NONE`, `UNSUPPORTED_A=72`, `UNSUPPORTED_B=0`, and
no image. V24 remains the hardware-tested baseline.

The complete v24 package is staged at `build/MPH_M5_CONTINUATION_V24.zip` and
is checksum-verified in Voxel at `/mnt/voxelrw/MPH_M5_CONTINUATION_V24/`.

## Source and evidence

- [Latest launch retest details](docs/M5_LAUNCH_RETEST_2026-10-27.md)
- [Recorded v21 host checks](docs/evidence/m5-v21-host-check.txt)
- [Recorded v21 PSP build](docs/evidence/m5-v21-build.txt)
- [Recorded v21 package and memory checks](docs/evidence/m5-v21-package.json)
- [v22 reference replay record](docs/evidence/m5-v22-reference-replay.txt)
- [v23 build record](docs/evidence/m5-v23-build.txt)
- [v23 package record](docs/evidence/m5-v23-package.json)
- [v24 build record](docs/evidence/m5-v24-build.txt)
- [v24 package record](logs/m5-v24-package.json)
- [v25 wide internal evidence](docs/evidence/m5-v25-wide-internal.txt)
- [v26 graphics-conditioned evidence](docs/evidence/m5-v26-graphics-wide-internal.txt)
- [v27 CPU and graphics evidence](docs/evidence/m5-v27-cpu-graphics-internal.txt)
- [Full historical status](STATUS.txt) and [work map](WORK_MAP.txt)
- [Technical notes and local workflow](README.txt)
- [Pinned upstream sources](sources.lock.json) and [local patches](patches/)

This repository contains the PSP runtime/probes, tests, generation and packaging
tools, and development records. ROMs, extracted game data, generated game-code
bodies, game artwork, EBOOTs, archives, local checkpoints, and vendor checkouts
are excluded. Package paths in older notes refer to local artifacts, not GitHub
downloads. Historical hardware results are recorded reports, not new tests run
for this publication.

## Development checks

The standalone ROM-verifier and PSP memory-budget tests need only Python 3:

```sh
python3 -m unittest discover -s tools -p 'test_*.py' -v
```

The full startup and PSP build workflows require the pinned dependencies,
the matching USA revision-0 ROM supplied locally, regenerated game code/data,
and the PSP SDK. This progress snapshot is not a self-contained game build.
The existing workflow is documented in [README.txt](README.txt); scripts may
also refer to the original local SDK and share paths. Icons must be supplied
locally at the paths specified by the probe Makefiles.

Upstream work: [MetroidPrimeHuntersRecomp](https://github.com/mstan/MetroidPrimeHuntersRecomp),
[ndsrecomp](https://github.com/mstan/ndsrecomp),
[arm-recomp-core](https://github.com/mstan/arm-recomp-core), and
[freebios](https://github.com/mstan/freebios). Exact revisions are in the source lock.
