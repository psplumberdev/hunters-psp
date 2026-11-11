# Metroid Prime Hunters on PSP — progress repository

Work in progress toward running recompiled Metroid Prime Hunters code on PSP.
The project currently runs startup diagnostics; **there is no game image or
playable game yet**.

Progress published November 11, 2026. The latest implementation and validation
records are from October 27, 2026.

## Current progress

| Milestone | Recorded result |
| --- | --- |
| Real ARM9 and ARM7 diagnostic blocks | Confirmed on PSP |
| Dual-CPU scheduling and controlled shared-memory diagnostic | Confirmed on PSP |
| v17 callback startup diagnostic | Confirmed on PSP: `STOP=0`, `STARTUP_FAULTS=none` within the 512-window budget |
| v20 startup continuation | Host checks passed; subsequent hardware report was black screen/shutdown, installed version unconfirmed |
| v21 smaller launch retest | Host regressions, PSP build, memory and package checks passed; hardware retest pending |
| Game rendering, playable rooms, controls and audio | Not established |

v17 remains the hardware-confirmed baseline. It executed 105,878,468 ARM9 and
25,068,715 ARM7 instructions in the bounded diagnostic, with 6,120 completed
cartridge transfers and 167,936 mapped VRAM writes. Those writes do not establish
a rendered game frame.

The latest v21 candidate preserves the observed v20 startup paths while reducing
the local EBOOT from 34,845,359 to **32,721,327 bytes**. Its ELF load footprint is
38,471,340 bytes, with 15,005,756 bytes above the load end in expanded PSP RAM.
It includes early launch messages and flushed startup-stage logs to help diagnose
the reported black screen. The cause of that shutdown remains unconfirmed.

The v21 host trace reaches the explicit unsupported continuation
`ARM9 0212521C -> 02125220`. The full host suite passing means this expected
boundary is reproduced; it does not mean the game boots successfully.

Next steps are to test the complete v21 package on PSP, capture its launch-stage
log, and continue toward game rendering while preserving the v17 baseline.

## Source and evidence

- [Latest launch retest details](docs/M5_LAUNCH_RETEST_2026-10-27.md)
- [Recorded v21 host checks](docs/evidence/m5-v21-host-check.txt)
- [Recorded v21 PSP build](docs/evidence/m5-v21-build.txt)
- [Recorded v21 package and memory checks](docs/evidence/m5-v21-package.json)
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
