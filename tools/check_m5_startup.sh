#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/m5-ime build/m5-link logs
inc=(-Ivendor/ndsrecomp/recompiler/armv4t -Ivendor/ndsrecomp/external/arm-recomp-core/common)
flags=(-std=gnu99 -O0 -g -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all)
python3 tools/generate_m5_banks.py --check
python3 tools/generate_m5_overlay.py --check
objects=()
for bank in arm9:arm9_00 arm9_04:arm9_04 arm9_05:arm9_05 arm9_06:arm9_06 arm9_07:arm9_07 arm9_08:arm9_08 arm9_09:arm9_09 arm9_10:arm9_10 arm9_11:arm9_11 arm9_12:arm9_12 arm9_15:arm9_15 arm7:arm7_00 arm7_03:arm7_03 arm7_01:arm7_01 arm7_wram_alias:arm7_wram_alias_00 arm7_mainram_alias_00:arm7_mainram_alias_00 arm7_mainram_alias_01:arm7_mainram_alias_01; do
    name=${bank%%:*}; source="vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_${bank#*:}.c"
    object="build/m5-ime/$name.o"
    static_cpu=1; if [[ "$name" == arm9* ]]; then static_cpu=0; fi
    if [ ! -f "$object" ] || [ "$source" -nt "$object" ] ||
       [ vendor/ndsrecomp/recompiler/armv4t/runtime_arm.h -nt "$object" ] ||
       [ "${M5_REBUILD_BANKS:-0}" = 1 ]; then
        gcc "${flags[@]}" "${inc[@]}" -DNDS_STATIC_CPU="$static_cpu" -c "$source" -o "$object"
    fi
    # Preserve debug originals; stripped link copies reduce peak memory.
    # Force M5_REBUILD_BANKS=1 when changing compiler flags or toolchain.
    link_object="build/m5-link/$name.o"
    if [ ! -s "$link_object" ] || [ "$object" -nt "$link_object" ]; then
        objcopy --strip-debug "$object" "$link_object"
    fi
    objects+=("$link_object")
done
gcc "${flags[@]}" "${inc[@]}" -DNDS_STATIC_CPU=1 -c m5-probe/division.c -o build/m5-ime/division.o
objects+=(build/m5-ime/division.o)
# Generated overlay bodies are selected separately to keep the PSP footprint bounded.
if [ ! -s build/m5-link/overlay0.o ] || [ m5-probe/overlay0.c -nt build/m5-link/overlay0.o ]; then
    gcc "${flags[@]}" -g0 "${inc[@]}" -DNDS_STATIC_CPU=0 -c m5-probe/overlay0.c -o build/m5-link/overlay0.o
fi
objects+=(build/m5-link/overlay0.o)
for unit in main test_ime test_irq_resume test_startup_continue test_vram test_ipc test_display test_dma test_gx3d; do
    gcc "${flags[@]}" "${inc[@]}" -DPROBE_HOST_TEST -c "m5-probe/$unit.c" -o "build/m5-ime/$unit.o"
    executable=build/m5-ime/regression
    if [ "$unit" = main ]; then executable=build/m5-ime/main; fi
    gcc "${flags[@]}" -Wl,--gc-sections,--no-keep-memory "build/m5-ime/$unit.o" "${objects[@]}" -o "$executable"
    if [ "$unit" != main ]; then "$executable" | tee "logs/m5-$unit.txt"; fi
done
g++ -std=c++17 -fsanitize=undefined -fno-sanitize-recover=all \
    m5-probe/test_cart_reference.cpp vendor/ndsrecomp/runner/src/cart_backup.cpp \
    -o build/m5-cart-reference
build/m5-cart-reference | tee logs/m5-cart-reference.txt
gcc -std=c99 -fsanitize=undefined -fno-sanitize-recover=all m5-probe/test_card.c -o build/m5-card-test
build/m5-card-test | tee logs/m5-card-test.txt
# The bounded continuation must exhaust its diagnostic window without a
# missing-body or rejected-entry fault and must produce real geometry coverage.
status=0
build/m5-ime/main > logs/m5-ime-host.txt || status=$?
test "$status" = 0
grep -q 'STARTUP_IRQ_SOURCE=ROM_ONLY_NO_INJECTION' logs/m5-ime-host.txt
grep -q 'REJECTED_ENTRY=0 STARTUP_FAULTS=0' logs/m5-ime-host.txt
grep -q '^VRAM_FIXTURE PASS BANKS=9/9 WRITES=36$' logs/m5-ime-host.txt
grep -q 'ARM7_CALL_027E8B50 entries=1 returns=1' logs/m5-ime-host.txt
grep -q 'ARM9_CALL_020663C4 entries=1 returns=1' logs/m5-ime-host.txt
grep -Eq 'SAVE_SPI transfers=[1-9][0-9]* dirty=1 status=00 VOLATILE=1' logs/m5-ime-host.txt
grep -Eq '^BENCHMARK .*guest_instructions=[1-9][0-9]* .*windows=272 limit=68000000$' logs/m5-ime-host.txt
grep -q '^STOP=NONE CPU=ARM9$' logs/m5-ime-host.txt
grep -q 'ARCHIVE_CALLBACK entries=1415 returns=1415' logs/m5-ime-host.txt
grep -Eq '^GUARDED_CODE dispatches=[1-9][0-9]* OVERLAYS=0,4 BYTE_GUARD=1$' logs/m5-ime-host.txt
grep -Eq 'CARD starts=[1-9][0-9]* words=[1-9][0-9]* completed=[1-9][0-9]* CMD=' logs/m5-ime-host.txt
grep -Eq '^VRAM attempts=[1-9][0-9]* mapped_writes=[1-9][0-9]* control_writes=[1-9][0-9]*$' logs/m5-ime-host.txt
grep -q '^AT_PC=00000000 ADDRESS_OR_TARGET=00000000$' logs/m5-ime-host.txt
grep -Eq '^DMA starts=[1-9][0-9]* completed=[1-9][0-9]* units=[1-9][0-9]*$' logs/m5-ime-host.txt
grep -Eq '^IPC SEND9=[1-9][0-9]* RECV7=[1-9][0-9]* SEND7=[1-9][0-9]* RECV9=[1-9][0-9]*$' logs/m5-ime-host.txt
grep -Eq '^IMAGE_RESULT (NONUNIFORM|UNIFORM)_CAPTURE ENGINE=[01]$' logs/m5-ime-host.txt
# The CPU geometry path must produce a bounded frame with active clipping,
# culling and viewport state; pending FIFO parameters remain a hard failure.
grep -Eq 'GX3D CPU fifo_words=[1-9][0-9]* .*commands=[1-9][0-9]* .*vertices=[1-9][0-9]* .*triangles=[1-9][0-9]* .*pending=0' logs/m5-ime-host.txt
grep -Eq 'GX3D CPU attempts=[1-9][0-9]* reject_w=0 reject_clip=[0-9]+ reject_cull=[0-9]+ .*swaps=[1-9][0-9]* viewport=0,0,256,192' logs/m5-ime-host.txt
grep -Eq '^GX3D FRAME published=[1-9][0-9]* budget_hits=0 ' logs/m5-ime-host.txt
grep -q 'UNSUPPORTED_A=0 UNSUPPORTED_B=0' logs/m5-ime-host.txt
cat logs/m5-ime-host.txt
