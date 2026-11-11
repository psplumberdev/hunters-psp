#!/usr/bin/env bash
# Compile synthetic upstream ARM fixtures, not Hunters game code.
# The legacy SDK needs to run outside the restricted executable sandbox.
set -euo pipefail
hunters_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
hunters_sdk=/home/pspdev/minpspw-sdk
hunters_libs=/home/pspdev/oot-build-tools/root/usr/lib
export LD_LIBRARY_PATH="$hunters_libs:$hunters_libs/i386-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
hunters_fixture="$hunters_root/build/recompiler/codegen_golden_work/static_bank/out"
hunters_includes=(
    "-I$hunters_root/vendor/ndsrecomp/recompiler/armv4t"
    "-I$hunters_root/vendor/ndsrecomp/external/arm-recomp-core/common"
)
mkdir -p "$hunters_root/logs" "$hunters_root/build"
hunters_log="$hunters_root/logs/psp-codegen-check.log"
exec > >(tee "$hunters_log") 2>&1
trap 'echo "PSP codegen check: FAIL (line $LINENO)"' ERR
"$hunters_sdk/bin/psp-gcc" --version
for part in codegen_golden_static_bank codegen_golden_static_bank_dispatch; do
    "$hunters_sdk/bin/psp-gcc" -std=gnu99 -O2 -DNDS_STATIC_CPU=0 \
        "${hunters_includes[@]}" -c "$hunters_fixture/$part.c" \
        -o "$hunters_root/build/$part.psp.o"
    file "$hunters_root/build/$part.psp.o"
    size "$hunters_root/build/$part.psp.o"
done
# Keep the common header usable by the desktop C and C++ consumers as well.
gcc -std=c99 -O2 -DNDS_STATIC_CPU=0 "${hunters_includes[@]}" \
    -c "$hunters_fixture/codegen_golden_static_bank.c" \
    -o "$hunters_root/build/host-codegen-smoke.o"
printf '#include "runtime_arm.h"\n' | \
    g++ -x c++ -std=c++20 "${hunters_includes[@]}" -fsyntax-only -
echo 'PSP codegen check: PASS (compile only; no runtime linking or hardware run)'
