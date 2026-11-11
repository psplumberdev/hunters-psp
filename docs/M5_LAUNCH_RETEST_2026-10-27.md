# v21 launch retest

The user reports that the latest Hunters test stays black and eventually
turns off. The latest local package is v20, but the installed version, the
presence of early diagnostic text, and a device log are not yet available.
The Voxel share is not mounted; attempting a read-only mount requires host
authentication unavailable to this session. Do not claim an installed update.

v20's PBP is 34,845,359 bytes. v17, confirmed on PSP, is 32,230,531 bytes.
An earlier v15 package above 32 MiB had a similar failure and v16 below
32 MiB launched successfully. This supports a size-reduction experiment;
it does not prove a PSP firmware size limit or the cause of this shutdown.
The prior package gate allowed up to 34 MiB and is now conservatively 32 MiB.

The failed-candidate files are preserved in
`checkpoints/m5-v20-black-screen/`; v17 is preserved separately in
`checkpoints/m5-v17-hardware-confirmed/`.

v21 retains the v17 selection, all 646 overlay bodies observed in the v20
host workload, and mandatory native function-pointer dependencies. It
contains 1,106 overlay/main dependency bodies instead of 2,485, with 27,316
packed guard bytes instead of 59,424. All retained bodies remain verbatim
upstream generated code, checked against ROM bytes on entry/resume.
Unobserved speculative additions are omitted. Missing paths still fault;
the host workload must continue to the same ARM9 0212521C -> 02125220 stop.
This is a bounded diagnostic selection, not complete game-code coverage.

`overlay_launch_trace.txt` records the original 646 starts. The host-only
coverage collector in `main.c` writes `build/m5-executed-overlay-banks.txt`
when run with `--dump-overlay`. The generator requires every recorded start
to exist in the verified selection, and always retains all v17 seeds.

The first white-on-black message now precedes callback setup. Flushed
LAUNCH_STAGE log records identify main entry and callback setup progress;
callback thread creation/start failures are printed. No new launch result
is inferred from these diagnostics.

An experimental `-fno-inline` build failed to reduce native text sufficiently;
the shipped compiler flags remain unchanged.

Validation and package metrics are recorded in `logs/m5-v21-host-check.txt`,
`logs/m5-v21-build.txt`, and `logs/m5-v21-package.json`. Hardware is PENDING.
The new bundle is `build/MPH_M5_LAUNCH_V21.zip`, separate from the old bundle.
No ROM screen or playable-game result is claimed.

Completed validation: the full UBSan host suite and six memory-budget tests
pass. After filtering, the complete host trace matches v20 except for the
version title and measured wall-clock time; the collected 646-body coverage
list matches the original capture exactly. PSP build, loader metadata, ROM
identity, memory reserve, ZIP CRCs, and every archived member hash pass.

The final PBP is 32,721,327 bytes (31.21 MiB), down from 34,845,359 bytes.
MEMSIZE=1; ELF load footprint is 38,471,340 bytes, leaving 15,005,756 bytes
above the load end. EBOOT SHA-256:
`7456faab81be6f8408f04d757c817cde7b9e33a17587b50c65a33d7b9e229f98`.

When the share becomes available, `bash tools/install_m5_voxel.sh` installs
the complete new `MPH_M5_LAUNCH_V21` folder and ZIP and verifies all hashes.
This installation has not been run; the ready artifact is local.
