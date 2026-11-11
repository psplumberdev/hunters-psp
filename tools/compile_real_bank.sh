#!/usr/bin/env bash
# Compile one real ROM-derived Hunters bank with the legacy PSP compiler.
# This is a compiler/object milestone only; it does not link or run the game.
set -euo pipefail
hunters_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
hunters_src="$hunters_root/vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_29.c"
hunters_out="$hunters_root/build/mph_arm9_ov002_29.psp.o"
hunters_log="$hunters_root/logs/real-overlay-psp-compile-fixed.log"
hunters_sdk=/home/pspdev/minpspw-sdk
hunters_libs=/home/pspdev/oot-build-tools/root/usr/lib
export LD_LIBRARY_PATH="$hunters_libs:$hunters_libs/i386-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
test -f "$hunters_src"
mkdir -p "$hunters_root/build" "$hunters_root/logs"
"$hunters_sdk/bin/psp-gcc" -std=gnu99 -O2 -DNDS_STATIC_CPU=0 -w \
    -I"$hunters_root/vendor/ndsrecomp/recompiler/armv4t" \
    -I"$hunters_root/vendor/ndsrecomp/external/arm-recomp-core/common" \
    -I"$hunters_root/vendor/MetroidPrimeHuntersRecomp/generated/recomp" \
    -c "$hunters_src" -o "$hunters_out" > "$hunters_log" 2>&1
test ! -s "$hunters_log"
file "$hunters_out"
size "$hunters_out"
echo 'Real ROM-derived bank PSP compile: PASS'
echo 'Scope: relocatable object only; no runtime link or PSP execution yet.'
