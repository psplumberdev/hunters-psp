MPH DUAL CPU TEST v1

This EBOOT is a synthetic ARM9/ARM7 scheduler and IPC test. It contains no
Hunters game code and does not claim game boot or graphics.

The ARM9 fixture increments shared RAM 41 -> 42, sends 42 through a modeled
IPC FIFO, and waits for ARM7. The ARM7 fixture receives 42, increments it to
43, stores 43 in shared RAM, and sends 43 back. The tester checks both CPU
register state, stacks, instruction counts, FIFO order/full/empty guards,
interrupt-pending flags, and a scheduled event.

Scheduler fields follow the MelonDS shape: ARM9Timestamp/Target,
ARM7Timestamp/Target, SysTimestamp, CurCPU, and a frame target. The test uses
ARM9 clock shift 1, so its completed window is ARM9=256, ARM7=128,
SysTimestamp=128. The timing costs are intentionally approximate; IRQ handler
execution is not modeled.

Expected PSP output:
ARM9 INSN=61 WRITES=2 SLICES=5
ARM7 INSN=8 WRITES=1 SLICES=3
ARM9Timestamp=256 ARM9Target=256
ARM7Timestamp=128 ARM7Target=128
SysTimestamp=128 FrameTarget=128
EXECUTION PASS  CPU_STATE PASS
IPC_ROUNDTRIP PASS  41 -> 42 -> 43
CLOCKS PASS  EVENT PASS  FIFO_GUARDS PASS
FAULTS=0 FIRST=NONE @00000000
DUAL_RESULT PASS

Host test and negative fault injections are repeatable with:
bash tools/check_dual_probe.sh

The test must also reject --skip-arm7, --bad-pc, and --bad-clock on host. The
PSP build is a foundation test only; it does not validate the real game.
