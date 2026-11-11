TARGET = mph_m4_vram
OBJS = main.o mph_arm9_ov002_02.o mph_arm9_ov002_29.o mph_arm7_02.o
INCDIR = ../vendor/ndsrecomp/recompiler/armv4t ../vendor/ndsrecomp/external/arm-recomp-core/common ../vendor/MetroidPrimeHuntersRecomp/generated/recomp
CFLAGS = -std=gnu99 -O1 -G0 -ffunction-sections -fdata-sections -w
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = MPH M4 shared VRAM
PSP_EBOOT_ICON = ICON0.PNG
PSPSDK ?= $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

mph_arm9_ov002_02.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_02.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_ov002_29.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_29.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm7_02.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_02.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
PARAM.SFO: Makefile
EBOOT.PBP: ../probe/assets/ICON0.PNG
