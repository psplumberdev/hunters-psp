#!/usr/bin/env bash
set -euo pipefail

repo_dir=$(cd "$(dirname "$0")/.." && pwd)
recompiled="$repo_dir/build/bank-recovery-v076/recompiled"
out_dir="$repo_dir/build/bank-recovery-v076/runtime-link-test"
mkdir -p "$out_dir"

cc_bin=${CC:-cc}
inc1="-I$repo_dir/vendor/ndsrecomp/recompiler/armv4t"
inc2="-I$repo_dir/vendor/ndsrecomp/external/arm-recomp-core/common"
cflags=(-std=c11 -O0 -ffunction-sections -fdata-sections "$inc1" "$inc2")

arm7_base="$recompiled/recovered_coverage_arm7_037fd000_f4815851"
arm9_base="$recompiled/recovered_coverage_arm9_0214c000_14e5065a"

"$cc_bin" "${cflags[@]}" -c "$repo_dir/tools/recovered_bank_runtime_link_test.c" -o "$out_dir/test.o"
"$cc_bin" "${cflags[@]}" -c "$arm7_base"_00.c -o "$out_dir/arm7_00.o"
"$cc_bin" "${cflags[@]}" -c "$arm7_base"_01.c -o "$out_dir/arm7_01.o"
"$cc_bin" "${cflags[@]}" -c "$arm7_base"_dispatch.c -o "$out_dir/arm7_dispatch.o"
"$cc_bin" "${cflags[@]}" -c "$arm9_base"_00.c -o "$out_dir/arm9_00.o"
"$cc_bin" "${cflags[@]}" -c "$arm9_base"_01.c -o "$out_dir/arm9_01.o"
"$cc_bin" "${cflags[@]}" -c "$arm9_base"_dispatch.c -o "$out_dir/arm9_dispatch.o"

# The harness intentionally does not execute guest instructions.  Ignore the
# generated bodies' runtime imports while proving that their real function
# addresses and guarded dispatch tables are present in one executable.
"$cc_bin" "$out_dir/test.o" \
    "$out_dir/arm7_00.o" "$out_dir/arm7_01.o" "$out_dir/arm7_dispatch.o" \
    "$out_dir/arm9_00.o" "$out_dir/arm9_01.o" "$out_dir/arm9_dispatch.o" \
    -no-pie -Wl,--unresolved-symbols=ignore-all -Wl,--gc-sections \
    -o "$out_dir/recovered-bank-runtime-test"
"$out_dir/recovered-bank-runtime-test"
