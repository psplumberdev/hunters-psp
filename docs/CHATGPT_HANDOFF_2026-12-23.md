# Hunters PSP (recompilation track): handoff for ChatGPT / Codex

Written 2026-12-23 by Claude Code. This covers the **static-recompilation track** (repo `/home/pspdev/hunters-psp`, Debian VM). The emulator-first track described in `CODEX_REFERENCE.md` on the share is separate and untouched.

## Ground rules (from the owner and project records)

- Target is a physical **PSP-3000**. Never claim PSP success without the owner's hardware log.
- Packages contain ROM-derived data. Keep them local and on the owner's share. **Do not publish.**
- Preserve previous builds; keep each tester in its own versioned folder.
- The VM is small: **2 cores, about 3 GB RAM, about 2.4 GB free disk.** Compile with one job. Claude Code stops background jobs at low memory; after that, ask the owner before restarting.
- Shared drive: VirtualBox share `Voxel` mounted at `/mnt/voxelrw`. That's the owner's C drive folder.
- The PSP clock is wrong, so log files from it carry bogus dates (for example Feb 8). Don't search by modification time.

## How the port works

- The game's ARM9 and ARM7 code is statically recompiled to C (`vendor/MetroidPrimeHuntersRecomp/generated/recomp/*.c`). It runs on a small DS runtime in `m5-probe/`:
  - `main.c`: scheduler, bus, IRQs, BIOS calls, dispatch;
  - `*_bus.h`: timers, card, DMA, display, touch/SPI, keys;
  - `render2d.h`: 2D engines;
  - `gx3d_*.h`: software 3D;
  - `present_psp.h`: PSP screen and controls.
- **Dispatch:** blocks are looked up by guest PC.
  - Start-up banks (`startup_banks.inc`) run unguarded.
  - Overlay-0 and ITCM blocks are **byte-guarded**: they run only while live memory still holds their exact bytes.
- **The same source builds two ways:**
  - **PC host build** (`-DPROBE_HOST_TEST`, gcc with UBSan): this is where all debugging happens.
  - **PSP build** (psp-gcc, `-Os`, `NDS_COMPACT_RUNTIME`).
- Vendored runtime header: `vendor/ndsrecomp/recompiler/armv4t/runtime_arm.h`. It has local edits; one of them adds `NDS_BUSF_PAGE_GEN_ONLY`.

## Build modes (new)

| | Development (default) | Performance (`-DM5_PERF`) |
|---|---|---|
| Code checks | Full byte compare on every dispatch | Cached per block; re-checked only when a write touches its 4 KiB pages (`ram_page_gen`) |
| Main RAM / DTCM | Checked slow bus | Inline fast windows (`g_busf_main`, `g_busf_dtcm`) |
| Stop check | Full check every instruction | `m5_update_fast_limit()` sets `g_nds_fast_limit` to the earliest slice, timer or card deadline |
| Timers | Ticked every check | Ticked at `timer_deadline` |
| Dispatch | Binary search | Plus an 8192-entry cache for start-up banks |
| CPU slice | 8 system cycles | 64 system cycles |
| Display | Every frame | Every 3rd frame (`M5_FRAMESKIP`) |
| Per-instruction trace hook | On | Off |
| PSP behaviour | Pauses after start-up | Runs on; SELECT pauses, START resumes |

- Performance mode on PSP **needs every unit compiled with `-DM5_PERF -DNDS_BUSF_PAGE_GEN_ONLY`**. The PSP Makefile handles this through `MODE=perf`.
- Both modes write `PERF <mode> frame=... fps_x100=...` to `mph_m5.log` every 60 frames.
- The PSP CPU is set to 333 MHz (`scePowerSetClockFrequency`, `-lpsppower`).

## Key paths

- Runtime source of truth: `m5-probe/`. Copy changed files into the stage folders before building.
- PC test stage: `build/v33/stage-loop/`, which holds the full sets (3,765 start-up banks, 8,831 overlay banks).
- PSP stages:
  - `build/v33/psp-stage-v38/` (dev)
  - `build/v33/psp-stage-v38-perf/` (perf)
- Tools:
  - `tools/frontier_loop.py`: build, run, admit missing blocks and relink, for the PC build.
    - Env vars: `V33_JOBS=1`, `V33_FRAMES`, `M5_MAIN_CFLAGS` (for example `-DM5_PERF`), `M5_HOST_INPUT`, `M5_SNAP_EVERY`, `M5_DUMP_EVIDENCE`.
  - `tools/prune_startup_banks.py` and `tools/prune_overlay_banks.py`: trim PSP code sets to traced blocks plus their static call, branch and fall-through closure. PSP size limits force this.
  - `tools/m5_profile.py`: maps `M5_PROFILE=1` samples from the host build to functions.
- Evidence and screenshots: `build/v33/evidence/`. Status history: `STATUS.txt`, `docs/evidence/`.
- Testers on the share: `/mnt/voxelrw/MPH_M5_V3x_{DEVELOPMENT,PERFORMANCE}/`.

## Build and test commands

```bash
# PC host build + run (perf mode), from build/v33
M5_MAIN_CFLAGS="-DM5_PERF" V33_JOBS=1 V33_FRAMES=5 python3 -u ../../tools/frontier_loop.py 1
cd run && M5_SNAP_EVERY=100 \
  M5_HOST_INPUT=400-405:8,600-605:8,800-805:8,1000-1005:8,1300-1312:T128/96 \
  ../host-loop/main --frames 1500
# Input script: FROM-TO:KEYMASK (8 = START) or FROM-TO:Tx/y (touch at x,y)

# PSP build
export PATH=$HOME/minpspw-sdk/bin:$PATH \
       LD_LIBRARY_PATH=/home/pspdev/toolchains/legacy-psp-libs/root/usr/lib
cd build/v33/psp-stage-v38-perf && make MODE=perf -j1
```

- **PC link memory:** the host link pulls in about 7,400 UBSan objects, which is close to the VM's memory. `--reduce-memory-overheads` is now in the link flags. Run links in the foreground, one at a time.
- **PSP size limits seen on hardware:**
  - These load: EBOOT under about 32.7 MB and ELF load size under about 38.5 MB.
  - These black-screened and powered off: V33 (35.4 / 41.9 MB) and V20/V27.
  - V38 is 20.8 MB / 27.4 MB.

## Where the game gets to

**PC host, verified with screenshots:**
1. Boot.
2. Nintendo logo.
3. Notice screens.
4. Title ("TOUCH TO START").
5. Touch reaches the game-mode menu.
6. Adventure Mode, then save-file select.
7. File A, then the "create new game?" confirmation.
8. ✓, then a "NEW GAME!" screen.
9. It ran to frame 4,200 with no stop, but stays on that screen.

At step 8, one screen stays black. Tapping the bar and pressing START didn't advance it. **Suspected cause: display capture (DISPCAPCNT 0x04000064) is not implemented.** The PSP log shows the game writes it (`DISPCAP writes=19 last=80330010`). That's the next functional blocker before level 1, room 1.

**PSP hardware:**

| Build | Result |
|---|---|
| V33 | Too big: black screen, then power-off |
| V34 | Loads. Start-up took 683 s for 60 DS frames (about 105k guest instructions/s). Pauses by design at frame ~67 |
| V35 perf | Start-up 478 s. Ran to frame 296, then `UNSUPPORTED_FALLTHROUGH` at 0213F7CC (block trimmed from the PSP set; fixed in V36 by closure pruning) |
| V37 perf | 333 MHz confirmed; **start-up 213 s (339k insn/s, 3.2× V34)**. Log ends just before the start-up PPM write to the memory stick, so it hung or died there (cause unconfirmed; free memory was 24.9 MB vs 28.3 MB in V35) |
| V38 | Skips that PPM write in perf mode; logs `VIEWER_START` / `VIEWER_RUNNING`. **Waiting on the owner's hardware log** |

**PC speed** (UBSan host, title run): development 2.8M guest instructions/s; V35 perf 4.6M; **V37 perf 11.2M (4×)**. Title and menu screenshots stay correct. The slice change alters CPU interleave, so pixel hashes differ from development mode.

## Fixed this session (all have unit tests in `m5-probe/test_*.c`)

- Touch emulation:
  - SPI touchscreen controller;
  - KEYXY pen bit;
  - firmware flash model, including user settings and calibration with a valid CRC.
- BIOS `GetCRC16` table: two entries were wrong, so the game rejected its firmware settings and zeroed calibration.
- IRQ taken inside `runtime_slice_yield` lost the handler's resume PC. Fixed by `should_yield_common(allow_irq)`.
- Sprites: affine, double-size and 16-bit bitmap sprites.
- `arm_set_nz` helper, needed by bulk-admitted overlay-0 blocks.

## Profile after V37 (PC host, perf mode)

| Share | What |
|---|---|
| 40% | Game code (ARM9 26%, ARM7 14%) |
| 9% | `dispatch_startup_bank` |
| 6% | Software triangle rasterizer |
| 4% | `run_cpu` |
| 4% | Slow bus reads (I/O and VRAM) |
| ~8% | Unattributed (libc/UBSan) |

The generated code still does per-instruction bookkeeping: insn counter, hook flag test, cycle combine and tick. Those are inline but not free.

## Suggested next steps, in order

1. **Read the V38 hardware log.** Find `VIEWER_RUNNING`, the `PERF fps_x100` lines and any `STOP=`. `fps_x100=100` is 1 DS frame/s; the DS does 6000.
2. **Implement display capture** (0x04000064) on the PC host. Then continue past "NEW GAME!" toward level 1, room 1. Use the frontier loop and `M5_HOST_INPUT` scripting.
3. **Speed, on measured costs only:**
   - Move 3D to the PSP GE (hardware) instead of software triangles.
   - Speed up dispatch: cache overlay lookups too, or link blocks directly.
   - Cheaper cycle accounting in perf mode (`runtime_mem_cycles` / `nds_code_numc` constants), which changes timing.
   - An HLE or cheaper path for the ARM7 sound CPU.
4. **Controls:** analog-stick aiming as a relative stylus drag that re-centres at the edge, plus an absolute cursor for menus. Owner requirement; not started.
5. **Known older bug:** with START pressed at certain times during the intro movie, the PC build stops at frame 927 (`UNSUPPORTED_DISPATCH` 01FFFC94 → 0 in ITCM movie code).

## Repo state

- **Nothing from this session is committed:** `git status` shows about 88 changed or untracked paths. Commit on a branch only when the owner asks.
- **Generated stage folders are large;** `build/` should stay out of git.

## Codex continuation — 2026-12-24 (V39)

No V38 hardware log was present on the share during this continuation. The
root `mph_m5.log` is an older build; do not treat it as V38 evidence.

Implemented in the runtime source of truth:

- `display_capture.h`: Engine-A capture to physical LCDC VRAM A–D; all four
  sizes, destination wrapping, pre-master-brightness composition or 3D-only
  source A, LCDC source B/read offsets, and alpha-aware A+B blending. Source
  pixels are staged before destination writes. Capture latches at line 0,
  clears enable at VBlank, and runs even when presentation is skipped/frozen.
  Timing is scanline-end, not dot-accurate. FIFO input remains unimplemented
  (zero data plus an explicit unsupported flag); existing compositor limitations
  remain. Register interpretation follows the pinned `runner/src/gpu2d.cpp`.
- `render2d.h`: capture and scanout share the pre-brightness pixel compositor.
- `main.c`: experimental per-static-link cache for immutable startup banks in
  performance mode, exercised on the host. CPU and ISA are checked independently
  of the full target address; overlay/ITCM misses still use existing guards.
  It now requires `M5_ENABLE_DIRECT_LINK`; **off by default and off in the final
  V39 PSP tester**, because the repeated host benchmark regressed. The older
  8192-entry startup dispatcher cache remains enabled. Host tracing is retained.
- Capture counters in startup diagnostics and periodic PSP PERF lines; V39
  version labels. V38 clock/slice/frame-skip/screenshot behavior is retained.

Validation/build records:

- `build/v39/tests-dev/`: 14 test programs pass under UBSan.
- `build/v39/tests-perf/`: 6 relevant test programs pass under UBSan with
  `-DM5_PERF`, including capture, startup links, composition, execution, timers,
  and DMA. The execution fixture now expects `M5_FRAMESKIP` rather than a hard-
  coded one-frame advance. The isolated touch fixture supplies the diagnostic
  PC used by its existing optional firmware trace.
- `build/v39/tests-psp-flags/`: the same 6 programs also pass with
  `-DM5_PERF -DNDS_BUSF_PAGE_GEN_ONLY -DNDS_COMPACT_RUNTIME`. All 26 compiled
  test-program configurations were rerun successfully after the builds.
- `tools/build_m5_cached_host.py`: relinks current runtime against the existing
  frontier without admitting/regenerating guest code. Full host variants are
  `build/v39/host-linked/main` and `build/v39/host-unlinked/main`; each uses 7,415
  extra cached objects. Only main's flags change: cached guest units are reused
  unchanged, so these UBSan timings are not equivalent to PSP performance.
- `tools/benchmark_m5_links.py`: serial alternating A/B runs with guest counters,
  PC/display/capture/guard diagnostics and final-pixel equivalence assertions.
  Use a new output directory for each run; do not run a speed benchmark beside
  other jobs. `links-smoke` was a functional 60-frame check while a replay ran,
  not the final speed measurement.
- PSP stage: `build/v39/psp-stage-perf/`, copied (not hard-linked) from V38 perf.
  Its runtime was updated and rebuilt with `MODE=perf -j1`. No older tester was
  overwritten. Final EBOOT: **20,828,459 bytes**; ELF load: **27,404,844 bytes**;
  large-memory flag set, **26,072,508 bytes** above the loaded ELF. Embedded
  load segments match the built ELF. SHA-256:
  `1e90a27c679f0461b80505147ee24f5b759ae35d3bf45064d73e36b8c2ae732f`.
- Do not confuse the root `m5-probe/Makefile` (older development configuration)
  with this performance stage. The earlier oversized development build did
  not validate the performance cache and is not the V39 tester.
- `m5-probe/INSTALL_V39.txt` describes installation, unchanged controls, and the
  hardware log needed. Touch/analog controls remain unimplemented on PSP.

The first title/menu captures now show an image where the second half was
previously black (`build/v39/evidence/linked-01200.png`, `linked-01500.png`).
The initial replay tapped multiplayer, not Adventure, and was intentionally
terminated; `newgame-linked.log` is not a completed Adventure test. The corrected
replay uses Adventure at `(80,70)`, File A at `(48,70)`, and confirmation `(28,86)`.

The corrected run completed **3,300 frames, STOP=NONE, zero startup faults**.
It created File A and reached **NEW GAME!**, but a tap at `(128,160)` still did
not enter gameplay. **Capture fixes the black display, not the remaining
new-game stall.** Do not claim level 1 or room 1 is running. At the endpoint:
2,911 completed captures, 143,076,352 captured pixels, capture unsupported=0.
All 1,693 executed startup banks and 1,782 executed named overlay banks are
already present in the V39 PSP selection; no code-set expansion was needed.
This coverage comparison is not a substitute for a physical PSP test.

Replay command (from `build/v39/run-adventure`, whose `data` symlinks to the
existing local `build/v33/run/data`; `build/` must exist):

```bash
M5_HOST_INPUT='400-405:8,600-605:8,800-805:8,1000-1005:8,1300-1312:T128/96,1550-1562:T80/70,2000-2012:T48/70,2300-2312:T28/86,2900-2912:T128/160' \
M5_SNAP_EVERY=100 M5_DUMP_EVIDENCE=1 \
../host-linked/main --frames 3300
```

Evidence: `build/v39/adventure-linked.log`, `build/v39/run-adventure/build/`,
and `build/v39/evidence/adventure-*.png`. Existing `report()` truncates long GX
diagnostic lines to 240 bytes, sometimes joining the next DISPLAY line; search
for `DISPLAY frames=` anywhere in the line, not only at its start.

### Dispatch experiment: rejected as a default optimization

`build/v39/links-benchmark/result.json` records three serial, alternating pairs
at 180 frames, with no other build/replay running. Every run executed exactly
201,538,363 guest instructions and produced identical guest/display/capture/guard
diagnostics and final pixels. Median startup time:

- Normal dispatch: **17.511029 s**.
- Experimental per-link cache: **18.186156 s** (**3.86% slower**).

This supersedes the noisy, shorter smoke timing. No PSP speedup is claimed.
The experimental host path also records IRQ/coverage information on cache
hits, unlike PSP, so these numbers cannot predict the handheld delta. Further
profiling or a controlled hardware A/B would be needed to enable it responsibly.
The final source makes the experiment opt-in; `build_m5_cached_host.py` supplies
that flag for the linked variant and `--no-direct-link` selects normal dispatch.
The saved host binaries/stage snapshots were built before the default was
changed, but exercise these same two paths. The 3300-frame Adventure replay used
the experimental path; the equivalence check covers 180 frames, not 3300.
`tests-psp-flags-final` reruns the six fixtures after making the cache opt-in.

Next work: get a V39 physical PSP log, investigate the remaining new-game/input
state independently of capture, implement the requested touch/analog controls,
then profile the now-correct capture/composition workload before further speed
changes. Software 3D/2D work remains; there is no full-speed gameplay claim.

Final tester delivered separately at
`/mnt/voxelrw/MPH_M5_V39_PERFORMANCE/` with installation notes, owner-local data,
six final fixture logs, Adventure evidence, the dispatch benchmark, and memory
checks. EBOOT and all four data files pass the package's `SHA256SUMS` check.
Older tester folders are unchanged. Return this folder's `mph_m5.log` after a
physical PSP-3000 test. No commit or publication was made.

## Claude continuation — 2026-12-24 (V40)

Owner report on V39: saw the green title screen ("main menu"), no log file.
- No `scePowerTick`: the PSP dims/sleeps during long runs. Log was only
  fflushed, never closed: FAT keeps the old size on power-off. Both fixed.
- V39 had no touch input, so the title could not be passed on PSP.

**Resume points** (`m5-probe/savestate.h`): one field list drives save and
load; each record is FNV(name)+size checked, trailer checksum; 64-bit-member
structs stored per field; pointers rebuilt (`gx3d_current_matrix`, fast
windows); caches (code-check gens, VRAM map) start empty. Host:
`M5_SAVE_STATE=path` saves after the windows loop; `M5_LOAD_STATE=path`
resumes and first finishes the saved window, so a resumed run equals an
uninterrupted one bit for bit (checked to frame 1320 with a touch at 1300).
psp-gcc and gcc agree on all 268 record sizes. PSP start menu: X title
(frame 1250), O menu (1600), TRIANGLE cold boot. Failed load -> reset +
cold boot. States must be regenerated after any runtime change that alters
guest-visible behaviour or the field list:
```bash
cd build/v40/<new-dir>   # data -> build/v33/run/data, mkdir build
M5_HOST_INPUT='400-405:8,600-605:8,800-805:8,1000-1005:8' M5_SAVE_STATE=build/title.state ../host/main --frames 1250
M5_HOST_INPUT='1300-1312:T128/96' M5_LOAD_STATE=../<dir>/build/title.state M5_SAVE_STATE=build/menu.state ../host/main --frames 1600
```

**Real halt (biggest speed win):** `runtime_coproc_write` returned on every
c7 write, including wait-for-interrupt (game `OS_Halt` at 02088348, idle
thread 02085FAC); ARM7 `swi 6` at 038045BE was executed as a GBA divide
(clobbering r0/r1/r3). Now `cpu_halt()` sets `cpu_halted[cpu]`; `run_cpu`
consumes halted slices until IE&IF != 0 (IME ignored). DS Div is SWI 09.
Boot to 1250: 1.34G -> 386M guest instructions, identical screens.

**Render (bit-exact, full-state hash unchanged):** VRAM mask/texture page
cache validated against a copy of vram_control; per-line OBJ candidates
(epoch per composition pass); incremental edge stepping; exact 5-step search
for vertex colour instead of 64-bit division.

**PSP front end:** both screens 240x180 side by side, touch screen right;
analog cursor, L = stylus; buttons/stylus held >= 8 DS frames; present
interval adapts (aim ~8 updates/s); status line; report() silent on screen
during play.

Host profile at title after V40: 3D raster ~12%, 2D composite ~9%,
render_reg16 ~7%; guest code is no longer dominant. Next: PSP log, then GE
(hardware) 3D, line-based 2D, and the NEW GAME! stall.
Host build: `build/v40/host` (`build_m5_cached_host.py --no-direct-link`).
Tests: `tools/test_m5_current.sh` (new `test_halt_state`; it links guest
objects). PSP stage: `build/v40/psp-stage-perf`.

## V41 (2026-12-24): fixes from the V40 hardware log

V40 on hardware: menu.state loaded (2.7 s), cursor worked, but both screens
showed the same picture, then `EXECUTION BLOCKED frame=1605 PC=0210264C
STOP=OVERLAY_CODE_MISMATCH`.

**Same picture on both screens:** MPH draws 3D on both screens by toggling
POWCNT1 bit 15 every frame while engine B shows the previous frame's display
capture as bitmap OBJs. `render_frame_boundary` called `gx3d_vblank()`
(publishing the next 3D frame) before `render_snapshot()`, pairing next
frame's 3D with this frame's 2D/VRAM state, so A and B showed one scene and
the menu icons appeared on top. Now compose first, then publish
(`render_frame_compose`). `rendered_power` records POWCNT1 with the pixels;
the PSP presenter and `render_dump` use it (the VBlank handler toggles the
live value before presentation). Guest state unchanged: RAM, instruction
counts and timestamps identical to V40 from menu.state + Adventure tap to
frame 1800.

**Overlay mismatch:** `tools/prune_overlay_banks.py` mapped link-slot
targets by address only, but overlays 0 and 1 share addresses, so ov000
fall-throughs resolved to ov001 bodies and e.g. `ov000_afunc_0210264C` was
dropped. Fixed: same-overlay body preferred, else all bodies at the address.
Re-pruned from `build/v33/stage-loop` with the V40 PSP set plus new traces:
4618 banks (+105 ov000). `prune_startup_banks.py` has no closure at all
(the "back" path needed 01FF8F38, absent in V40). The full startup set
(3765 entries) makes a 39.5 MB EBOOT / 44 MB load (too big), so V41 keeps
the V40 set plus every traced entry: 1694 entries. EBOOT 20,958,163 bytes,
load memsz 0x1a43cac.
Host traces from menu.state (Adventure, Multiplayer, Options, back, keys) to
frame 2000: STOP=NONE, all bodies present in the V41 PSP stage.
Saved states from V40 are reused (field list and guest behaviour unchanged).
Host: `build/v41/host`. PSP stage: `build/v41/psp-stage`.

## V42 (2026-12-24): line compositor + direct link with negative cache

Speed only; guest behaviour identical to V41 (title.state -> Adventure ->
NEW GAME! replay to 3300: same INSN, timestamps, scanout hashes, DISPCAP).

**Line compositor** (`m5-probe/render_line.h`): `render_composite_line()`
replaces per-pixel `render_composite_pixel()` in `render_snapshot()` and
`display_capture_line()`. Registers decoded once per line; BG/OBJ fetched via
`rv8/rv16` (per-page bank mask from `vram_mask_cache`, single-bank direct
read, multi-bank falls back to `vram_read`); OBJ drawn per object span with
the same tie rule (later OAM only with strictly lower priority). Per-pixel
functions kept as the reference: host `M5_RENDER_CHECK=1` recomposes every
line with them and exits 9 on the first difference (passed menu->Adventure
and title->3300). Host profile: 2D ~20% -> ~7%; menu run 17.3 s -> 14.8 s.

**Direct link:** `runtime_link_startup_fast(slot,&known_miss)` caches misses
as `m5_link_miss[cpu]` (startup banks are immutable); `runtime_link_dispatch`
then goes straight to `dispatch_itcm_extra`/`dispatch_overlay0` (still
byte-guarded every time). Enabled on PSP perf via `-DM5_ENABLE_DIRECT_LINK`
in the stage Makefile. Host dispatch ~3.8% -> ~3.1%; expected larger on PSP
(old 8192-entry dcache table is 96 KB vs 16 KB D-cache).
`test_startup_links` covers the negative cache; `test_startup_continue`
fixed for `load_startup_images(int)` (run it from the repo root).
Host: `build/v41/host-link`. PSP stage: `build/v42/psp-stage`.
Package: /mnt/voxelrw/MPH_M5_V42_PERFORMANCE (EBOOT 20,959,739 bytes).
Remaining host profile: game code ~31%, 3D raster ~15%; next is GE 3D.

## V43 (2026-12-24): DS sound hardware + PSP audio

`m5-probe/sound_bus.h`: ARM7 0x04000400-0x0400051F after GBATEK and the
pinned melonDS SPU: 16 channels (PCM8/PCM16/ADPCM, PSG 8-13, noise 14-15),
start delay (pos -3/-1), PNT+LEN<16 bytes silent, loop/one-shot, readable
busy bit, both capture units (mixer L/R -> RAM, timer = ch1/ch3 TMR), output
selector (SOUNDCNT bits 8-13), master volume, final >>1 like melonDS. Synced
lazily to ARM7 time (`sound_sync`) on every sound register access and once
per scheduler step; one mixer step per 1024 ARM7 cycles. Hunters uses
SOUNDCNT=B97F (speakers = ch1/ch3 replaying the capture), so capture is
required for correct output. Saved in state (version 42, 277 records).
Busy bits are guest-visible, so states were regenerated (build/v43/states,
build/v43/menu); resume == continuous (RAM, INSN, timestamps, SOUND line).
Host: `M5_SOUND_WAV=path` writes the mix. Reference: new
`tools/m5_oracle/audio_capture.cpp` (target m5_audio_capture, built in
build/melon-final-validation with .venv cmake) records melonDS SPU output
with the same M5_HOST_INPUT-style script. Our intro WAV matches melonDS
sample for sample in 3.3 s and 7.2 s runs (constant offsets that change at
scene cuts: game timing differs slightly between the two runs).
PSP: `psp_audio_thread` (priority 0x12) plays snd_ring at 44100 Hz via
sceAudioChReserve/OutputBlocking (16.16 resample from 32768); a block plays
only when fully buffered, otherwise silence (`SOUND_PERF silent=`). SQUARE on
the start screen toggles output. Makefile LIBS += -lpspaudio.
Tests: `test_sound_hw` (26 checks). Traces on all known paths: no new code
blocks needed. Host build/v43/host; PSP stage build/v43/psp-stage (objects
hard-linked from v42). Package /mnt/voxelrw/MPH_M5_V43_SOUND.
Not done: capture "add"/"source" bits (counted; melonDS lacks them too),
time-stretching audio while slow.

## V44–V46 (2026-12-24): speed — one screen, GE 3D, exact trims

Goal from the owner: about 4x faster than V43 (330M PSP instructions per DS
frame) before the next hardware test. Measured with the Unicorn bench
(scratchpad `pspbench.py`, `BENCH_START=1606`, menu, touch view).

| build | M insns / DS frame | what |
|---|---|---|
| V43 | ~330 | sound |
| V44 | 165 | bus/timer/run_cpu trims |
| V45 (share) | 118 | one DS screen at native 256x192, hidden screen's 3D + capture skipped |
| V46 CPU 3D | 91.8 | + exact bus, compositor, scheduler trims |
| V46 GE 3D | 72.1 | + 3D on the PSP GE (default) |

- **Single screen view** (present_psp.h): one DS screen at native size,
  centred at (112,40); R toggles (presentation held 5 frames). The hidden
  engine is not composed; its 3D is not rasterized and its capture lines are
  skipped once two flips have passed (gx3d_cpu.h `gx3d_view_only`).
- **GE 3D** (gx3d_ge.h, `-DM5_GE3D` on main.o only). Geometry and clipping
  stay in gx3d_cpu.h; clipped triangles go to the GE (8888 target at EDRAM
  0x88000/0xB8000, Z 0xE8000). Read back at VBlank publish into
  gx3d_displayed/_alpha so the 2D compositor and display capture are
  unchanged. Stencil holds the DS coverage: bit 7 uncovered, bit 6 fresh,
  bit 5 written, bits 0-4 alpha; translucent batches draw in four
  stencil-tested passes (pixel mask limits stencil writes) to get the DS
  rules: blend only over covered pixels, alpha = max, same polygon ID not
  drawn twice (ID memory resets when the translucent ID changes — the only
  approximation). Textures converted with the exact gx3d_sample_texture into
  5551 (8888 for A3I5/A5I3) in a 6 MB ring pool from partition memory
  (heap is only 1 MB), keyed by VRAM page + bank-write generation.
  SELECT on the start screen toggles GE/CPU.
  SDK gotchas: sceGuDrawBufferList does not record the pixel format, so
  sceGuClear puts the stencil at bit 31 — init with sceGuDrawBuffer;
  sceGuDrawRegion is missing (sceGuDispBuffer sets the region).
- **Testing without hardware**: `autotest.txt` next to EBOOT
  (`title|menu ge=0|1 view=-1|0|1 until=N dump=a,b touch=from-to:x/y,...`)
  runs unattended, dumps both screens and the raw 3D layer, and logs
  `AUTOTEST_DONE ... us_per_frame`. PPSSPP headless is built in
  /home/pspdev/tools (see memory note psp-autotest-ppsspp); it runs the GE
  path. GE vs CPU renderer: menu and the adventure input script to file
  select match except 1-step colour rounding; the CPU renderer draws stray
  "|" marks between words that the GE does not (CPU rasterizer bug, open).
- **Exact trims** (host verify: menu RAM/160 snapshots/logs + adventure
  RAM/logs vs V43, RENDER_CHECK and RASTER_CHECK on): card_update gating,
  ITCM-first slow bus paths, timer deadline, lazy g_cpu reload, inline CPU
  copy, return stack copied only on CPU switch, line compositor with layers
  sorted per line, SWAR 3D blend (gx3d_mix32, tested bit-exact), brightness
  LUT, 8-bit unscaled bitmap rows, unscrolled 3D row copy.

## V47 (2026-12-25): missing-code fallback + Fast mode (owner items 1–6, not frame skip)

V46 on hardware stopped at frame 2255 (`UNSUPPORTED_DISPATCH 0213AFB4`): a body in
the host set had been pruned out of the PSP set.

- **Interpreter fallback** (`-DM5_INTERP`): m5-probe/interp_glue.cpp drives the
  vendored arm-recomp-core interpreter. A missing body sets R15 and unwinds
  (`m5_interp_note`); run_cpu interprets until a recompiled body exists for the PC
  again. SWIs go to runtime_swi. On PSP the C++ is built with the pspdev GCC 15
  psp-g++ (C++17, no exceptions/RTTI/libstdc++); the rest still uses minpspw.
  Host: `build_m5_cached_host.py --interp`. Env `M5_INTERP_ALL=0|1` interprets
  every body of one CPU (validation), `M5_INTERP_OFF=1` restores faults.
  Fix found along the way: run_cpu dispatched nothing after irq_bios_return.
- **Discovery**: a host run with the interpreter logs `INTERP_ENTRY` per missing
  PC; build/v47/admit_interp.py maps them to bodies (overlay residency is checked
  against m5-ram-at-stop.bin) and appends them to build/v33/extra_*.txt. The
  frontier now knows gameplay overlays 2,3,5,6,8–13,15.
  The host link of the full set (~9000 objects) now runs out of memory on this VM;
  the stage sources regenerate fine. The PSP uses the pruned union set.
- **Fast mode** (default on PSP, L toggles on the start screen, autotest `fast=`
  `slice=`): scheduler window 1024 instead of 64 cycles. PSP banks are "lean"
  copies (tools/lean_banks.py → build/v47/lean/): no per-instruction hook,
  counter, or trace; unit cycle classes; constant tick; yield polls only at function
  EVERY body entry (mid-body dispatch entries too) and backward gotos. The first
  PSP build polled only at function starts: the menu idle loop crosses bodies
  through mid-body entries, never saw its IRQ, and recursed until the native
  stack overflowed (PPSSPP: jump into .bss). Found on host with
  `build_m5_cached_host.py --lean DIR` (host-compiled lean objects) and the
  host crash backtrace handler; M5_DEPTH_DEBUG=1 prints link-recursion state; direct memory access through m5-probe/lean_prelude.h
  (word reads inlined, other accesses via helpers in main.c). Lean banks cannot
  coexist with exact banks in PSP memory, so the EBOOT is Fast-only for bodies;
  exact remains the PC reference (verify.sh matched V43 byte for byte).
- Gameplay host states: build/v47/ship/ship.state (gunship, frame 6100),
  build/v47/lvl/level.state (first room, scan-visor tutorial, frame 8600).
  Autotest line `level ...` starts from data/level.state (test-only).
- PSP build: build/v47/psp-stage. overlay0/itcm are leaned and split into
  ov0_p*.c / itcm_p*.c. Sizes: text 26.5 MB, load 34.7 MB, EBOOT 26.9 MB.
- gx3d_cpu.h matrix translate now wraps in uint32 (UBSan overflow in gameplay).
- The VRAM fixture's `g_insn_count>4` check is skipped in lean builds (lean code
  keeps no instruction count; the first lean EBOOT stopped at the fixture, so its
  bench number was invalid).
- Checks: host exact verify.sh = V43 byte-identical; lean host owner path to 3000
  and gunship → first room (8600, slice 512) STOP=NONE; PPSSPP owner path to
  2420 STOP=NONE ("BEGIN GAME" at 2400), 1 interpreter entry (0213AFD0).
- Later V47 speed work (Fast builds only, `#if M5_LEAN_BANKS_BUILT`; lean host
  runs byte-identical to the previous lean run: RAM, 14 snapshots, logs):
  DMA main RAM -> one VRAM bank in page-sized runs (dma_fast_run), BIOS
  CpuSet/CRC sources through the fast windows, render_snapshot without the
  per-pixel brightness call and diagnostic hash.
- GE fix (gx3d_ge.h ge3d_sync_pending): the kernel reuses display-list IDs;
  swap/publish waited on the old pending ID after the next sceGuStart had been
  given it -> waited on the open list forever. Gameplay swaps twice per VBlank,
  so PPSSPP hung between frames 8620 and 8640 of the first room with GE 3D
  shown. Now the pending list is waited for before the next sceGuStart.
- Bench (Unicorn, PSP instructions per DS frame): menu V46 71.9M -> V47 36.7M;
  first room 41.3M (3D view) / 45.1M (touch view). Gameplay profile: 2D
  compositor ~20-34%, interpreter ~13% (gameplay bodies with no upstream
  generated code: need real recompilation of those PCs, see admit_interp.py
  "unmapped"), slow-path I/O reads ~5%.
- Package: build/v47/pkg/MPH_M5_V47_FAST (START R = first room).

## V48 (2026-12-25): stick look, full-screen sharp 3D
Owner V47 hardware feedback: first person pixelated, needs the thumb stick to
look around on the upper screen; door and items fine; generally very slow.
- Look control (present_psp.h psp_look_step): on the upper screen the stick
  holds and drags the stylus on the hidden touch screen (7 px per DS frame at
  full push, dead zone 28); near the edge it lifts for 2 DS frames and touches
  down at the centre. L = DS L (fire) on the upper screen; on the touch screen
  the stick is the cursor and L taps, as before. PPSSPP check: stick right
  from 8660 turns the view (control run without it faces the door).
- Full-screen display (default with GE 3D; start menu UP = FULL/NATIVE):
  the GE draws the 3D at 362x272 (gx3d_ge.h ge3d_w/h; EDRAM FB0 0x88000,
  FB1 0x110000, Z 0x198000, stride 512; linear texture filter) and the
  present is two raw GE lists (psp_ge_present) that copy that 3D to the
  screen and lay the composed DS screen over it, scaled 1.41x with bilinear
  filtering; bit 15 of rendered_screen (render_mark_3d, Fast compositor
  only) is 0 where the composed pixel is exactly the 3D pixel, so alpha test
  lets the sharp 3D show there. Readback for the game samples the 362x272
  frame at the DS pixel centres (ge3d_mapx/mapy). 3D lists are now built with
  GU_SEND and queued whole at the swap (sceGeListEnQueue), so a present list
  never waits behind an open 3D list. Each present list ends with a fence
  pixel at EDRAM 0x1DC000 (GE writes RGB only: test the low 24 bits).
- Exact-equivalent speedups (shared code): clipping skipped for triangles
  wholly inside all six planes / rejected when all outside one (outcodes);
  text BG lines write a wholly transparent tile row as 8 zeros at once.
- Bench note: a bench starting at a state load measures one-time work (sound
  tables in runtime_swi via soft-float doubles, texture conversion); start
  measuring some frames later (bench-play: OK tapped at 8606, BENCH_START=8640).
- Item 1, leaner translated code (V48):
  * lean_prelude.h forces the condition and flag helpers inline (macros over
    always_inline functions): with -Os + NDS_COMPACT_RUNTIME they were calls.
  * tools/lean_banks.py pass 2 (M5_LEAN_LOCAL, default on; `lean_banks.py L IN
    OUT` applies it to an existing lean copy): "plain" instruction blocks (no
    call but the inline macros, no PC read, no return) drop their R[15] stores
    and unwinding check and add cycles to a function-local _lc; other blocks,
    polls and the function end flush _lc first. Polls store their own PC
    before checking (should_yield_common takes IRQs with R[15] as return PC;
    without that store the first try diverged at frame ~6600). Old PSP GCC
    needs `;` after a label before a declaration. Host lean build with pass 2
    = byte-identical to pass 1 (ship.state -> 8600: RAM, 10 snapshots, logs).
  * interp_glue.cpp keeps the interpreter state across steps (full 45-word
    sync only after mode change / MSR / user-bank LDM-STM / branch / SWI,
    else R0-R15 + CPSR via m5i_put_core) and caches decoded instructions by
    address, checked against the fetched word. Host: byte-identical (ship
    path and first-room gameplay to 9200).
- Item 3, precompiling interpreted code (V48): tools/build_m5x_bank.py builds
  an extra bank "m5x" from INTERP_ENTRY logs: the upstream body (build/v33/
  gen/recomp) containing each address as an entry label, for the overlay
  resident in a RAM dump, else a body from a fresh nds_recompile of the ARM9
  main binary seeded with the uncovered addresses (build/v48/recomp: g++
  build of vendor/ndsrecomp/recompiler without cmake; fresh.toml = arm9.toml
  [program] + seeds; non-authoritative finder, bodies picked out). Bodies are
  verbatim, renamed m5x_*, runtime_inline_leaf_admit's pointer dropped (m5
  never inlines), byte-guarded against the original image (dispatch_m5x in
  main.c, after overlay0, M5_M5X). Host first room -> 9200: interpreted
  instructions 17.2M -> 0.96M; STOP=NONE. Round 2 = build/v48/m5x-r2 (778
  bodies, 88 KB guest code, +3.9 MB PSP text). The gunship stretch still
  interprets (its overlays are not resident in the dump used): needs a dump
  from that phase.
- PSP V48 stage: build/v48/psp-stage2 (lean2 files, m5x, full present).
  PPSSPP: first room with look to 8760 STOP=NONE; owner menu path to 2420
  STOP=NONE, BEGIN GAME shown full screen.
- V48 bench (Unicorn, bench-play, BENCH_START=8640), round-2 m5x + lean pass 2
  + interpreter loop: 42.5M instructions / DS frame (b48b was 61.5M). The
  interpreter is gone from the profile; top is render_composite_line 15.9%
  (item 2, GE compositing, is next), bus_read_u32_slow 6.6, m5l_w32 5.1.
- m5x round 3 (build/v48/m5x-r3, 1665 bodies, 155 KB guest code): adds the
  gunship stretch (RAM dumps build/v48/shipdumps/ram-*.bin taken along the
  ship path; the tool keeps a body for every overlay resident at an address
  in any dump) and ITCM code: ITCM 0x0000-0x7DC8 is arm9.bin+0xD4BC0 (the
  autoload), recompiled as its own image (build/v48/recomp/itcm.toml/.bin,
  [identity] sha1 required by nds_recompile); dispatch_m5x guards those rows
  against itcm[] / itcm_gen and only at the 01FF8000 mirror. Host: ship path
  interpreted insns 12.1M -> 3.7M, first room 0.96M -> 0.12M. Remaining: 15
  addresses at the ov0-2 load point (02102220...) and 0211798C with no
  upstream body.
- m5x changes Fast-mode timing (generated bodies charge different cycles
  than the interpreter's 3/1 per instruction), so runs are not byte-identical
  to the no-m5x build: same scene, same objects and HUD, animation phase
  shifted (first room: the swaying column and floating pickup in front of the
  door sit at different points). Upstream bodies are the exact build's code.
- Item 2 step 1 (V48), measured and reverted: a painter-order compositor
  (one pass per BG) was exact but slower on PSP (17.2% vs 15.9% of the frame:
  the per-pixel loop stops at the first opaque layer, usually 3D). Kept: the
  original loop plus a short finish when BLDCNT has no second target, and
  the fast path calls render_line_check (M5_RENDER_CHECK=1 on host; host only
  composes snapshot frames, so use M5_SNAP_EVERY=3..5 for coverage).
- Guarded dispatch cache (V48, main.c gcache): ARM9 main-RAM pc -> the
  overlay0/m5x body the full lookup chose, valid while ram_range_gen over the
  union of every body covering pc (cov_lo..cov_hi, collected by both lookups)
  is unchanged; checked in dispatch_startup_bank and on runtime_link_dispatch's
  known-miss path (most dispatches arrive there). Host: byte-identical (first
  room and ship path, RAM + snapshots + logs); ship path 25.4M hits, m5x full
  lookups -95%.
- Slow-read census (host M5_SLOW_CENSUS=1, now also SLOW_ADDR by 64-byte
  block): first room per frame ~6.7k ARM9 main-RAM (run_cpu inline paths,
  irq_bios_return's 6 stack reads at 027E3F40 = ~254 IRQ returns/frame, HBlank
  IRQ on), ~11k ARM9 I/O (GXSTAT polling in ITCM 01FF94F8), ~2.2k ITCM, ~4.2k
  ARM7 WRAM.
- tools/build_m5_cached_host.py --m5x DIR: copies the m5x .inc files, adds
  -DM5_M5X, compiles DIR/m5x_bodies.c once to DIR/m5x_bodies.host.o (reused
  while newer than the bodies and lean_prelude.h).
- V48 bench b48e (round-3 m5x + dispatch gcache + reverted compositor with
  the no-backdrop short path): 40.95M PSP instructions / DS frame (b48c
  42.5M, b48b 61.5M). Top: render_composite_line 15.9%, bus_read_u32_slow
  7.2%, m5l_w32 4.6%, memcpy 4.4%, run_cpu 4.1%.
- Owner V47 hardware log (share MPH_M5_V47_FAST/mph_m5.log, 2026-12-25):
  cold boot -> menu -> gameplay to frame ~13680, STOP=NONE, but run with
  FAST_MODE OFF (slice 64) and GE3D OFF (CPU 3D, native size): that is the
  "really slow and pixelated". ~1 DS fps, 3D ~5 s of every 15 s. The start
  screen toggles were plain L / SELECT; V48 needs DOWN+L / DOWN+SELECT and
  logs START_OPTION. The run interpreted 64 entry points (26M insns) in
  overlays 1/2 (02102220 slot) plus 02046C1C/02046C3C (main): the V47 PSP
  set carries only overlays 0 and 4.
- m5x round 4 (build/v48/m5x-r4, 1768 bodies, 158 KB guest code, 0 missing):
  round-3 inputs + the owner log via --any-overlay (no RAM dump: keep every
  overlay spanning the body, byte guard picks at run time) + fresh
  nds_recompile of overlays 0/1/2 (build/v48/recomp/ov{0,1,2}.toml, seeds =
  upstream config entries + uncovered addresses; out-ov*/, --fresh-ov N:FILE)
  + fresh.toml seeds 02046C1C/02046C3C. Owner addresses land in upstream
  ov1/ov2 bodies.
- m5x round 5 (build/v48/m5x-r5, 2391 bodies, 181 KB guest, 0 missing): adds
  the round-4 ship run (rlI, --any-overlay) + its RAM; fresh.toml seeds
  0204747C 020474E0 02049160 020597D0 020597D4. Host: first room interp
  64K insns, ship path 2.59M (was 3.68M). STOP=NONE both.
- 2D layer-line cache (render_line.h, RENDER_BGC, lean builds): text BG lines
  reused across snapshots while engine, DISPCNT mode/base bits, BGxCNT,
  scroll, render_vram_gen (bumped at every vram_dirty_banks site and on state
  load), VRAMCNT and graphics_palette_writes are unchanged; empty lines are
  dropped from the merge; the diagnostic per-layer pixel count is off in lean
  builds. Plus a plain-3D early exit in the blend loop. Host: byte-identical
  (RAM, snapshots, logs) on both routes; M5_RENDER_CHECK dense >200k lines.
- Bench blind spot: under Unicorn the GE EDRAM reads back zeros, so every 3D
  pixel arrives opaque black with alpha 0 and takes the full blend path; the
  compositor share in earlier benches is overstated. pspbench.py now takes
  BENCH_EDRAM_OPAQUE=1 (EDRAM filled with stencil-31 pixels).
- V48 speed-test package on the share: MPH_M5_V48_SPEEDTEST (owner asked for
  a measuring run, 2026-12-25). Round 5 + cache + early exit + DOWN guard.
  PPSSPP: first room full/GE STOP=NONE, menu path to BEGIN GAME STOP=NONE.
- read_word: early exits for main RAM (not the literal pages 02004000 /
  02380000, not DTCM) and DTCM (non-I/O addresses), same results as the full
  chain. Vertices by pointer through gx3d_draw_triangle / body / facing and
  straight to gx3d_ge_triangle (old gcc memcpy'd each by-value Gx3dVertex).
  Host byte-identical both routes. Bench (BENCH_EDRAM_OPAQUE=1) 39.3M ->
  38.5M. Category split: guest ARM9 code 18%, memory bus 17%,
  scheduler/dispatch 16%, 2D compose 16%, 3D/math 13%, sound 5%.
- Bigger slices tried and rejected: M5_FAST_SLICE=1024 and 2048 run the
  first room fine but the ship path faults (BAD_READ, garbage PC ~frame
  6220). Keep 512.
- math_finish_sqrt: float estimate (+1 Newton step above 2^32) + exact
  integer correction, replacing the bit-pair loop (64-bit shifts are libgcc
  calls on MIPS); 107M-value test vs the loop, 0 differences.
- Bench (BENCH_EDRAM_OPAQUE=1) progression 2026-12-26: sqrt 36.8M; masked
  pending IRQ keeps the fast yield path (m5_update_fast_limit; resets in
  runtime_msr_cpsr, m5i_put/m5i_put_core and after the lean banks' inline
  MSR, which lean_banks.py now emits; host objects build/v48/hostlean3)
  37.0M (no measurable gain, exact); per-snapshot OBJ candidate list +
  empty-line skip 36.2M. All host byte-identical on both routes.
- Fixed a latent bug in the 2D layer-line cache: display capture composes
  single lines mid-frame through render_composite_line; the cache is now
  used only inside render_snapshot (render_bgc_on). The V48_SPEEDTEST package
  on the share predates this fix.
- GX FIFO DMA direct path (dma_bus.h, lean): main RAM -> 0x040004xx fixed dest, ram[] read + gx3d_write; 3D rows read in place and off-screen OBJ dropped from the list: bench 36.2M -> 34.7M -> 33.6M, host byte-identical, dense render checks both routes.
- Rejected: ending the slice when an immediate DMA starts (Fast mode). Bench 33.1M -> 34.6M (more scheduler round trips than polling saved). Reverted. Current best: bench48n (vertex in place + ITCM word read) 33.1M, host hostT, runs runT/rlT.
- Backward-branch yield gated by the fast limit (lean_prelude.h runtime_slice_yield macro; all lean banks recompiled: host objects build/v48/hostlean4) + exact skip of the SDK GX-DMA wait loop passes (main.c m5_dma_poll_skip, ITCM 01FF94AC/01FF94F8, bytes checked, not while interpreting): bench 33.1M -> 30.8M, host byte-identical both routes (hostV, runV/rlV).

## V48B (2026-12-26): V48 was too big for the PSP

- Owner: V48_SPEEDTEST gave a black screen and crashed on hardware (V33's
  symptom). psp-stage2 was EBOOT 33.8 MB / load 42.1 MB, over the hardware
  limits above (~32.7 / ~38.5 MB); PPSSPP does not enforce them.
- Cause: m5x_bodies.o (7.8 MB) held 1666 bodies that are text-identical to
  bodies already linked (ov0_p*, lean banks) under the un-prefixed name.
  tools/dedupe_m5x.py removes them and points M5X_BANK rows and references at
  the linked functions (guards/offsets unchanged). Output build/v48/m5x-dedup,
  stage build/v48/psp-stage3: EBOOT 28.5 MB, load 36.8 MB (text 27.97 MB).
- PPSSPP: first room (level, GE, full) to 8760 STOP=NONE, log and DS dumps
  identical to psp-stage2; title->menu path to 3300 identical. Only diff: 4
  pixels on the bottom row of the scaled PSP image (bilinear edge read).
  PSP free memory after load 15.4 MB -> 20.8 MB.
- Package: build/v48/pkg-fix/MPH_M5_V48B (share was not mounted).
- Rule: check psp-size and EBOOT size against the limits before every
  package. Always run dedupe_m5x.py after build_m5x_bank.py.

## V58 (2026-12-30): hand-native SDK routines, MSR limit, package MPH_M5_V58_HAND

- Since V57: float UVs on the GE transform path (V57 shimmer / missing
  triangles), ARM7 WRAM direct path (M5O7_R/W), hand-native NitroSDK
  OS_LockMutex 02087198 / OS_TryLockMutex 0208706C / OS_UnlockMutex 02087128
  (folded OSi_EnqueueTail, OSi_DequeueItem, empty-queue OS_WakeupThread) and
  MTX_Concat43 01FF8C2C (tools/hand_gen.py emits straight-line bodies with
  the generated code's exact cycles). native_hand.h M5H_ENTER/M5H_LEAVE
  reproduce a folded call's return hint and entry poll; hand macros may
  `goto` kept labels of their generated function for uncommon paths.
- Inline MSR: M5N_MSR_LIMIT() drops the fast limit only if I is clear and an
  IRQ is pending (m5_irq_pending, exported from main.c). M5_MSR_EXACT=1
  (host) / autotest msrexact=1 restores the old rule.
- Host checks (objects build/native/perfB = old hand list, perfH = new):
  room walk + gunship landing (build/native/run_ship.sh) byte-identical for
  hand vs no hand and MSR exact vs new (only the hand_calls counter differs).
  Scheduler census line SCHED (host): windows ~2019 cycles; long slices
  4096/8192 keep pictures and landing but bench gains only 1.3%: kept 2048.
- entries.txt += 02115BCC..02115CD8 (ov002 02115B18 mid-function PCs).
- PSP stage build/native/psp-stage58 (9 min with -DM5N_OOL): EBOOT 11.2 MB.
  PPSSPP: room walk pictures identical to the pre-hand stage, title->menu
  DS screens identical. Bench root-level2 (penalty 200): V57 74.6M est
  cycles/frame, V58 pre-hand 66.6M, V58 61.1M (-18% vs V57).
- Package build/v58/pkg/MPH_M5_V58_HAND (local; share not mounted).

## V59 (2026-12-30): m5x round 7 + DS mixer on the Media Engine
* Slowdown fix: build/v48/m5x-r7 = r6 + 297 bodies for every PC in the V58
  HW log (tools/build_m5x_bank.py ... --any-overlay build/v58/hw-V58.log
  with the old out-fresh/out-ov*/out-itcm outputs: missing=0), leaned with
  tools/lean_banks.py 9, merged by the new tools/merge_m5x.py, deduped to
  build/v48/m5x-r7-dedup (861 kept). entries.txt +103 HW PCs. Host walk
  interp insns 143,759 -> 2,975; pictures identical; landing identical.
  Bench room 61.1M -> 58.0M est cycles/frame.
* m5-probe/me_sound.h (+ me_sound_state.h, me_stub.S): sound_bus.h is
  included a second time with me_ prefixed names (SND_INSTANCE_ME,
  SND_STATE_HEADER) and runs on the ME from an event queue (register
  writes with ARM7 time + "mix to now" markers every 16 samples; cache
  writeback/invalidate markers twice a frame). The main CPU keeps the
  registers and a closed-form predictor of channel/capture timer, position
  and busy bits (me_snd_advance). Host: M5_ME_SOUND=1|2 (+M5_ME_SOUND_WAV);
  mode 2 checks predictor vs second mixer at each access: 0 mismatches,
  WAV sample-identical to the normal mixer, all walk snapshots identical.
  PSP: present_psp.h psp_me_start loads mediaengine.prx (DaedalusX64,
  build/v59/me) next to the EBOOT, Fast mode + sound on only; falls back to
  the main-CPU mixer. autotest: sound=1 keeps sound, me=0 disables the ME.
  PPSSPP --me-core: ME runs, walk pictures identical to V58b.
* Not done: ARM7 CPU on the ME (bench 4.6%, HW 5-9%; the runtime is single
  threaded: CurCPU/g_runtime_cycles/bus state shared; needs a per-CPU
  context split + non-coherent cache protocol for all shared DS memory).
* Package build/v59/pkg/MPH_M5_V59_ME on the share.

## V60 (2026-12-30): HBlank fix
- Late slowdown = HBlank IRQ on every scanline (game enables DISPSTAT bit 4 at the scan-visor tutorial; handler 0200720C does a per-line master-brightness wave). Each IRQ wakes a waiting thread: two full OS context switches, ~127k PSP cycles per scanline.
- Fast mode: `m5_hblank_stride` (default 32; host `M5_HBLANK_STRIDE`, autotest `hblank=`; 1 = exact). The renderer samples display registers once at line 192, so only line 191 matters and it is kept.
- Also: frameless m5o_* memory helpers; ARM9 GX register writes go straight to gx3d_write.
- Bench (PENALTY=200): late (visor state, 9440) 102.1M -> 41.9M est cycles/frame; first room 60.7M -> 58.0M.
- Checks: host visor route snapshots identical stride 1 vs 32; host walk + landing identical; PPSSPP visor route + room walk dumps identical to V59.
- Package: build/v60/pkg/MPH_M5_V60_HBLANK.

## V63 (2026-12-31): smaller generated ARM9 code, package MPH_M5_V63_SMALLCODE (local)
- tools/native_banks.py (fast mode, flags to turn each off: --no-fused-calls, --no-fused-returns,
  --no-mem-helpers, --no-kld):
  * BL sites: push hint + spill + runtime_link_call + unwind/R15 checks -> main.c m5n_call/m5n_callf
    (which also flush the cycle count and pack the CPSR flags).
  * BX returns: one shared block per function (spill, runtime_call_should_return, else dispatch);
    the hint lookup now sees the T bit the BX set, as the lean code did.
  * LDR/LDRH/STR/STRH: M5N_LDR32/LDRH/STR32/STRH (native_prelude.h); -DM5N_OOL -> main.c
    m5o_ldr32/m5o_ldrh/m5o_str32/m5o_strh do the rotate/mask.
  * Constant-address LDR (literal pools, ~40% of word loads): M5N_KLD(seg, off) on 32 KB segment
    symbols m5_ram_kN (asm .set in main.c, m5_ram nocommon). main.c logs M5_KRAM_DTCM_OVERLAP if DTCM
    ever covers 02000000-023FFFFF.
- Text 11.23 -> 9.13 MB (bank 07: 580 -> 447 KB). Link order redone (tools/bench/layopt, build/v63/link_order.txt).
- Host (build/native/hostV63, banks and main with -DM5N_OOL via NATIVE_HOST_EXTRA / M5_HOST_MAIN_DEFINES):
  walk and landing state identical to R8 (only dispatch counters differ). PPSSPP walk + visor dumps identical to V62.
- Bench est cycles/frame V61 -> V63: room 56.0/57.7 -> 53.6/54.7 M, visor 41.2/40.7 -> 38.4/38.4 M.
- Tried, not kept: pasting push+link call into m5n_call (-0.7% insns, layout shift cost more).

## V64 (2026-12-31): GE overlaps CPU + inline IRQ helpers, package MPH_M5_V64_GEFENCE (on share with V63)
- V63 HW log: slow scenes ~7 fps, arm9 ~65%, GE wait ~20% (~56 ms per 3D frame at sceGeListSync in VBlank publish).
- GE side (gx3d_ge.h, present_psp.h, render2d.h): no sceGeListSync at publish. Each 3D list ends with a fence
  pixel at GE3D_FENCE slot 2+buffer; the CPU waits only when reusing that buffer, on readback, and in
  psp_present_idle. 250 ms timeout -> sceGeDrawSync, counted as fence_to= in GE3D_PERF. Textures swizzled,
  GU_NEAREST (DS-like). autotest gesync=1 / texlinear=1 / swizzle=0 restore the old behaviour.
- CPU side: OS_DisableIrq/RestoreIrq/EnableIrq inlined at 206 fused BL sites (native_hand.h M5H_SITE_*,
  native_banks.py IRQ_LEAVES); M5N_LEAF_ADMIT inline slot check. Host walk + landing byte-identical to V63.
- PPSSPP: texlinear=1 dumps identical to V63 on walk and visor routes; default (nearest) changes only 3D texels.
- Bench (tools/bench/pspbench.c, BENCH_PENALTY=200): room 55.4M vs V63 54.8M, visor 38.4M both; the bench
  does not model GE overlap, so V64's gain shows only on hardware. pspbench's sceGeListEnQueue stub now
  whitens fence slots 0-3 (was 0-1, which made every V64 3D fence time out).
- Stage build/native/psp-stage64 (linkfile from V63; imiss unchanged so no layopt rerun).
