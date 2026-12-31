#!/bin/bash
# usage: build_pspset_host.sh OUTDIR lean|native|verify
# Host objects for the PSP build's overlay-0 / ITCM lean files (psp-stage6),
# as-is (lean) or through tools/native_banks.py.
set -e
R=/home/pspdev/hunters-psp
S=$R/build/v48/psp-stage6
OUT=$1; MODE=$2
mkdir -p $OUT; cd $OUT
CF="-std=gnu99 -O1 -g0 -ffunction-sections -fdata-sections -DM5_PERF -DNDS_BUSF_PAGE_GEN_ONLY -DNDS_STATIC_CPU=0 -I$R/vendor/ndsrecomp/recompiler/armv4t -I$R/vendor/ndsrecomp/external/arm-recomp-core/common -I$R/m5-probe -I$S"
for f in $(cd $S && ls ov0_p*.c itcm_p*.c); do
  o=${f%.c}.o
  if [ -f $o ] && [ $o -nt $R/tools/native_banks.py ] && [ $o -nt $R/m5-probe/native_prelude.h ]; then continue; fi
  if [ $MODE = lean ]; then gcc $CF -c $S/$f -o $o
  else python3 $R/tools/native_banks.py $S/$f $f $([ $MODE = verify ] && echo --verify) --entries /home/pspdev/hunters-psp/build/native/entries.txt --hand /home/pspdev/hunters-psp/build/native/hand.txt --stats; gcc $CF -c $f -o $o; rm -f $f; fi
  echo "built $o"
done
echo PSPSET_DONE
