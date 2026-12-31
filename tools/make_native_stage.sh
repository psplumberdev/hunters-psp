#!/bin/bash
# usage: make_native_stage.sh STAGE_DIR
# PSP stage for the native build: psp-stage6's code tables and C++ objects,
# m5-probe runtime, every bank file through tools/native_banks.py (fast mode).
set -e
R=/home/pspdev/hunters-psp
S6=$R/build/v48/psp-stage6
D=$1
mkdir -p $D; cd $D
cp $S6/*.inc $S6/linkfile.memory.x $S6/ICON0.PNG $S6/division.c $S6/itcm_extra.c $S6/Makefile .
cp $R/m5-probe/*.h $R/m5-probe/main.c $R/m5-probe/interp_glue.cpp .
cp $R/m5-probe/me_stub.S .   # V59: mediaengine.prx imports
# m5x round 7 (2026-12-30): tables and bodies from build/v48/m5x-r8-dedup
M5X=$R/build/v48/m5x-r8-dedup
cp $M5X/m5x_banks.inc $M5X/m5x_bytes.inc $M5X/m5x_offsets.inc .
for o in interp_glue interpreter arm_decode thumb_decode arm_ir; do ln -f $S6/$o.o $o.o; done
for f in $(cd $R/build/v48/lean2 && ls mph_*.c); do python3 $R/tools/native_banks.py $R/build/v48/lean2/$f $f --entries /home/pspdev/hunters-psp/build/native/entries.txt --hand /home/pspdev/hunters-psp/build/native/hand.txt --stats; done
python3 $R/tools/native_banks.py $M5X/m5x_bodies.c m5x_bodies.c --entries /home/pspdev/hunters-psp/build/native/entries.txt --hand /home/pspdev/hunters-psp/build/native/hand.txt --stats
for f in $(cd $S6 && ls ov0_p*.c itcm_p*.c); do python3 $R/tools/native_banks.py $S6/$f $f --entries /home/pspdev/hunters-psp/build/native/entries.txt --hand /home/pspdev/hunters-psp/build/native/hand.txt --stats; done
# bank rules: local native files; every bank depends on both preludes
sed -i 's#/home/pspdev/hunters-psp/build/v48/lean2/\(mph_[a-z0-9_]*\.c\)#\1#' Makefile
sed -i 's#^\(ov0_p%.o: ov0_p%.c\) lean_prelude.h#\1 lean_prelude.h native_prelude.h#; s#^\(itcm_p%.o: itcm_p%.c\) lean_prelude.h#\1 lean_prelude.h native_prelude.h#; s#^\(m5x_bodies.o: m5x_bodies.c\) lean_prelude.h#\1 lean_prelude.h native_prelude.h#' Makefile
sed -i 's#^\$(OBJS): /home/pspdev/hunters-psp/vendor/ndsrecomp/recompiler/armv4t/runtime_arm.h#$(OBJS): /home/pspdev/hunters-psp/vendor/ndsrecomp/recompiler/armv4t/runtime_arm.h native_prelude.h lean_prelude.h#' Makefile
grep -q me_stub.o Makefile || sed -i 's#^OBJS += $(OBJS_EXTRA)#OBJS += $(OBJS_EXTRA) me_stub.o#' Makefile
echo STAGE_READY
