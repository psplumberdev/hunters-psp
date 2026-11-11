MPH ENTRY AUDIT v1

The old four-entry probes called generated code with PC=0. The generated entry
guard returned without executing any guest instructions. PASS was printed
unconditionally. Those old execution claims are invalid.

Install this folder as ms0:/PSP/GAME/MPH_ENTRY_AUDIT/ and run EBOOT.PBP.
The Metroid-style icon is retained; title is MPH entry audit v1.

Expected output:
OLD_A PC=0 INSN=0 WRITES=0 REJECTED
OLD_B PC=0 INSN=0 WRITES=0 REJECTED
OLD_C PC=0 INSN=0 WRITES=0 REJECTED
OLD_D PC=0 INSN=0 WRITES=0 REJECTED
ENTRY=02104AA0 INSN=4 WRITES=1
RAM 41 -> 42 FAULTS=0 EXECUTION_PASS
MISSING_LINK_GUARD OK
MEMORY_BOUNDS_GUARD OK
AUDIT_RESULT PASS

The first four lines intentionally demonstrate the original bug. The next
two lines check a real generated four-instruction block with supplied test
operands. They do not execute Hunters startup or generate game graphics.
The remaining lines verify that missing links and invalid memory fail closed.

Text stays visible. Copy mph_execution.log from this folder back after the
run, or report ENTRY, RAM and AUDIT_RESULT. LOG WRITE_FAILED means the text
could not be saved; the on-screen result still applies.

Host execution and PSP compilation/package checks passed. PSP hardware result
is pending. No synthetic image or fake graphics progress is claimed.
EBOOT SHA-256:
3a60358261dc7143229b39c7df14c86e2c4a2baefe387b55cf10c4ca66f48e94
