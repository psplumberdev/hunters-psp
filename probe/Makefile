TARGET = mph_probe
OBJS = main.o mph_arm9_ov002_29.o mph_arm9_ov002_00.o mph_arm9_ov002_01.o mph_arm9_ov002_02.o mph_arm7_02.o
INCDIR = ../vendor/ndsrecomp/recompiler/armv4t ../vendor/ndsrecomp/external/arm-recomp-core/common ../vendor/MetroidPrimeHuntersRecomp/generated/recomp
CFLAGS = -O0 -G0 -ffunction-sections -fdata-sections -w
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = MPH M2 real ARM9 ARM7
PSP_EBOOT_ICON = assets/ICON0.PNG
PSPSDK ?= $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

mph_arm9_ov002_29.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_29.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@

mph_arm9_ov002_00.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_00.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@

mph_arm9_ov002_01.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_01.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@

mph_arm9_ov002_02.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_ov002_02.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@

mph_arm7_02.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_02.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@

LDFLAGS += -Wl,--gc-sections

# Repackage after source-controlled icon/title changes.
PARAM.SFO: Makefile
EBOOT.PBP: assets/ICON0.PNG
