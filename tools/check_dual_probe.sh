#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/dual-fixture logs
python3 tools/generate_dual_fixture.py > logs/dual-generation.txt 2>&1
incs=(-Ivendor/ndsrecomp/recompiler/armv4t -Ivendor/ndsrecomp/external/arm-recomp-core/common)
flags=(-std=gnu99 -O1 -g -fsanitize=undefined -fno-sanitize-recover=all)
gcc "${flags[@]}" "${incs[@]}" -DPROBE_HOST_TEST -Wall -Wextra -c dual-probe/main.c -o build/dual-fixture/main.o
gcc "${flags[@]}" "${incs[@]}" -DNDS_STATIC_CPU=0 -c build/dual-fixture/dual_arm9.c -o build/dual-fixture/arm9.o
gcc "${flags[@]}" "${incs[@]}" -DNDS_STATIC_CPU=1 -c build/dual-fixture/dual_arm7.c -o build/dual-fixture/arm7.o
gcc "${flags[@]}" build/dual-fixture/{main,arm9,arm7}.o -o build/dual-fixture/test
build/dual-fixture/test | tee logs/dual-host.txt
for injection in skip-arm7 bad-pc bad-clock; do
    if build/dual-fixture/test "--$injection" > "logs/dual-negative-$injection.txt" 2>&1; then
        echo "FAIL: $injection was accepted"
        exit 1
    fi
    grep -q '^DUAL_RESULT FAIL$' "logs/dual-negative-$injection.txt"
    echo "Fault injection rejected: $injection"
done
