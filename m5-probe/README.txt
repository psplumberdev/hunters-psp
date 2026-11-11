M5 MEMORY FIX v10 — 2026-10-10 (current; supersedes historical notes below)
User reported PSP launch error 800200D9. The current v9 ZIP contained an
oversized executable: 37,091,396 bytes load memory, ending at 0x0AC5F85C.
v10 uses 15,005,996 bytes (14.3 MiB), ending at 0x0974F944 with 8.7 MiB above.
Build/package memory and PSP metadata checks PASS; PSP hardware PENDING.
The expanded startup closure retains 2308 non-overlapping generated banks;
host IRQ/autoload/VRAM regressions PASS. Timer/BIOS services now advance to
UNSUPPORTED_CALL CPU=ARM7 AT_PC=037FF5B0, target=037FED14.
Full game startup/rendering remain BLOCKED; VRAM fixture PASS is controlled.
Install: build/MPH_M5_VRAM_CHECK.zip; launch "MPH M5 Memory fix v10".
EBOOT SHA256: 5f78bd9ad3f96d5b6855887fb6276660b485874656c8948bde8a1cd94c0fabe3
Evidence and repeatable checks: docs/M5_MEMORY_2026-10-10.md.

M5 VRAM CHECK v9 — 2026-10-09 (historical)
CPU-visible nine-bank VRAM fix: HOST PASS. PSP package rebuilt; hardware PENDING.
Controlled generated ARM9 fixture: VRAM_FIXTURE PASS BANKS=9/9 WRITES=36.
All 256 control values per bank match the pinned desktop runtime for both CPUs.
Fixture state resets before startup; there is no forced startup IRQ.
Real startup remains BLOCKED: UNSUPPORTED_CALL CPU=ARM9, AT_PC=020048E4,
ADDRESS_OR_TARGET=020AE7F0. Startup VRAM attempts/writes/control writes remain 0.
This fixes/tests the VRAM bus; it does not establish a rendered game frame.
Install bundle: build/MPH_M5_VRAM_CHECK.zip (includes required data/ images).
The shared /mnt/voxelrw directory is empty; this bundle is staged locally.
EBOOT SHA256: 5cbc2810ebd8b3fb6ef9d9c0b0e1715c063ae6acb9b14ace21e8be08d0cdd4da
Checks: bash tools/check_m5_startup.sh; bash tools/check_m5_vram_reference.sh
Build/package: bash tools/build_m5_psp.sh; python3 tools/package_m5.py
Full evidence, scope and next dependency: docs/M5_VRAM_2026-10-09.md.
Backup: checkpoints/m5-before-vram-completion-20261009.tar.gz.

Historical notes follow:

M5 CALL DEBUG v3 — 2026-10-06
User-reported PSP result for v2: UNSUPPORTED_CALL at 02004A5C.
This confirms that boundary only; M5 game startup remains blocked.

Debug corrections:
- Dispatch the real 02004A5C entry within generated bank 02004A58.
- Seed only CP15 c1 read from pinned runner direct_boot.cpp (00012078).
- Removed the prior incomplete CP15 writes: c9 changes TCM mapping, and c7
  includes sleep operations; accepting these as no-ops was incorrect.
  All unimplemented CP15 operations now stop explicitly, including ARM7 reads.
- Return hints respect ARM/Thumb mode and are cleared when the native call
  stack unwinds, preventing stale hints from crossing CPU slices.
- Resume ARM9 startup and the called bank at their saved generated PCs.

Expected v3 trace:
ARM9 PC=02004A64 INSN=5 DISPATCH=2
ARM7 PC=02380008 INSN=2 DISPATCH=1
IME9=0 WRITES9=1 IME7=0 WRITES7=1
REJECTED_ENTRY=0 FAULTS=1
STOP=BAD_READ CPU=ARM9
AT_PC=02004A60 ADDRESS_OR_TARGET=02004B14
ARM9Timestamp=8 ARM7Timestamp=3
BOOT_RESULT BLOCKED

The next dependency is loading the ROM-derived startup literal at 02004B14.
Complete boot state, TCM, WRAM banking, IRQ delivery and rendering are unproven.
PSP SDK failure was sandbox execution of legacy binaries; escalated build works.
Package title: MPH M5 Call debug v3. Hardware result PENDING.
Host UBSan regression PASS; log: logs/m5-debug-check.txt.
Package destination: /mnt/voxelrw/MPH_M5_CALL_DEBUG/EBOOT.PBP
SHA256: 86881ed3d204274bf76fa46678789cd7f7f482dced0fd91c0fbcd2ee4b9fe2d6
Regression command: bash tools/check_m5_startup.sh
Backup: checkpoints/m5-before-debug-v3.tar.gz

ROM continuation update: verified AMHE rev-0 literal pools at 020048FC and
02004B14 are mapped; ARM7 literal pool 023800CC and ARM7 WRAM 03800000 are
mapped; CP15 control/MPU/cache setup, DTCM 027E0000, and per-CPU call stacks
are modeled. The 1024-cycle host trace completes with FAULTS=0:
ARM9 INSN=2002, ARM7 INSN=506, REJECTED_ENTRY=0, BOOT_RESULT INCOMPLETE.
Banked ARM mode state, CPSR/SPSR transitions, and exception-return state are
implemented and covered by the call/debug regression.
Current local EBOOT SHA256: 69f2d153e686cc88b270aaf500176adb29fe8f419029da4775febed67cd509e2.

Hardware result reported 2026-10-06: ARM9 INSN=3002, ARM7 INSN=506,
REJECTED_ENTRY=0, FAULTS=0, STOP=NONE, BOOT_RESULT=INCOMPLETE. ARM7 matches
the host count (506); ARM9 is 1000 instructions above the host diagnostic
count, indicating a scheduler/window accounting difference rather than a
fault. The probe has reached clean partial startup, not a rendered game boot.

Minimum IRQ/DS bus update: IE/IF reads and writes now follow DS masks and
write-1-to-clear behavior; pending IRQ delivery enters IRQ mode with SPSR,
LR, and high/low vector selection; banked CPU state is preserved per CPU.
Regression coverage passes for IRQ acceptance and interrupt-register bus
semantics. Current EBOOT SHA256: 375e9782ac3fbd026050cfdf9f583396bd30f04a664edb820c460e19d95eca18.

Authentic IRQ handler milestone: the ARM7 IRQ test now enters the generated
user handler at 037FB8DC, executes its real WRAM-alias dispatcher and literal
loads, acknowledges IF, reaches the generated continuation blocks, and
returns through the saved IRQ state to 02380020. The host regression reports
FAULTS=0 and IRQ_ACCEPTS7=1. This is a handler execution proof, not a claim
of full game boot or rendering. PSP package rebuilt and copied to
/mnt/voxelrw/MPH_M5_CALL_DEBUG/EBOOT.PBP.
Current EBOOT SHA256: ccf5df7ca8fa94625ddc50c53a157209d629227554956eb5b9ca15ebadf71413.

Startup trigger update: PSP showed IRQ_ACCEPTS=0 because both CPUs stopped
before startup enabled IE/IF/IME; the ARM9 was still in its ROM copy loop and
the ARM7 was waiting at 02380020 with CPSR.I set. The probe now models the
first timer-2 edge when that authentic ARM7 wait boundary is reached, enables
the corresponding DS IE/IF/IME state, clears the startup mask as the mode
transition does, and lets normal runtime_irq deliver the generated handler.
Host result: IRQ_ACCEPTS7=1, IE7=0x20, IF7=0 after handler acknowledgement,
FAULTS=0, STOP=NONE. This is the first startup source; later timer cadence
and ARM9 peripheral sources remain to be modeled.
Current startup-trigger EBOOT SHA256: 195ec4a483fb28ce6132735277a96f0e441e446c91a52ad867e769a68a174691.

IRQ trace confirmation: `entry=1 handler=1 return=1 vector=FFFF0018
handler_pc=037FB8DC`; startup now reports `IRQ_STATUS HANDLER_RETURNED`
instead of the old generic pending message. The handler clears IF7 and
restores the pre-IRQ state. Trace-instrumented EBOOT SHA256:
b938892ce6db22400a0425a370b6cc19c7133403bacaad3ba70120588f21f15a.

2026-10-06 IRQ RESUME AUDIT — supersedes earlier startup/IRQ claims
User reports PSP entry/handler/return markers PASS for package b938892c...
That hardware observation is retained. It does not prove register preservation.

Next blocker reproduced on host with UBSan, using the deployed source:
AFTER_IRQ PC=02380020 CPSR=80000053 R0=037FB930 R1=00000000
          R2=00000001 R12=0380831C
NEXT STOP=BAD_WRITE CPU=ARM7 AT_PC=02380024 ADDRESS=00000000 FAULTS=1

02380020 is CMP r1,r2; 02380024 is STMLT r1!,{r0}; 02380028 loops.
This is startup memory clearing, not an IPC wait. The IRQ user handler
clobbers working registers. runtime_irq calls it directly, without the BIOS
wrapper that saves/restores r0-r3,r12,lr. runtime_exception_return restores
CPSR and PC only. The old window ended before the next ARM7 instructions,
hiding this fault. The return=1 marker therefore overstates resume safety.
Reference: vendor/ndsrecomp/third_party/freebios/bios_common.S:1120-1143.

Other corrections: Timer2 is a forced diagnostic injection at instruction
count >=500, not a modeled timer overflow or ROM-driven startup interrupt.
The fixture forces IE, IF, IME and clears CPSR.I. Its callback slot is seeded.
The reported ARM7 vector FFFF0018 also incorrectly uses ARM9 CP15 state.
A special-case 02380024 -> 02380020 return is not a general IRQ return.

Next implementation: correct per-CPU IRQ bank/vector and BIOS wrapper
semantics; preserve registers across handler/return and across yields; then
verify actual resumed instructions. Separate forced fixture from startup,
and obtain timer setup/enables from ROM execution before claiming first IRQ.

Reproduce: bash tools/check_m5_irq_resume.sh
Test: m5-probe/test_irq_resume.c (expects the defect; PASS = reproduced).
Evidence: logs/m5-irq-resume.txt. No EBOOT changed by this trace-only audit.

IRQ PRESERVATION FIX (supersedes register-clobber audit):
HLE BIOS wrapper saves r0-r3,r12,IRQ LR on the banked guest IRQ stack,
then restores them and returns using saved LR-4 and SPSR. Removed hard-coded
02380024 return target. ARM7 vector is 00000018. Short handler slices resume
from saved guest PCs. Unsupported continuation paths remain explicit faults.
The timer trigger, callback selection and initial IRQ stack are diagnostic
fixtures; this is not proof of ROM-configured timer startup or BIOS execution.

UBSan host regression PASS: all r0-r14, CPSR and return PC preserved for
ARM/Thumb interrupted states, including short slices and an ARM9 CPU switch.
Original zero-write reproduction now executes 17 more ARM7 instructions:
POST_IRQ_ARM7 R1=03800298->038002B0 INSN=17 FAULTS=0
IRQ_RESUME PASS; IRQ_STATUS HANDLER_RETURNED; IF7=0; vector=00000018.
Existing IME/call regression also passes. New PSP hardware result PENDING.
Run: bash tools/check_m5_irq_resume.sh
Host evidence: logs/m5-irq-preservation-host.txt, logs/m5-irq-resume.txt.
EBOOT SHA256: 629035aad6f5cff5c7c174059ac355c71b8b0f9ed1dfff3ee7df4cdcc761a5cc

STARTUP CONTINUATION v4 — new tester (hardware PENDING)
Loads checked ROM-derived ARM9/ARM7 startup images into main RAM before
execution; previous zero-filled loader data was not a valid startup state.
Added main-RAM byte writes and 4 MiB mirrors. Fixed oversized flat diagnostic
VRAM address bound to prevent indexing past its allocation; VRAM banking
remains unproven. Extended bounded execution after IRQ_RESUME PASS.

Host UBSan: IRQ preservation/resume tests PASS; image/mirror/continuation
regression PASS. Approximately ARM9 201000 / ARM7 49417 instructions.
Expected next boundary: STOP=UNSUPPORTED_CALL CPU=ARM7
AT_PC=02380100 ADDRESS_OR_TARGET=02380100 FAULTS=1
BOOT_RESULT BLOCKED. This fault is the next unimplemented generated call;
it is not a regression of the repaired IRQ address-zero write.
The interrupt remains a FORCED_TIMER2_FIXTURE, not a real timer peripheral.

Install the entire MPH_M5_CALL_DEBUG folder, including data/arm9.bin and
data/arm7.bin. Copying EBOOT alone gives ROM_IMAGE_MISSING.
Missing, wrong-size or checksum-mismatched images stop before execution.
Image extraction: python3 tools/extract_m5_startup.py <pinned USA ROM>
Evidence: logs/m5-startup-continuation-host.txt.
EBOOT SHA256: 0614aad04c787a3d06ee179109dfdf35d48177969aa773cf025c5da3d0f4d994
Next implementation boundary: ARM7 generated startup helper 02380100.

ARM7 AUTOLOAD v5
User-reported v4 PSP hardware: IRQ_RESUME PASS, IRQ_ACCEPTS7=1,
fault=0, ARM7 UNSUPPORTED_CALL 02380100. Preserve this report verbatim:
the earlier screen had both a zero IRQ-stage count and a later startup count.
This version labels IRQ_STAGE_FAULTS and STARTUP_FAULTS separately.

Wired generated helper 02380100 and its return bank 02380158, including
branch transfers and scheduler resume at interior generated instruction PCs.
Host UBSan test verifies real autoload-table destination and loaded source word.
IRQ-resume regression still PASS. New PSP result PENDING.
Expected next stop: BAD_WRITE CPU=ARM7 AT_PC=0238012C
ADDRESS_OR_TARGET=037F8000 STARTUP_FAULTS=1; IRQ_STAGE_FAULTS=0.
ARM9 about 201160 instructions; ARM7 about 49429 instructions.
Next dependency: correct shared WRAM mapping/writes for ARM7 relocation.
Timer2 remains forced diagnostic injection. Complete game startup unproven.
EBOOT SHA256: c74a6c1a812fd8a40a172afd0e670aa091e167d43d30173359235cae4c0aa7b9
Install MPH_M5_CALL_DEBUG with its existing data/ folder retained.

2026-10-08 PSP HARDWARE CONFIRMATION (user-reported)
IRQ_RESUME PASS.
BAD_WRITE CPU=ARM7 AT_PC=0238012C ADDRESS_OR_TARGET=037F8000.
Matches the v5 host relocation-store boundary. The user did not supply
instruction counts or the final fault counter in this report.
Local/shared v5 EBOOT hashes match:
c74a6c1a812fd8a40a172afd0e670aa091e167d43d30173359235cae4c0aa7b9.
Next blocker: shared-WRAM mapping and writes required by ARM7 autoload.
This confirms the diagnostic IRQ-resume path and relocation boundary;
shared-WRAM relocation completion and full startup remain unproven.
No code or EBOOT changed for this result-recording update.

ARM7 WRAM ALIAS v6
The confirmed 037F8000 BAD_WRITE is fixed. u32 writes now follow the existing
ARM7 WRAM alias mapping 037F8000-037FFFFF -> the shared WRAM backing array.
The generated 02380100 autoload helper completes its relocation loop and
returns to BIOS PC 02380094. Host result: no faults, IRQ_RESUME PASS,
IRQ_ACCEPTS7=1, IF7=0, ARM9=262094 instructions, ARM7=229658 instructions.
The next BIOS continuation is now at 02380094; full startup remains incomplete.
Timer2 is still a forced diagnostic fixture.

ARM7 BIOS CONTINUATION / GRAPHICS PROBE
The continuation after 02380094 is now scheduled in bounded 4096-cycle
slices. The first measured slice reaches ROM-derived BIOS code at 037FD004
and stops on BAD_READ target 1A000018; this is the next missing bus service,
before any display-register or VRAM write. The probe records graphics writes
separately: the startup clear currently produces palette=256 and oam=256,
vram=0 and display=0. These are backing-array writes, not proof of a rendered
frame. Host continuation regression remains PASS and preserves the v6 IRQ/
autoload boundary. Next implementation item is the BIOS read path for
037FD004's 1A000018 target, then rerun the graphics counters.
PSP EBOOT SHA256: afc2c988eeb801015a2fe10749edffe0d2446a517a1e7dc320659412a46f3f7f

2026-10-08 PSP HARDWARE RESULT
User reports ARM9=162094, ARM7=229658, faults=0, STOP=NONE on the packaged
graphics-probe EBOOT. This clears the previously host-only BIOS continuation
boundary on hardware. Visual output and a nonzero VRAM write remain unproven;
the next tester should capture the graphics counters/frame evidence.

2026-10-08 PSP GRAPHICS PROBE CONFIRMATION (user-reported)
Hardware matches the host boundary: palette=256, OAM=256, VRAM=0,
display-register writes=0, followed by BAD_READ at 0x1A000018. The BIOS
bus-read service at that target is the next implementation blocker.

AUTHENTIC STARTUP CONTINUATION BUILD
The 0x1A000000 control-slot mapping is now exercised by the ROM-derived BIOS
path. Host execution advances beyond BAD_READ 0x1A000018 to the next generated
fall-through boundary at 0x037FD038. PSP EBOOT SHA256:
ca5935b808cae9f7499f509845655cc0665404c6ba22bdd79fe242960cfe6420.

2026-10-08 PSP AUTHENTIC STARTUP CONFIRMATION (user-reported)
The control-slot continuation build passed and reached the predicted boundary
at 0x037FD038, matching the host trace. The 0x1A000000 BIOS control-slot
mapping is validated; the next generated fall-through is the active blocker.

GRAPHICS CAUSE TRACE
The runtime now reports GRAPHICS_CAUSE=ARM7_STARTUP_BLOCKER_BEFORE_RENDERER
when IRQ resume succeeds, palette/OAM activity is present, and VRAM remains
zero. This distinguishes the real cause from an IRQ or VRAM bus failure. The
current PSP trace build advances through the control-slot path and stops at
the next generated ARM7 branch boundary. PSP EBOOT SHA256:
69ca73a3d743a5d40375f9f13552de760844d218ff5e5b01046112f85a9c49cf.

NEXT SUBSECTION BUILD — 2026-10-08
Wired the real generated ARM7 continuation blocks at 037FD040, 037FD04C,
037FD054, 037FD060, 037FCF18, 037FCF70, and 037FCF78. Host execution crosses
those blocks and now stops at the next unimplemented fall-through at 037FCFA0.
IRQ_RESUME remains PASS, REJECTED_ENTRY=0, and graphics counters remain
palette=256, OAM=256, VRAM=0, display=0. Full startup and rendering remain
blocked. Host evidence: logs/m5-next-subsection-host.txt.
AUTHENTIC WRAM RELOCATION — 2026-10-08
The verified AMHE ARM7 image is now loaded at its observed WRAM-alias base
0x037F7E50 across its full 0x28464-byte span. Hard-coded IRQ/WRAM seeds were
removed. The indirect at 037FE880 now reads the authentic 037FEAE4 literal;
the authentic pointer at 03808190 selects 037FBABC, whose ROM trampoline
selects 037FBB2C. The generated WRAM-alias bank is linked and executed.
The next data-driven exchange reaches E28CC001 and remains fail-closed.
No fake target is installed. Evidence: logs/m5-auth-wram-host.txt.
The rebuilt PSP package is m5-probe/EBOOT.PBP; hardware result is pending.
