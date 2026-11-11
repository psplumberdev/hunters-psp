# ARM7 reference and reuse decision

User direction: use DSVita and HuntersRecomp to reduce independent runtime
reimplementation, especially ARM7. This is the reference strategy for further
ARM7 work; no HLE implementation or hardware pass is claimed here.

## Pinned evidence

DSVita reference checkout: `references/DSVita`, commit
`ae36f93a231751c4b0ef2f6672d50e93a3a91dca`.
Source: https://github.com/Grarak/DSVita

`src/game_info.rs` explicitly associates Metroid Prime Hunters (game-code
prefix 0x484D41, AMH) with `HLE_WIDESCREEN`, whose ARM7 mode is `Arm7Emu::Hle`.
This is title-specific evidence supporting investigation of HLE. It does not
establish correctness or performance of a PSP adaptation.

The README distinguishes Hle, SoundHle and AccurateLle, and recommends the
more accurate modes for failures. Retain our real ARM7 diagnostic execution
path for comparisons while evaluating a separate HLE path.

HuntersRecomp/ndsrecomp remain the primary sources for generated game code,
direct boot state, runtime ABI, dispatch and a reference Hunters execution.
Their existing local pins remain recorded in `sources.lock.json`; the DSVita
checkout does not replace or update them.

## Concrete implementation map

| Need | DSVita source under src/core | PSP integration |
| --- | --- | --- |
| ARM7 startup service handshake | hle/arm7_hle.rs: arm7_hle_ipc_sync | Add an explicit HLE backend to IPCSYNC; reproduce replies and shared-memory initialization with trace checks |
| Service request decoding | hle/arm7_hle.rs: IpcFifoMessage, arm7_hle_ipc_recv | Decode 5-bit tag, error bit, 26-bit payload; preserve request/reply ordering and reject unimplemented requests |
| FIFO control and IRQ transitions | ipc.rs | Compare against m5-probe/main.c FIFO handling before attaching service handlers |
| Firmware/settings | hle/firmware_hle.rs | Adapt guest-memory reads/writes and cartridge access to bounded PSP storage |
| Touch and buttons | hle/touchscreen_hle.rs; arm7_hle_on_scanline/on_frame | Preserve guest-visible updates and timing even when only one DS screen is displayed |
| RTC, power, microphone | hle/rtc_hle.rs, power_manager_hle.rs, mic_hle.rs | Implement the protocol used by Hunters; preserve acknowledgments and callbacks |
| Sound service | hle/sound_hle.rs, sound_nitro.rs | Keep completion/timing behavior even before PSP audio output is enabled |
| Cartridge and wireless services | hle/cart_hle.rs, wifi_hle.rs | Trace actual startup requests; do not acknowledge unsupported commands as success |
| Event deadlines and interrupt wakeup | cycle_manager.rs, timers.rs, cpu_regs.rs | Cross-check ndsrecomp scheduler and our timestamp/IRQ model |

HLE replaces execution of ARM7 service code with native service handlers. It
does not mean deleting ARM7-visible shared state, IPC, interrupt effects or
timed callbacks. DSVita's IPC HLE path also contains compatibility behavior;
do not mistake every HLE register value for a hardware specification.

## Next implementation gate

1. Capture HuntersRecomp startup IPCSYNC/FIFO requests, replies and shared
   state using the supported USA revision-0 input.
2. Add a selectable ARM7 HLE backend behind our bus interfaces, beginning
   with the startup handshake and the service requests actually observed.
3. Compare the same request sequence against pinned DSVita handlers and the
   real ARM7 path. Verify FIFO interrupt transitions and timed callbacks.
4. Measure linked size and PSP frame cost before expanding HLE coverage.

Port behavior and suitable algorithms into the PSP-compatible runtime;
DSVita's Rust build, ARM machine-code emitters and Vita graphics backend
cannot be dropped into our MIPS PSP executable. Preserve upstream attribution
and license material for any adapted code (DSVita is GPL-3.0).

## Separate launch blocker

The current packaged v10 executable needs 29,782,052 bytes of ELF load memory
and has no MEMSIZE request. v11 source edits add PSP_LARGE_MEMORY=1 and check
the actual packaged SFO. Six memory/SFO regression tests pass. Rebuilding was
interrupted at the legacy-tool execution permission prompt; the existing ZIP
and EBOOT are still v10. Do not present them as the launch repair.

Update: v11 was subsequently built and package-validated. See
M5_LAUNCH_2026-10-13.md for final hashes and fresh host results; the earlier
ARM9 boundary below was from a stale saved trace. Current host startup stops
at ARM7 target 027E8B50.

ARM7 HLE may reduce future code size and execution cost, but cannot by itself
fix a PSP loader failure before guest execution. Also, the current host
startup stop is an ARM9 missing dependency at 020663C4, which ARM7 HLE does
not supply.
