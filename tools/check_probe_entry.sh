#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/entry-audit logs
includes=(-Ivendor/ndsrecomp/recompiler/armv4t
          -Ivendor/ndsrecomp/external/arm-recomp-core/common
          -Ivendor/MetroidPrimeHuntersRecomp/generated/recomp)
flags=(-std=gnu99 -O0 -g -fsanitize=undefined -fno-sanitize-recover=all)
gcc "${flags[@]}" "${includes[@]}" -DPROBE_HOST_TEST -c probe/main.c -o build/entry-audit/main.o
objects=(build/entry-audit/main.o)
for shard in 29 00 01 02; do
    name="mph_arm9_ov002_${shard}"
    gcc "${flags[@]}" "${includes[@]}" -DNDS_STATIC_CPU=0 -c \
        "vendor/MetroidPrimeHuntersRecomp/generated/recomp/${name}.c" \
        -o "build/entry-audit/${name}.o"
    objects+=("build/entry-audit/${name}.o")
done
gcc "${flags[@]}" "${includes[@]}" -DNDS_STATIC_CPU=1 -c \
    vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_02.c \
    -o build/entry-audit/mph_arm7_02.o
objects+=(build/entry-audit/mph_arm7_02.o)
gcc "${flags[@]}" "${objects[@]}" -o build/entry-audit/probe
build/entry-audit/probe | tee logs/probe-entry-host.txt
