# DS to PSP: findings from the Hunters recompilation (V22-V64)

What we learned moving a Nintendo DS game (ARM9 + ARM7, two screens, DS 3D engine)
to the PSP (Allegrex MIPS at 333 MHz, GE), by static recompilation plus a thin
hardware layer. Dates are December 2026. No ROM data is in this repository:
every ROM-derived file is regenerated locally.

## Where it stands

| Build | Change | PSP hardware result |
|-------|--------|---------------------|
| V43 | first sound | ~0.6 DS fps |
| V49 | DMA stalls the CPU (rooms appear) | 2.1 DS fps |
| V60 | HBlank IRQ stride 32 | ~12 fps in light scenes |
| V61 | precompiled interpreter hot spots, cache-aware link order | 5.3-17 fps by scene |
| V63 | smaller generated code (-19% text) | mean 9.9, min 6.2 fps |
| V64 | GE draws while the CPU runs, inline IRQ helpers | not tested yet |

"fps" here counts DS frames. The game draws 3D every second DS frame.
The goal is 25.

## Correctness findings

- **Immediate DMA must stall the CPU.** Hunters starts the next 118-word GX-FIFO
  DMA chunk without waiting. If DMA runs alongside the CPU, chunks are lost, the
  FIFO stream loses sync and rooms vanish. A mode-0 DMA now runs to completion
  when it starts, as melonDS does. A non-zero count of unknown GX3D commands
  means the FIFO lost sync.
- **"The PSP matches the PC" does not prove correctness.** Always compare
  against melonDS. We run melonDS with savestates and scripted input as the
  reference.
- **Real CPU halt matters.** ARM9 CP15 c7,c0,4 and ARM7 SWI 06 were no-ops, so
  both CPUs spun in the idle loop. Implementing halt cut the title screen from
  ~970k to ~109k guest instructions per frame, with identical screens.
- **Lean code has to poll for a yield at every body entry,** mid-body entries
  included. Otherwise idle loops that cross bodies recurse until the stack
  overflows.
- **Scheduling slice size is load-bearing.** 512 works. 1024 and 2048 break the
  gunship landing (a separate cross-CPU ordering bug, still open).
- **The PSP kernel reuses GE list IDs.** Wait for a list before reusing its ID.
  Gameplay was the first content that swaps twice per VBlank and exposed this.
- **Clip matrix:** never mark it stale on MTX_MODE/PUSH/STORE, because the game
  sends a mode change before almost every matrix op.
- **PSP size limit:** a 32.7 MB EBOOT / 38.5 MB load gave a black screen.
  Removing duplicate generated bodies (1666 of 2391) fixed it.

## Speed findings

- **Measure before quoting.** A Unicorn-based PSP simulator
  (`tools/bench/pspbench.c`) runs the real ELF and counts instructions plus
  I/D-cache misses per DS frame. A number counts only if the run reached its
  target frame. An early "win" was a program that had stopped.
- **HBlank interrupts were the late-game slowdown.** From the scan-visor
  tutorial on, the game enables an HBlank IRQ for a per-line brightness wave:
  258 IRQs per frame, each waking a thread with two context switches. That was
  about a third of the frame. Raising it only every 32nd line (the renderer
  samples once per frame) gave identical snapshots and cut the bench from 102M
  to 42M cycles per frame.
- **Generated code size is now the main CPU cost.** The translation produced
  30-150 bytes of MIPS per ARM instruction, and almost every executed line
  missed the 16 KB I-cache. Fused call and return helpers, memory-access
  helpers and literal-pool constants folded into symbols took text from 11.2 MB
  to 9.1 MB. Another 4-7% came from a cache-aware link order (`tools/bench/layopt.c`:
  block traces, Pettis-Hansen ordering, then local search over a cache
  simulation).
- **The interpreter fallback is expensive per entry** (~14 PSP instructions
  just to enter). Precompiling the PCs the interpreter hits (the "m5x" bank,
  built from real play logs) paid off more than tuning the interpreter.
- **The CPU and the GE were serialized.** Waiting for the GE at VBlank cost
  ~56 ms per 3D frame in heavy scenes, about 20% of the time. V64 ends each list
  with a fence pixel and waits only when it must reuse a buffer. The simulator
  cannot model this overlap, so only a hardware log will show the gain.
- **The DS does not filter textures.** GU_NEAREST is more faithful than linear
  and is cheaper. Textures are also stored swizzled for the GE.
- **Things that were exact but not faster:** a painter-style compositor (the
  per-pixel early exit wins on the PSP); folding call-site checks into a shared
  block (GCC had already merged them).
- **Single-screen view** (one DS screen at native 256x192, R toggles) saved
  almost nothing by itself, because the cost is display capture, not the pixel
  count.

## Method

1. Every change is verified on the PC host first: RAM, DTCM and screen
   snapshots must be byte-identical on fixed input routes (first-room walk,
   gunship landing, scan visor).
2. PPSSPP headless with the `autotest.txt` unattended mode checks the GE output
   against the previous build, screen dump by screen dump.
3. The Unicorn bench estimates PSP cycles per DS frame.
4. Only then does a build go to real hardware for a log. Hardware rounds are
   slow, so each one batches several verified changes.

Fast mode holds the approved shortcuts (lean code, direct RAM, GE 2D/3D, native
sound, HLE BIOS). Exact mode stays the reference. Frame skipping is deliberately
not used.

## Next levers

- CPU: hot generated OS functions (three at ~2% each), the remaining I-cache
  misses (~29% of the estimate), the per-function prologue and resume switch.
- GE: fewer state changes and matrix loads (~130 per 3D frame), textures in VRAM.
- Open bug: slices above 512 break the gunship landing.

Detailed build-by-build notes: `docs/CHATGPT_HANDOFF_2026-12-23.md`.
