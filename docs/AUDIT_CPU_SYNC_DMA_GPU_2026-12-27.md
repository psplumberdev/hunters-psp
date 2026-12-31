# Audit: guest CPU execution, synchronisation, slow fallback, DMA, GPU (2026-12-27)

Evidence: V48B hardware log (build/owner-logs/V48B-hardware-mph_m5.log), host runs
build/v48/runH (PSP code tables, owner's taps replayed), build/v48/sl1024 and sl2048,
melonDS reference (build/melon-room). Ranked by expected payoff; estimates are marked.

## 1. Slow fallback (interpreter), ranked

On hardware after frame ~9282 the fallback ran ~31,000 entries and ~440,000 instructions
per 15 s window, i.e. about 14 instructions per entry. The work is small; each entry is
expensive (dispatch miss -> unwind every C frame -> run_cpu -> m5_interp_exec -> decode).

| Rank | Code (ARM9) | Evidence | Fix |
|---|---|---|---|
| 1 | Main binary 020A1xxx-020A4xxx, 02047xxx, 02058xxx, 02059xxx, 02073xxx, 02055xxx | hardware: first seen 9282-9447 (after scan-visor taps); host with full tables does not interpret them | They were trimmed from the PSP set (startup_banks 1989 entries vs 3767 on host). Add back these entries (+closure). |
| 2 | Overlay 3/8 window 0212Exxx-02131xxx | hardware: 208 entry PCs, first at 9282-9288 | Precompile (m5x) for the resident overlay, byte-guarded. |
| 3 | Overlay 0/1/2 window 02108xxx-02116xxx | hardware: first at 9010-9028 (after Morph Ball toggle) | m5x round with these addresses. |
| 4 | 02103D40-0210495C (first room) | host: 19,500 entries, 131k insns over 2,400 frames; 02104954 alone 10,612 entries x 3 insns | Same overlay-window issue; one small loop dominates entries. |

Room left for more code: load 35.7 MB of ~38.5 MB (about 2.8 MB). Rank 1 is the cheapest:
the code already exists on host.

Fallback clean-ups (cheap):
- m5_interp_exec scans the whole seen-PC list (up to 1024) linearly on every entry, even
  after logging is full. Use a small hash set, or stop scanning once full.
- report() fflush()es every line to the memory stick; INTERP_ENTRY lines are synchronous
  writes in the middle of gameplay. Buffer the log, flush on pause/exit.
- Cache "no body here" per PC so a miss does not re-run the full dispatch chain
  (gcache already covers hits).

## 2. Guest CPU execution and synchronisation

Current model: ARM9 and ARM7 alternate in 512-system-cycle slices (~550 turns each per DS
frame). Each turn: return-stack swap, CPU state copy when switching, card/DMA/halt checks,
dispatch lookup; after each pair: timer check, display_tick, sound_sync.

Findings:
1. Slices larger than 512 still fail (ship.state -> landing, slice 1024 and 2048:
   BAD_READ at 01FFFD84, same as before the DMA fix). So the limit is a real cross-CPU
   ordering dependency, not the DMA bug. Finding it allows bigger ARM9 slices.
   Approach: sync on access. Run ARM9 in long slices; bring ARM7 up to date only when
   ARM9 touches shared state (IPC SYNC/FIFO, shared WRAM, sound or power registers, IRQ
   lines) and at events (timers, VBlank). ARM7 spends most time halted or polling.
2. display_tick() and sound_sync() run after every slice pair (~550 per frame), but the
   display only changes at scanline boundaries (~2130 system cycles). Make them events:
   run them when the next scanline or sound-buffer deadline is reached.
3. The profiler's "other" (27% on hardware) hides real work. Time before PROF_BEGIN in
   run_cpu (dma_run, halted-CPU skip, bios_delay) and the run_window loop itself are
   not counted. In V48B all geometry DMA landed in "other". Add PROF_DMA and PROF_SCHED
   before optimising further.
4. Immediate DMA now stops the CPU (V49), as on hardware. The SDK GX-DMA wait-loop skip
   (m5_dma_poll_skip) can no longer trigger for mode-0 DMA and can be removed.
5. The fast-limit / yield design (m5_update_fast_limit) is sound; keep it.

## 3. DMA audit (dma_bus.h)

| Item | State | Note |
|---|---|---|
| Immediate (mode 0) | Fixed in V49 | Runs to completion at start; CPU stopped, as melonDS. This was the missing-room bug. |
| VBlank / HBlank / card | OK | Started by triggers; run_cpu runs DMA before the CPU, so the CPU waits. |
| ARM9 mode 3, 4, 6, 7 (display sync, main-memory display, GBA slot, GX FIFO) | Fault | Hunters has not used them so far. Mode 7 (GX FIFO, 112-word bursts at half-empty) needs real GXSTAT FIFO bits if it ever appears. |
| DMA from DTCM | Wrong | Reads go through the bus and return DTCM data; hardware cannot reach DTCM. Rare. |
| Timing | Approximate | 4 cycles per unit for ARM9 (2 for ARM7) whatever the memory region. melonDS uses per-region wait states. Affects exact-mode timing, not results. |
| Fast paths (dma_fast_run to VRAM, GX direct path) | OK | Same results as the per-unit loop; now also run inside the CPU stall. |
| Repeat, IRQ on end, fill registers | OK | |

## 4. GPU / 3D audit (gx3d_cpu.h, gx3d_ge.h)

Correctness, ranked by what is visible in Hunters:
1. Fixed in V49: lost FIFO chunks (DMA), BOX_TEST/POS_TEST/VEC_TEST, result registers,
   triangle cap 512 -> 8192, GE list overflow.
2. Fog not implemented (DISP3DCNT bit 7, 0x04000358-35C, 0x04000360-37F). Hunters rooms
   use fog. Expect distant geometry too bright or flat compared with melonDS.
3. Clear colour/depth (0x04000350/354) and rear-plane image ignored: the clear is always
   black, depth always far. Skies or backgrounds that rely on a coloured clear will be
   black.
4. Polygon modes: toon/highlight (mode 2) and shadow polygons (mode 3) not implemented.
   Shadow volumes draw wrong or not at all.
5. w-buffering (SWAP_BUFFERS bit 1) and translucent sorting (bit 0) ignored; translucent
   order is submission order.
6. Edge marking, anti-aliasing and 1-dot polygon rules are missing or partial.
7. GXSTAT reports only test result + a pending-parameter bit (in bit 31, which on
   hardware is the IRQ-mode field). Missing: FIFO count / half-empty / empty, busy,
   matrix stack levels and overflow error. RAM_COUNT (0x04000604) is a constant 0x00FF00FF.
8. Geometry runs instantly (no engine busy time); FIFO stalls are not modelled. Fine
   for results; timing only.
9. Vertex transform rounds twice (position, then projection). The DS uses one clip
   matrix. Small coordinate differences (possible cracks or jitter).

Speed, from the same code:
- Item 9 is also a speed item: one 4x4 multiply per vertex with a cached clip matrix
  (recomputed only when a matrix changes) instead of two. About 9.4M vertices so far in
  the saved run, so this is a large count.
- GE path: per-triangle projection-matrix reloads when w varies bloat the display list
  and GE work. Group by mesh or use one projection per batch.
- GE readback of every published frame (~4.5 ms per frame on hardware) is only needed
  where the game reads the 3D image back (display capture) or the compositor mixes it.
  Skip it when the PSP shows the GE frame directly and no capture is active.

## 5. Clean-up list

- Remove m5_dma_poll_skip (dead after the V49 DMA fix).
- Keep host-only probes (GX3D_UNKNOWN, GXDMA_*, M5_INTERP_HIST) behind PROBE_HOST_TEST;
  they never reach the PSP build. Add the unknown-command count to the PSP log line as an
  automatic "FIFO desync" alarm.
- Buffered log writes (above).
- One source of truth: stage directories hold copies of m5-probe headers; copy them with a
  script, or include them from m5-probe, so a fix cannot miss the PSP stage.
- Re-baseline exact-mode references (verify.sh) after the DMA change.

## 6. Suggested order

1. Profiler categories (PROF_DMA, PROF_SCHED) and buffered logging: makes every later number honest.
2. Fallback rank 1 (restore trimmed main-binary entries), then ranks 2-4 via m5x.
3. Clip-matrix vertex path (speed + accuracy).
4. Event-driven display/sound sync; then the 01FFFD84 ordering bug, then sync-on-access with bigger ARM9 slices.
5. Fog and clear colour (visible accuracy), then GXSTAT/RAM_COUNT.

## 7. Changes made and measured (2026-12-27)

Stage: build/v48/psp-stage6 (EBOOT 29.0 MB, load 36.27 MB; limits ~32.7 / ~38.5).

| Change | Measurement |
|---|---|
| 22 trimmed main-binary entries restored (covers 84 of the 96 main-binary PCs V48B interpreted) | host scan-visor run: fallback insns -8% |
| m5x round 6 (build/v48/m5x-r6-dedup: +686 bodies for the scan-visor code; 1487 copies removed by dedupe) | host scan-visor run: fallback 52,455 entries / 1.09M insns -> 10,947 / 260k (-76%) |
| Clip matrix cached, one multiply per vertex; rebuilt only after POP/RESTORE/IDENTITY/LOAD/MULT/SCALE/TRANS on projection or position | Unicorn bench: gx3d_submit_vertex 7.0% -> 3.6%; picture differs from V49 only on polygon edges (~1% pixels, rounding) |
| First version marked it stale on every matrix command (incl. 353k MTX_MODE) | no gain (rebuilt every ~4.8 vertices); fixed by the narrower rule above |
| PROF_DMA and sched buckets in PROF_MS; hashed INTERP_ENTRY set; log flushed every 2 s and on stop/fault | PPSSPP: PROF_MS line works (dma=~100 ms, sched=~340 ms per 15 s there); hardware numbers pending |

Unicorn bench (first room, BENCH_START=8640, PSP instructions per DS frame):
V49 34.34M; stage4 34.41M; stage5 34.28M; stage6 33.44M (-2.6%).
The bench room barely uses the fallback, so the m5x round's effect shows in scan-visor scenes, not here.

PPSSPP first room (stage5 and stage6): STOP=NONE, full 3D coverage, no GE list overflow.

Correction to section 2.4: m5_dma_poll_skip still fires for active non-immediate DMA; kept.
Not done yet: event-driven display/sound sync, the 01FFFD84 slice bug, fog/clear colour, GXSTAT.
