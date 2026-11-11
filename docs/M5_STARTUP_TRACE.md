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

Earlier progress notes (superseded where corrected above):

# M5 startup trace boundary

The pinned generated tree contains authentic direct entries:

* ARM9 `0x02004800`, `mph_arm9_entry`, in `generated/recomp/mph_arm9_00.c`;
* ARM7 `0x02380000`, `mph_arm7_entry`, in `generated/recomp/mph_arm7_00.c`.

Linking these banks against the M3 shim exposes the real next ABI surface:
ARM9 SWI and dispatch, CP15/coprocessor reads and writes, ARM7 banked-register
reads, SPSR writes, exception return, and SBC flags. These helpers are outside
the intentionally small M1–M4 shim. No isolated entry call is being labeled a
game boot.

M5 must port those helpers against the upstream runtime, initialize authentic
DS state, and then report boot stage, both PCs, native/interpreter dispatch,
IPC/IRQ/DMA counts, bus faults, and free RAM. VRAM remains a later presentation
gate.

## 2026-10-06 call and CP15 boundary

The `0x02004A5C` static call now dispatches to the authentic generated
`mph_arm9_afunc_02004A58` bank. Its CP15 c1 read/write and related selectors
follow `runner/src/cp15.cpp`, and the scheduler resumes the bank at its live PC
after a bounded slice. The host trace consequently advances to the first
unmapped literal read:

```
ARM9 PC=02004A64 INSN=5 DISPATCH=2
STOP=BAD_READ CPU=ARM9
AT_PC=02004A60 ADDRESS_OR_TARGET=02004B14
BOOT_RESULT BLOCKED
```

This is a real ROM-backed bus dependency. The next implementation step is to
map the extracted Hunters ROM/literal bytes and continue tracing; no value is
invented for the missing read.

The first compiled trace reaches the ARM9 direct entry for two instructions and
stops at `BAD_WRITE @ 0x04000208`, the DS interrupt/IME control boundary. The
ARM7 entry has not run in that trace because the scheduler stops on this fault.

M5 IME FIX v2 (2026-10-06)
Original M5 hardware failure acknowledged from /mnt/voxelrw/README_CODEX.txt.
Generated instruction 02004804 stores 04000000 to 04000208. The note's
00400208 transcription differs; source and host establish 04000208.
Implemented per-CPU IME bit-0 mask/readback and IRQ pending recomputation,
clearing the fast deadline as pinned runner/src/io.cpp does. IRQ exception
handlers are still unsupported and fail closed. Other startup helpers remain
incomplete; their previous link stubs were not implementations.
Removed M4 fixture expectations and hard-coded rejected-entry text from M5.
UBSan host checks pass for IME widths, masking, CPU isolation, pending state,
wrong address rejection, and both authentic startup entries crossing IME.
Combined trace: ARM9 INSN=3, IME writes=1, rejected entries=0, then
UNSUPPORTED_CALL at 02004A5C. ARM7 is not dispatched after the ARM9 fault.
Isolated ARM7 diagnostic reaches BAD_READ at 023800CC (ROM literal).
Repeat: bash tools/check_m5_startup.sh
Next work: native call dispatch and proper ROM-backed bus/startup state.
PSP package: /mnt/voxelrw/MPH_M5_IME_FIX/EBOOT.PBP
SHA256 a2e2e08fd46daadf2b6efd883e8b99224ee2e6fbba681ea999a811bc4363289e
PSP build/copy verified; new hardware result PENDING. Boot remains BLOCKED.
Original M5 preserved in checkpoints/m5-before-ime-fix.tar.gz and shared folder.
Scope correction: M4 used controlled shared main RAM (02000100), not hardware
WRAM bank mapping or an authentic startup handshake. Reported device passes
remain valid for those diagnostic blocks only. The VRAM alias probe also does
not establish DS VRAM banking or game rendering.
