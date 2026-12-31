#!/usr/bin/env bash
# Compile current diagnostic sources, reusing unchanged UBSan guest-bank objects.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
stage=${1:?source stage required}
output=${2:?output directory required}
mkdir -p "$output" "$stage/build"
inc=(-I"$root/vendor/ndsrecomp/recompiler/armv4t" -I"$root/vendor/ndsrecomp/external/arm-recomp-core/common")
flags=(-std=gnu99 -O1 -g0 -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all)
read -r -a extra_flags <<< "${M5_TEST_CFLAGS:-}"
flags+=("${extra_flags[@]}")
objects=()
for name in arm9 arm9_04 arm9_05 arm9_06 arm9_07 arm9_08 arm9_09 arm9_10 arm9_11 arm9_12 arm9_15 arm7 arm7_03 arm7_01 arm7_wram_alias arm7_mainram_alias_00 arm7_mainram_alias_01 overlay0; do
    objects+=("$root/build/m5-link/$name.o")
done
gcc "${flags[@]}" "${inc[@]}" -DNDS_STATIC_CPU=1 -c "$stage/division.c" -o "$output/division.o"
objects+=("$output/division.o")
read -r -a units <<< "${M5_CURRENT_UNITS:-test_math_widths test_gx3d_regression test_gx3d_texture test_gx3d_texture_mmio test_graphics_composition test_execution_control test_timer_execution test_sound_tables test_gx3d test_display test_obj_mapping test_dma main}"
for unit in "${units[@]}"; do
    echo "BUILD $unit"
    gcc "${flags[@]}" "${inc[@]}" -DPROBE_HOST_TEST -c "$stage/$unit.c" -o "$output/$unit.o"
    link_objects=("${objects[@]}")
    case "$unit" in
        test_math_widths|test_gx3d_regression|test_gx3d_texture|test_gx3d_texture_mmio|test_graphics_composition|test_execution_control|test_timer_execution|test_sound_tables|test_gx3d|test_display|test_obj_mapping|test_dma|test_display_capture|test_startup_links|test_touch) link_objects=();;
    esac
    gcc "${flags[@]}" -Wl,--gc-sections,--no-keep-memory "$output/$unit.o" "${link_objects[@]}" -o "$output/$unit"
    if [[ $unit == main && ${M5_BUILD_ONLY:-0} == 1 ]]; then continue; fi
    echo "RUN $unit"
    (cd "$stage" && "$output/$unit") | tee "$output/$unit.log"
done
