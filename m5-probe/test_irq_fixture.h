/* Test-only IRQ environment. Startup never installs these callback values. */
static void prepare_irq_fixture(void) {
    assert(load_startup_images());
    /* Match the first autoload section, leaving its BSS zero. */
    memcpy(arm7_wram, (uint8_t *)ram + 0x3801B0u, 0x1028Cu);
    CurCPU=1; g_nds_active=NDS_ARM7;
    bus_write_u32_slow(0x0380FFFCu,0x037FB8DCu);
    /* Timer2 dispatches directly to the handler epilogue in this fixture. */
    bus_write_u32_slow(0x03808190u,0x037FB930u);
    force_irq_fixture=1;
}
