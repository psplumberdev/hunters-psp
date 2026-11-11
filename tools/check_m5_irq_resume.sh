#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# Reuse the generated CPU objects from check_m5_startup.sh; compile this
# regression afresh so results cannot come from a stale probe binary.
flags=(-std=gnu99 -O0 -g -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all)
inc=(-Ivendor/ndsrecomp/recompiler/armv4t -Ivendor/ndsrecomp/external/arm-recomp-core/common)
gcc "${flags[@]}" "${inc[@]}" -c m5-probe/test_irq_resume.c -o build/m5-ime/test_irq_resume.o
gcc "${flags[@]}" -Wl,--gc-sections build/m5-ime/test_irq_resume.o build/m5-ime/arm9.o build/m5-ime/arm7.o build/m5-ime/arm7_01.o build/m5-ime/arm7_wram_alias.o build/m5-ime/division.o -o build/m5-ime/test_irq_resume
build/m5-ime/test_irq_resume | tee logs/m5-irq-resume.txt
