#!/usr/bin/env bash
# Fast iteration using the existing UBSan base-bank cache. Full suite remains
# tools/check_m5_startup.sh. Nonzero diagnostic stops are recorded, not hidden.
set -euo pipefail
cd "$(dirname "$0")/.."
inc=(-Ivendor/ndsrecomp/recompiler/armv4t -Ivendor/ndsrecomp/external/arm-recomp-core/common)
flags=(-std=gnu99 -O0 -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all)
if [ ! -s build/m5-link/overlay0.o ] || [ m5-probe/overlay0.c -nt build/m5-link/overlay0.o ]; then
    gcc "${flags[@]}" "${inc[@]}" -DNDS_STATIC_CPU=0 -c m5-probe/overlay0.c -o build/m5-link/overlay0.o
fi
gcc "${flags[@]}" -g "${inc[@]}" -DPROBE_HOST_TEST -c m5-probe/main.c -o build/m5-ime/main.o
gcc -fsanitize=undefined -Wl,--gc-sections,--no-keep-memory build/m5-ime/main.o build/m5-ime/division.o build/m5-link/*.o -o build/m5-ime/main
status=0
build/m5-ime/main --dump-overlay > logs/m5-candidate-host.txt || status=$?
cat logs/m5-candidate-host.txt
test "$status" -le 1
grep -q '^BOOT_RESULT ' logs/m5-candidate-host.txt
