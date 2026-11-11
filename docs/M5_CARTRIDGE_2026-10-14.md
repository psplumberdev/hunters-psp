# v14 cartridge boot and overlay-load result

The user reported v13's IRQ handler return, 167936 VRAM writes, 24 save SPI
transfers, and ARM9 null call at 0208B650. These fields match the host trace;
this confirms that diagnostic boundary on PSP, not game boot. The v13 bundle
and source are preserved in checkpoints/m5-v13-hardware-confirmed/.

Voxel was previously unmounted, not actually empty. Once mounted, the original
USA ROM was reverified against the pinned SHA256. The extractor now supplies
its 0x170-byte header and the complete game.nds alongside the two CPU images.

## Changes and reference basis

- Header mirror at 027FFE00 plus chip ID, CRC and boot mirrors follow pinned
  ndsrecomp runner/src/direct_boot.cpp. DSVita src/lib.rs independently copies
  the same header and boot mirrors. The chip ID is 0x3FC2, derived from this
  64 MiB ROM using ndsrecomp io.cpp; DSVita's fixed 0x1FC2 was not copied.
- DTCM c9,c1,0 readback follows pinned cp15.cpp (base plus nonzero-size bit).
  The two supported 16 KiB mappings, 03000000 and 027E0000, now move the same
  backing storage, and the IRQ handler pointer follows the active mapping.
  Unsupported mappings still stop. Tests check byte/halfword accesses,
  relocation, old-window removal and ARM7 isolation.
- card_bus.h adapts normal-mode B7 file reads and B8 chip-ID responses from
  ndsrecomp io.cpp. It models block size, command latching, ready deadlines,
  per-word pacing, completion IRQ and enable/SPI-mode guards. DSVita
  src/core/memory/cartridge.rs supplied a second protocol reference.
  Low-address redirection, ROM-size masking and bounded tail reads follow
  ndsrecomp. Other commands and non-32-bit ROMCTRL writes stop explicitly.
- Full ROM is checked by streaming FNV on launch; extraction and packaging
  also require the original SHA256. Only a 16 KiB response buffer plus a
  temporary 4 KiB verification buffer is used, not a 64 MiB allocation.
  The file is read-only. Save-chip contents remain volatile.
- The default diagnostic now runs up to 128 bounded scheduler windows with a
  32-million instruction guard. Host --short retains the old 32-window run.
  --dump-overlay writes a local snapshot for byte comparison at the stop.

This remains a partial runtime: cartridge DMA triggering/EXMEM ownership,
encrypted cartridge boot, full firmware/device state, video timing and game
rendering are not established by these tests. The current successful ROM path
uses ARM9 programmed I/O. Existing instruction costs remain approximate.

## Evidence

The header alone exposed an unimplemented DTCM read; adding DTCM state then
exposed a ROMCTRL polling loop because all cartridge reads returned zero.
Implementing actual transfers cleared the original null callback. The short
window completes without faults (124 callback entries, 123 returns, one call
still in flight). The longer/default run reaches:

```
ARM9 INSN=25127644; ARM7 INSN=4151303
ARCHIVE_CALLBACK entries=870 returns=870
CARD starts=3959 words=259102 completed=3959 CMD=B8 ADDR=00000000
SAVE_SPI transfers=24 dirty=0 status=00 VOLATILE=1
STOP=UNSUPPORTED_EXCHANGE CPU=ARM9
AT_PC=02007ACC ADDRESS_OR_TARGET=021244A4
VRAM attempts=335872 mapped_writes=167936 control_writes=27
BOOT_RESULT BLOCKED
```

`build/m5-ime/main --dump-overlay` captures 282944 bytes at 02102220. Every
byte equals the verified decompressed overlay 0. Both SHA1 values are
5983749ec5c2982e54a10e5f1107ef92b86342b0, with zero differing bytes:
logs/m5-v14-overlay-identity.json. The game itself loaded/decompressed this
image through the implemented ROM path; it was not preloaded as an overlay
fixture. The next entry exists in generated/recomp/mph_arm9_ov000_15.c.

Next work: admit the overlay's generated code with an identity guard and its
required dependencies, respecting overlapping overlay address ranges. Do not
register all overlays simultaneously by address alone. No game image yet.

## Validation and artifact

`bash tools/check_m5_startup.sh` PASS under UBSan, including IME/CP15, return
hints, IRQ resume, autoload plus real header mirrors, VRAM, IPC, save-chip
reference parity and cartridge timing/ROM-address tests. Six ELF/SFO memory
tests PASS. Logs: m5-v14-host-check.txt, m5-card-test.txt, m5-cart-reference.txt.
The longer run is intentionally blocked at the verified overlay boundary;
it is not a successful game boot.

PSP rebuilt with the legacy SDK outside the sandbox. Compiler/link flags and
generated objects are unchanged from v13; main and metadata were rebuilt via
`make -C m5-probe -W Makefile PARAM.SFO` and
`make -C m5-probe -o Makefile -j2` in the SDK environment. Full rebuild remains
available through tools/build_m5_psp.sh. Packaging validates the embedded ELF,
loader metadata, expanded memory request, private ROM hash and every ZIP file.

EBOOT SHA256: `c832f657c220a7951aafcc67fd49f1ddf79f145c904e7284ef3ba3d70f4d0cc8`.
ELF load footprint: 36453276 bytes; expanded-memory headroom:
17024076 bytes. Package: build/MPH_M5_VRAM_CHECK.zip.
Hardware v14 PENDING. Copy the entire folder, including the new header.bin
and game.nds files; copying EBOOT.PBP alone is insufficient.
