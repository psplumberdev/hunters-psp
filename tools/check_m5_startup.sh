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
for unit in main test_ime test_irq_resume test_startup_continue test_vram test_ipc; do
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
# The original null archive callback must now execute and return.
# The longer window executes overlays and reaches the next unregistered callback.
status=0
build/m5-ime/main > logs/m5-ime-host.txt || status=$?
test "$status" = 1
grep -q 'STARTUP_IRQ_SOURCE=ROM_ONLY_NO_INJECTION' logs/m5-ime-host.txt
grep -q 'REJECTED_ENTRY=0 STARTUP_FAULTS=1' logs/m5-ime-host.txt
grep -q '^VRAM_FIXTURE PASS BANKS=9/9 WRITES=36$' logs/m5-ime-host.txt
grep -q 'ARM7_CALL_027E8B50 entries=1 returns=1' logs/m5-ime-host.txt
grep -q 'ARM9_CALL_020663C4 entries=1 returns=1' logs/m5-ime-host.txt
grep -q 'SAVE_SPI transfers=90 dirty=0 status=00 VOLATILE=1' logs/m5-ime-host.txt
grep -q '^BENCHMARK .*guest_instructions=48665263 .*windows=1024 limit=256000000$' logs/m5-ime-host.txt
grep -q 'STOP=UNSUPPORTED_FALLTHROUGH CPU=ARM9' logs/m5-ime-host.txt
grep -q 'ARCHIVE_CALLBACK entries=1415 returns=1415' logs/m5-ime-host.txt
grep -q 'GUARDED_CODE dispatches=555511 OVERLAYS=0,4 BYTE_GUARD=1' logs/m5-ime-host.txt
grep -q 'CARD starts=6120 words=465098 completed=6120' logs/m5-ime-host.txt
grep -q 'VRAM attempts=335872 mapped_writes=167936 control_writes=68' logs/m5-ime-host.txt
grep -q 'AT_PC=0212521C ADDRESS_OR_TARGET=02125220' logs/m5-ime-host.txt
cat logs/m5-ime-host.txt
