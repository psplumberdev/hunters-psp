M5 LAUNCH RETEST v21 — 2026-10-27
Latest hardware report: black screen followed by shutdown. Exact cause is
unconfirmed. v17 remains the known-working PSP baseline.
v21 retains v17 banks plus the v20 host-executed startup paths in a smaller
package, with early startup-stage diagnostics. Full host regressions pass;
the guest trace matches v20. PSP hardware retest is still required.
New local bundle: build/MPH_M5_LAUNCH_V21.zip (copy the entire folder).
Not installed on Voxel: the share is currently unavailable.
See STATUS.txt and docs/M5_LAUNCH_RETEST_2026-10-27.md.

M5 RAM CONTINUATION v20 — 2026-10-26 (historical host/package checkpoint)
The bounded selector previously admitted 02112F60 but omitted its 02112F64
return/fall-through body. It also alternated with the 021242B0 continuation
at the selection cap. Both verified overlay-0 bodies are now explicit seeds;
the breadth cap increased by two while the final set remains bounded at 2,485
bodies and 59,424 packed guard bytes.
Full UBSan host regressions and six RAM-budget tests PASS. Startup advances
from 41,089,581 to 41,108,035 ARM9 instructions; save transfers rise 24 -> 90.
New explicit boundary: UNSUPPORTED_FALLTHROUGH at 0212521C -> 02125220.
No rejected entry; cartridge=6120, DMA=76/2413, mapped VRAM writes=167936.
No ROM screen yet. Three-run host median: 12,601,933 us, 3,861 guest KIPS
for the fixed 48,665,263-instruction workload.
PSP build/package/integrity and memory gates PASS: EBOOT 34,845,359 bytes;
ELF load 40,595,628 bytes; expanded-RAM headroom 12,881,724 bytes.
EBOOT SHA256: 1d0e22952171de5c05c2ebac4a49c52bcfab465bf90b19294303280330d18888
Package: build/MPH_M5_VRAM_CHECK.zip. PSP hardware remains PENDING; v17 is
still the hardware-confirmed baseline. Evidence: docs/M5_RAM_CONTINUATION_2026-10-26.md.

HUNTERS ON PSP - M5 STARTUP DIAGNOSTIC

M5 CALLBACK BOOT v17 — 2026-10-25 (current hardware baseline)
User confirmed v17 on PSP: STOP=0 and STARTUP_FAULTS=none.
No startup blocker remains through the 512-window diagnostic budget.
Host: 105878468 ARM9 / 25068715 ARM7 instructions; CARD completed=6120;
GUARDED_CODE=554276; mapped VRAM writes=167936; BOOT_RESULT INCOMPLETE
is the bounded diagnostic budget result, not a startup fault.
v17 package is copied and hash-verified in Voxel.
EBOOT SHA256: 1186fb4d39ce01f37b62f4bffffbf90543221c9f0faae7465e44b2946fd380e9
Checkpoint: checkpoints/m5-v17-hardware-confirmed/.
Next: continue from this baseline toward game-image/render progression.
No game image has been established yet.
Historical notes follow; v16 is preserved as the prior hardware baseline.

M5 CALLBACK BOOT v17 — 2026-10-24 (historical)
User confirmed v16 matches host and clears the grey-screen regression.
v17 preserves v16's PSP-confirmed banks and adds 02115A44/0202A29C plus
a bounded 900-function callback expansion. Host reaches 105878468 ARM9
and 25068715 ARM7 instructions with STARTUP_FAULTS=0, STOP=NONE after
512 windows; BOOT_RESULT INCOMPLETE is the diagnostic budget boundary.
CARD completed=6120, GUARDED_CODE=554276, VRAM mapped_writes=167936.
No game image yet. v17 hardware confirmation PENDING; v16 preserved as
checkpoints/m5-v16-hardware-confirmed/.
Launch "MPH M5 Callback boot v17"; copy the entire MPH_M5_VRAM_CHECK folder.
PBP bytes=32230531, ELF load bytes=37783644, headroom=15693708.
EBOOT SHA256: 1186fb4d39ce01f37b62f4bffffbf90543221c9f0faae7465e44b2946fd380e9
Evidence: docs/M5_COMPACT_2026-10-24.md and logs/m5-v17-*.
Historical notes follow; v16's current label is superseded above.

M5 COMPACT BOOT v16 — 2026-10-24 (historical)
User reports v15 grey screen followed by shutdown/timeout; cause unconfirmed.
Packed the unchanged 695 code guards from 1658048 bytes into 15892 bytes.
All added overlay/main functions remain admitted and byte-checked.
Early white-on-black "MPH v16 entered main" message now precedes log access.
Guard/autoload UBSan tests PASS; host trace matches v15 except version title.
Memory tests and PSP build PASS. User confirmed v16 matches the full host trace.
ELF footprint 37521860 bytes; headroom 15955492 bytes.
Next host stop remains ARM9 02141040 targeting 02115A44. NO GAME IMAGE YET.
Launch "MPH M5 Compact boot v16"; copy the entire MPH_M5_VRAM_CHECK folder.
EBOOT SHA256: 3480cd76c4be2372ff94bb55bd37c2fa910e8aeb241374531eace6b2f2cf5c85
Evidence: docs/M5_COMPACT_2026-10-24.md and logs/m5-v16-*.
v15 executable preserved in checkpoints/m5-v15-grey-screen/.
Historical notes follow; v15's pending hardware label is superseded above.

M5 OVERLAY BOOT v15 — 2026-10-24 (historical)
User confirmed v14 reached ARM9 021244A4 on PSP; v14 EBOOT/trace preserved.
Fixed the missing overlay dispatch with 695 guarded generated fragments
from overlays 0/4 and missing main-program dependencies. The game loads
the overlays itself. Every added entry/resume verifies its code bytes.
Host continuation, full regression suite and PSP build/package checks PASS.
v15 PSP hardware execution PENDING.
ARM9 now reaches 39,445,598 instructions; 6,120 cartridge transfers complete.
Archive callback returns 1,415 times; guarded dispatches=542251.
Display writes=41; VRAM controls=34. Mapped VRAM writes remain 167936.
NO GAME IMAGE YET.
NEW STOP: UNSUPPORTED_EXCHANGE ARM9 at 02141040 targeting 02115A44.
Next: the subsequent overlay-0 function-pointer callback and dependencies.
Package: build/MPH_M5_VRAM_CHECK.zip; launch "MPH M5 Overlay boot v15".
Copy the WHOLE folder, including all four data files. Progress is now shown.
ELF footprint 39161148 bytes; headroom 14316204 bytes.
EBOOT SHA256: 5e9896daa3e9c844669205f7cdba85d2b2b4ffa2d4ef4237eff9b68b8ac1be2d
Evidence: docs/M5_OVERLAYS_2026-10-24.md and logs/m5-v15-*.
Historical notes follow; v14's hardware-pending label is superseded above.

M5 CARTRIDGE BOOT v14 — 2026-10-14 (historical)
PSP v13 reported fields matched host; preserved in checkpoints/m5-v13-hardware-confirmed/.
v14 host regression suite and PSP build/package checks PASS; hardware PENDING.
Fixed ROM-header/boot mirrors, DTCM readback/remapping and normal-mode gamecard
B7 ROM reads / B8 chip ID with ready timing and completion IRQ. Full USA ROM
is verified and accessed through a 16 KiB buffer, never copied wholly to PSP RAM.
The former null callback at 0208B650 now executes and returns 870 times.
3959 cartridge transfers complete; 259102 data words read; 24 save transfers.
NEW STOP: UNSUPPORTED_EXCHANGE ARM9 at 02007ACC targeting 021244A4.
The loaded overlay is byte-for-byte identical to all 282944 bytes of overlay 0
(SHA1 5983749ec5c2982e54a10e5f1107ef92b86342b0). Its generated entry exists in
mph_arm9_ov000_15.c but overlay dispatch is not yet admitted.
Next: guarded overlay-0 code admission/dependencies, then graphics progression.
VRAM attempts=335872 mapped_writes=167936 control_writes=27. NO GAME IMAGE YET.
Package: build/MPH_M5_VRAM_CHECK.zip; launch "MPH M5 Cartridge boot v14".
Copy the WHOLE folder, including data/header.bin and data/game.nds (64 MiB).
ELF footprint 36453276 bytes; headroom 17024076 bytes.
EBOOT SHA256: c832f657c220a7951aafcc67fd49f1ddf79f145c904e7284ef3ba3d70f4d0cc8
Evidence: docs/M5_CARTRIDGE_2026-10-14.md and logs/m5-v14-*.txt/json.


User intent: native/recompiled Metroid Prime Hunters on PSP. Preserve OoT work.
Later controls: a left-side button toggles which DS screen is displayed.
Exact button mapping deferred until controls work; both DS screens still need
to update even when only one is displayed. No toggle implemented yet.

Every milestone must have a repeatable test, logs and explicit pass/fail.
Keep known-working artifacts. Never count a desktop test as a PSP hardware pass.

First milestone: verify input and build the host recompiler; establish whether
its generated C compiles with the existing PSP compiler. This is a prerequisite
to executing actual game code on PSP, not a playable port.

Source locks:
MetroidPrimeHuntersRecomp 9c2d1e00d67968ccbd7eb9f9979d16589401f597
ndsrecomp 74efebb5a462e11f2e7eb42f54037d81fa056243
arm-recomp-core 705e71b8aff3ad64fe78f77c3c94bd93158554dd
freebios 6d6cfb4953924e4abdaa130aedf71826a055508e
toml++ 3.4.0 SHA-256:
6b5172ad4dd6519aec67b919181fa7a38a2234131e5b2afa232dfe444819783e

Read-only ROM check:
python3 tools/inspect_rom.py '/path/to/game.nds' --report logs/rom-check.json
Exit 0 = exact supported US revision 0; exit 2 = incompatible/malformed/missing.
This verifier does not alter, extract, or publish ROM bytes.
Verifier regression tests:
python3 -m unittest discover -s tools -p 'test_*.py' -v

Important runtime finding from pinned source:
ndsrecomp/runner/src/main.cpp:1650 reads the full ROM into a vector, then
runner/src/io.cpp:1952 copies it into g_card_rom. A 64 MiB cartridge therefore
needs at least 128 MiB just for these buffers during load. This cannot be used
unchanged on PSP. A file-backed cartridge/cache is an early prerequisite.
The runner also depends on modern C++20 and host threading. Successfully
compiling generated C does not establish that the full runtime will compile.

Implementation order after ROM compatibility is resolved:
1. Prepare matching ARM9/ARM7/overlay inputs with upstream verifier intact.
2. Generate banks; inventory coverage and identify missing capture-derived banks.
3. Reproduce one desktop baseline. Do not claim complete coverage from a build.
4. Build a PSP text diagnostic runtime with bounded cartridge caching and
   intact DS scheduling/IPC. Log frame progress, code/data/peak-memory use,
   fallback counts and elapsed time. No host audio output initially.
5. Once that passes, implement PSP GU graphics for a visible frame, then a
   title/menu and a playable room. Sound and screen-toggle controls come later.

DUAL-CPU CONSTRAINT
The Nintendo DS has two guest CPUs: an ARM9 (main game/rendering-side CPU) and
an ARM7 (audio, input, timing, and shared-system support). They share RAM and
communicate through IPC and interrupts while running on separate schedules.
The current corrected entry audit exercises ARM9 generated code only, with
`g_nds_active = NDS_ARM9`; it does not boot ARM7 or emulate DS scheduling.
That is a major requirement for a real game boot, but it is not a blocker for
the narrow ARM9 ABI audit. Before visual game output, the PSP runtime needs an
ARM9/ARM7 scheduler, shared-memory/IPC model, interrupt delivery, and at least
the captured ARM7 startup banks. Treating ARM9 code as if it were the whole DS
would produce misleading PASS results again.

The concrete scheduler state to reproduce is visible in MelonDS `src/NDS.cpp`:
`ARM9Timestamp` and `ARM9Target` track ARM9 progress; `ARM7Timestamp` and
`ARM7Target` track ARM7 progress; `SysTimestamp` is the shared system clock;
`CurCPU` identifies the CPU selected for the current run slice; and each frame
advances toward a frame target while servicing scheduled events. ARM9 and ARM7
also have separate memory-region timing tables. MelonDS initializes both CPUs,
both stacks and both entry points during direct boot, then runs them against
the shared system state. These fields are the minimum shape for our PSP
scheduler, not optional bookkeeping.

See STATUS.txt and logs/ for actual results; unexecuted tests are not passes.

Repeat the completed prerequisite checks:
bash tools/check_host.sh
bash tools/check_psp_codegen.sh
The PSP check compiles upstream synthetic fixtures, not game code. Legacy PSP
compiler execution needs the host's 32-bit support outside the restricted
sandbox. Source commits and the one local compatibility patch are recorded in
sources.lock.json and patches/. Host package versions: requirements-host.txt.

US revision-0 input is now verified. To repeat real-ROM preparation and generate
the available game banks:
bash tools/prepare_game.sh '/mnt/voxelrw/Metroid Prime - Hunters (USA).nds'
This intentionally permits missing runtime-capture banks for development; the
inventory reports the shortfall. It does not produce a release or PSP EBOOT.

The first real-bank compiler probe is repeatable with:
bash tools/compile_real_bank.sh
It compiles generated/recomp/mph_arm9_ov002_29.c, a real ROM-derived overlay
shard, and reports the MIPS object size. It deliberately stops before linking.

CURRENT PSP PROGRESS (2026-10-06)
CORRECTION: earlier BANK_RETURN/PASS labels were false execution positives.
The tester zeroed R15 (the guest PC), then called four generated entries that
reject PC=0 before executing any guest instruction. BAD_ENTRY merely printed
and returned, and main printed PASS unconditionally. The added scratch seed
could not change this. Four linked shards are parts of the SAME overlay-002
bank; they are not four independently working game banks.

The EBOOT launches and icon are user-confirmed. Execution of the four old
entries, game startup, and game graphics have NOT been validated on PSP.
User reports: WRITE_TRACE=0, VRAM WRITES=0, NONZERO=0. VISUAL_FRAME_READY was
printed before sceDisplaySetFrameBuf; its appearance alone is not proof of a
displayed frame (the old code did not check the display API return value).

The creature-focused 144x80 ICON0.PNG is in probe/assets/ICON0.PNG. The PSP
framebuffer tests prepared synthetic pixels; real game images remain unproven.
The latest seeded probe did not initialize a real ARM9 stack, ROM literals, or
runtime dispatch. Its scratch array aliased unknown addresses rather than
implementing a DS memory map. The 128 KiB VRAM window was only a test buffer.

The replacement tester is MPH_ENTRY_AUDIT. It reproduces all four invalid-PC
returns, then initializes PC/LR and a controlled RAM operand for generated
block 02104AA0 (load halfword / add / store halfword / bx lr). Success requires four guest
instructions, one 16-bit write, memory changing 41 -> 42, an expected return,
and zero runtime faults. Missing links and out-of-range memory accesses fail.
This is an execution regression test, not a graphics or game-startup test.
Its text remains visible and mph_execution.log is written beside the EBOOT.
Repeat native validation: bash tools/check_probe_entry.sh
Host evidence: logs/probe-entry-host.txt (not a PSP hardware result).
Validated on host: all four old calls reject PC=0 with INSN=0/WRITES=0;
the controlled increment executes 4 instructions and writes 41 -> 42.
PSP package built and inspected; hardware result is pending. Shared path:
/mnt/voxelrw/MPH_ENTRY_AUDIT/EBOOT.PBP

logs/vram-candidates.txt is an unvalidated textual shortlist, not proof of a
graphics path. Real literals/overlay data and resolved dispatch are required
before trying game initialization. Earlier packages and source snapshots are
preserved as historical evidence, not validated guest-execution baselines.

DUAL-CPU FOUNDATION TEST
The synthetic ARM9/ARM7 test is staged at
/mnt/voxelrw/MPH_DUAL_CPU_TEST/EBOOT.PBP. It exercises separate CPU state,
shared RAM, directional IPC FIFO, interrupt-pending flags, stack/register
preservation, scheduler timestamps, and a scheduled event. Expected result is
41 -> 42 -> 43 with ARM9Timestamp=256, ARM7Timestamp=128, and
SysTimestamp=128. Host checks and fault injections pass, and PSP hardware
output matched the host result. See dual-probe/README.txt and
tools/check_dual_probe.sh. This validates the synthetic scheduler/IPC
foundation, not Hunters boot or graphics.
