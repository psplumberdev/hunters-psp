TARGET = mph_dual
OBJS = main.o dual_arm9.o dual_arm7.o
INCDIR = ../vendor/ndsrecomp/recompiler/armv4t ../vendor/ndsrecomp/external/arm-recomp-core/common
CFLAGS = -std=gnu99 -O1 -G0 -Wall -Wextra
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = MPH dual CPU test v1
PSP_EBOOT_ICON = ../probe/assets/ICON0.PNG
PSPSDK ?= $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

dual_arm9.o: ../build/dual-fixture/dual_arm9.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
dual_arm7.o: ../build/dual-fixture/dual_arm7.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
PARAM.SFO: Makefile
EBOOT.PBP: ../probe/assets/ICON0.PNG
