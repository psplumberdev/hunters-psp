#!/bin/bash
# usage: build_native_host.sh OUTDIR [--verify]
# Native-transform the lean2 bank files and m5x bodies, compile host objects
# with the names build_m5_cached_host.py --lean expects.
set -e
R=/home/pspdev/hunters-psp
OUT=$1; MODE=$2
mkdir -p $OUT; cd $OUT
CF="-std=gnu99 -O1 -g0 -ffunction-sections -fdata-sections -DM5_PERF -DNDS_BUSF_PAGE_GEN_ONLY $NATIVE_HOST_EXTRA -I$R/vendor/ndsrecomp/recompiler/armv4t -I$R/vendor/ndsrecomp/external/arm-recomp-core/common -I$R/m5-probe"
pairs="arm9:mph_arm9_00:0 arm9_04:mph_arm9_04:0 arm9_05:mph_arm9_05:0 arm9_06:mph_arm9_06:0 arm9_07:mph_arm9_07:0 arm9_08:mph_arm9_08:0 arm9_09:mph_arm9_09:0 arm9_10:mph_arm9_10:0 arm9_11:mph_arm9_11:0 arm9_12:mph_arm9_12:0 arm9_15:mph_arm9_15:0 arm7:mph_arm7_00:1 arm7_03:mph_arm7_03:1 arm7_01:mph_arm7_01:1 arm7_wram_alias:mph_arm7_wram_alias_00:1 arm7_mainram_alias_00:mph_arm7_mainram_alias_00:1 arm7_mainram_alias_01:mph_arm7_mainram_alias_01:1"
for p in $pairs; do
  o=${p%%:*}; rest=${p#*:}; src=${rest%%:*}; cpu=${rest#*:}
  if [ -f $o.o ] && [ $o.o -nt $R/tools/native_banks.py ] && [ $o.o -nt $R/m5-probe/native_prelude.h ] && [ $o.o -nt /home/pspdev/hunters-psp/build/native/entries.txt ]; then continue; fi
  python3 $R/tools/native_banks.py $R/build/v48/lean2/$src.c $src.c $MODE --entries /home/pspdev/hunters-psp/build/native/entries.txt --hand /home/pspdev/hunters-psp/build/native/hand.txt --stats
  gcc $CF -DNDS_STATIC_CPU=$cpu -c $src.c -o $o.o
  rm -f $src.c
  echo "built $o"
done
mkdir -p m5x
cp $R/build/v48/m5x-r8-dedup/m5x_banks.inc $R/build/v48/m5x-r8-dedup/m5x_bytes.inc $R/build/v48/m5x-r8-dedup/m5x_offsets.inc m5x/
if [ ! -f m5x/m5x_bodies.host.o ] || [ m5x/m5x_bodies.host.o -ot $R/tools/native_banks.py ]; then
  python3 $R/tools/native_banks.py $R/build/v48/m5x-r8-dedup/m5x_bodies.c m5x/m5x_bodies.c $MODE --entries /home/pspdev/hunters-psp/build/native/entries.txt --hand /home/pspdev/hunters-psp/build/native/hand.txt --stats
  gcc $CF -DNDS_STATIC_CPU=0 -Im5x -c m5x/m5x_bodies.c -o m5x/m5x_bodies.host.o
  echo "built m5x"
fi
echo NATIVE_HOST_OBJECTS_DONE
