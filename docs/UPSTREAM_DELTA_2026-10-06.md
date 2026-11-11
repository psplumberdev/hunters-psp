# Upstream delta audit — 2026-10-06

This is the M0 implementation gate for the PSP port. The verified local
baseline is `ndsrecomp` `74efebb5a462e11f2e7eb42f54037d81fa056243` and
`MetroidPrimeHuntersRecomp` `9c2d1e00d67968ccbd7eb9f9979d16589401f597`,
with the two patches listed in `sources.lock.json`. A live GitHub ref could
not be resolved in this build environment, so “current upstream” below means
the upstream interfaces present in the pinned checkout; a ref refresh is a
separate, reproducible audit step.

| Subsystem | Our pinned version | Current upstream / Android port | Difference | PSP action | Reuse / backport / rewrite / omit | Risk |
|---|---|---|---|---|---|---|
| ARM9 generated ABI | Hunters generated banks at pinned commit | `arm-recomp-core` ARM9 ABI | PSP probe previously passed PC=0 and executed nothing | Preserve ABI; require valid PC/LR/SP and instruction counters | reuse | high |
| ARM7 generated ABI | No real ARM7 PSP entry yet | ARM7TDMI generated ABI | Synthetic payload only | Add one real generated ARM7 entry after M1 | reuse | high |
| CPU state | PSP probe-local state | upstream ARM9/ARM7 state and CP15 | Probe state is incomplete | Port state fields required by generated helpers | backport | high |
| dispatch | probe direct calls | native banks, RAM/live overlay lookup, interpreter fallback | No genuine lookup on PSP | Port provenance-aware dispatch and rejection counters | backport | high |
| interpreter | absent from PSP probe | bounded ARM fallback in runtime | PSP has no fallback for copied code | Port correctness-first fallback; no JIT | backport | high |
| live shards | absent | upstream live overlay/shard system | copied/decompressed code unsupported | Add after static bank dispatch | backport | high |
| scheduler | synthetic dual harness | MelonDS-aligned event scheduler | Harness has no real device events | Wrap upstream timestamp/event semantics | backport | high |
| main RAM | probe-owned small buffers | DS bus main RAM map | no full DS map | Implement bounded 32 MiB-safe map | rewrite | high |
| WRAM | synthetic shared word | shared/ARM7 WRAM rules | no contention/ownership model | Port ownership and timing rules | backport | high |
| TCM | absent | ARM9 ITCM/DTCM | generated code may depend on TCM | Implement mapped TCM before real boot | backport | high |
| CP15 | absent | ARM9 CP15/MPU/cache/TCM state | ARM9 helpers can fault or misbehave | Port required registers and helpers | backport | high |
| IPC | synthetic round trip | FIFO/IPCSYNC and IRQ behavior | no authentic FIFO | Port upstream IPC and counters | backport | high |
| IRQ | absent | pending/enable/master-enable and wakeup | no interrupt delivery | Port before real scheduler boot | backport | high |
| timers | synthetic clock only | independent/cascade timer events | no device timing | Reuse event semantics and counters | backport | high |
| DMA | absent | transfer triggers, timing, completion IRQ | no bus transfers | Port minimal channels first | backport | high |
| cartridge | full-ROM desktop assumption | DS cartridge interface | 64 MiB duplicate is unsafe on PSP-1000 | Bounded sector/page cache | rewrite | high |
| firmware | absent | firmware state/user settings | boot dependencies unknown | Port direct-boot-required subset | backport | medium |
| SPI | absent | firmware/touch/RTC SPI devices | ARM7 support incomplete | Port deterministic device stubs then real devices | backport | medium |
| touch | absent | desktop/Android touch remapping | PSP input not connected | Keep DS coordinates; add scripted input first | rewrite | medium |
| RTC | absent | runtime RTC model | time source differs | deterministic host/guest RTC adapter | rewrite | low |
| GPU2D | synthetic framebuffer only | DS 2D engine model | no authentic registers/output | Port guest model before presentation | backport | high |
| GPU3D | absent | DS 3D engine/runtime | no 3D path | defer until CPU/bus boot is stable | backport | high |
| framebuffer presentation | synthetic PSP pixels | desktop/Android presentation | no guest frame yet | Convert one authentic DS framebuffer to PSP | rewrite | high |
| SPU | absent | upstream SPU model | audio not needed for first frame | Preserve registers; discard samples initially | omit initially | medium |
| host audio | absent | desktop/Android audio backends | PSP mixer work not started | defer until stable frame | omit initially | low |
| input | absent | Prime remapping and Android adaptations | PSP mapping unspecified | deterministic buttons, then virtual touch | rewrite | medium |
| filesystem | PSP probe assets only | ROM/save/config paths | desktop paths do not apply | PSP path adapter and bounded I/O | rewrite | medium |
| threading | single PSP thread | desktop runner may use host facilities | PSP scheduling assumptions differ | keep one machine thread initially | rewrite | medium |
| networking | absent | Wi-Fi/network savestate guards | not needed for local boot | omit until post-frame milestones | omit | low |
| diagnostics | text counters in probes | upstream diagnostics/profile reports | schemas differ | retain explicit pass predicates and counters | backport | high |
| coverage capture | absent on PSP | upstream dispatch/PC coverage | no fallback guidance | add compact counters/ring buffer | backport | medium |
| bank generation | host-generated C banks | pinned recompiler output | PSP compiler is a second ABI boundary | freeze generated sources and build metadata | reuse | high |
| bank registration | probe object list | upstream title/bank manifests | address-only identity is unsafe | port title/provenance registration | backport | high |
| ROM loading/cache | full-vector desktop path | upstream cartridge/cache interfaces | PSP-1000 RAM pressure | bounded cache; never duplicate full ROM | rewrite | high |
| build/toolchain | PSP GCC/minPSPW | desktop C++20 and Android toolchains | runtime/library assumptions differ | isolate C-compatible PSP runtime and reproducible SDK | rewrite | high |

## Gate and next actions

M0 is complete only when the corrected `MPH_ENTRY_AUDIT` and synthetic
`MPH_DUAL_CPU_TEST` sources, logs, and EBOOTs remain archived and hashed.
The next implementation gate is M1: dispatch one real Hunters ARM9 generated
block with a valid guest PC, controlled DS memory, nonzero instruction count,
an expected state change, and zero runtime faults. A booting EBOOT or printed
text is not evidence of generated-code execution.

Evidence preserved by M0:

* `probe/ENTRY_AUDIT_README.txt`, `logs/probe-entry-host.txt`, and
  `logs/probe-entry-package.json`;
* `dual-probe/README.txt`, `logs/dual-host.txt`, and
  `logs/dual-generation.txt`;
* PSP packages staged as `/mnt/voxelrw/MPH_ENTRY_AUDIT/EBOOT.PBP` and
  `/mnt/voxelrw/MPH_DUAL_CPU_TEST/EBOOT.PBP`.

