TARGET = mph_m5
OBJS_EXTRA = overlay0.o
.DELETE_ON_ERROR:
OBJS = main.o division.o mph_arm9_00.o mph_arm9_04.o mph_arm9_05.o mph_arm9_06.o mph_arm9_07.o mph_arm9_08.o mph_arm9_09.o mph_arm9_10.o mph_arm9_11.o mph_arm9_12.o mph_arm9_15.o mph_arm7_00.o mph_arm7_03.o mph_arm7_01.o mph_arm7_wram_alias_00.o mph_arm7_mainram_alias_00.o mph_arm7_mainram_alias_01.o
OBJS += $(OBJS_EXTRA)
INCDIR = ../vendor/ndsrecomp/recompiler/armv4t ../vendor/ndsrecomp/external/arm-recomp-core/common ../vendor/MetroidPrimeHuntersRecomp/generated/recomp
CFLAGS = -std=gnu99 -Os -DNDS_COMPACT_RUNTIME -G0 -ffunction-sections -fdata-sections -w
LDFLAGS = -Wl,--gc-sections,-T,linkfile.memory.x
# main.c raises the PSP clock for the performance runtime.
LIBS += -lpsppower
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = MPH M5 Execution Continuation v32
PSP_LARGE_MEMORY = 1
PSP_EBOOT_ICON = ICON0.PNG
PSPSDK ?= $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

# SDK's default rule passes every prerequisite to the linker; name objects
# explicitly so linker-script changes can also trigger a relink safely.
$(TARGET).elf: linkfile.memory.x Makefile
	$(CC) $(CFLAGS) $(LDFLAGS) $(OBJS) $(LIBS) -o $@
	$(FIXUP) $@

mph_arm9_00.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_00.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_06.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_06.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_04.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_04.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_05.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_05.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_12.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_12.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_15.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_15.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_08.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_08.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_09.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_09.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_10.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_10.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm9_11.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_11.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
mph_arm7_00.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_00.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
mph_arm7_03.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_03.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
mph_arm7_01.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_01.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
mph_arm7_wram_alias_00.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_wram_alias_00.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
mph_arm7_mainram_alias_01.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_mainram_alias_01.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
mph_arm7_mainram_alias_00.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm7_mainram_alias_00.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@
PARAM.SFO: Makefile
EBOOT.PBP: ICON0.PNG
main.o: startup_banks.inc overlay0_banks.inc overlay0_bytes.inc overlay0_offsets.inc vram_bus.h cart_backup.h card_bus.h display_bus.h display_capture.h dma_bus.h gx3d_cpu.h gx3d_texture.h render2d.h present_psp.h key_bus.h timer_bus.h touch_bus.h Makefile
$(OBJS): ../vendor/ndsrecomp/recompiler/armv4t/runtime_arm.h

division.o: division.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=1 -c $< -o $@

overlay0.o: overlay0.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@

mph_arm9_07.o: ../vendor/MetroidPrimeHuntersRecomp/generated/recomp/mph_arm9_07.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -DNDS_STATIC_CPU=0 -c $< -o $@
