#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/m5-vram-reference logs
flags=(-O1 -g -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all)
runner=vendor/ndsrecomp/runner/src
inc=(-I"$runner" -Ivendor/ndsrecomp/recompiler/armv4t -Ivendor/ndsrecomp/external/arm-recomp-core/common)
for source in "$runner/vram.cpp" m5-probe/vram_reference.cpp; do
    object="build/m5-vram-reference/$(basename "${source%.cpp}").o"
    g++ -std=c++20 "${flags[@]}" "${inc[@]}" -c "$source" -o "$object"
done
gcc -std=gnu99 "${flags[@]}" "${inc[@]}" \
    -c m5-probe/test_vram_reference.c -o build/m5-vram-reference/test.o
g++ "${flags[@]}" -Wl,--gc-sections build/m5-vram-reference/*.o \
    -o build/m5-vram-reference/test
build/m5-vram-reference/test | tee logs/m5-vram-reference.txt
