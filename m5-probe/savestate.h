/* Guest-state snapshot ("resume point").  The PC host runs the real boot
   through known territory and saves the complete emulated machine at a
   scheduler-iteration boundary; the PSP loads it instead of re-executing
   that hour of start-up.  Nothing here is HLE: every byte was produced by
   the recompiled game running on this same runtime.

   Format: magic, version, then one record per variable:
   FNV-1a(name), byte size, bytes; trailer = FNV-1a over all bytes.  The same
   list drives save and load, and every record's name and size are checked,
   so a layout difference between builds refuses to load (it never misreads).
   Only fixed-width fields are stored raw; structs containing 64-bit members
   are stored field by field because x86-64 and the PSP may pad them
   differently.  Pointers are never stored: they are rebuilt after load.
   Caches (code-check generations, dispatch caches, link slots) are not
   stored; they start empty and re-verify against the loaded bytes. */
#define M5_STATE_MAGIC 0x5453484Du /* "MHST" */
#define M5_STATE_VERSION 42u
static FILE *state_fp;
static int state_saving, state_bad;
static uint32_t state_hash;
static const char *state_bad_name="";
static uint32_t state_records;

static void state_bytes(const char *name,void *p,uint32_t size) {
    if(state_bad) return;
    uint32_t tag=2166136261u;
    for(const char *s=name;*s;s++) tag=(tag^(uint8_t)*s)*16777619u;
    uint32_t hdr[2]={tag,size}, got[2];
    if(state_saving) {
        if(fwrite(hdr,4,2,state_fp)!=2 || fwrite(p,1,size,state_fp)!=size) { state_bad=1; state_bad_name=name; return; }
    } else {
        if(fread(got,4,2,state_fp)!=2 || got[0]!=tag || got[1]!=size ||
           fread(p,1,size,state_fp)!=size) { state_bad=1; state_bad_name=name; return; }
    }
    const uint8_t *b=(const uint8_t *)p; uint32_t h=state_hash;
    for(uint32_t i=0;i<size;i++) h=(h^b[i])*16777619u;
    state_hash=h; ++state_records;
}
#define SV(x) state_bytes(#x,&(x),(uint32_t)sizeof(x))

static void state_fields(void) {
    /* Scheduler and CPUs. */
    SV(ARM9Timestamp); SV(ARM9Target); SV(ARM7Timestamp); SV(ARM7Target);
    SV(SysTimestamp); SV(FrameTarget); SV(ARM9ClockShift); SV(bios_delay);
    SV(cpus); SV(cpu_halted); SV(halt_count); SV(halt_slices); SV(done); SV(slices); SV(yields); SV(writes); SV(sends); SV(receives);
    SV(g_insn_count); SV(g_last_data_addr); SV(g_last_code_pc);
    SV(event_count); SV(event_delivered); SV(startup_irq_fired); SV(force_irq_fixture);
    SV(dispatches); SV(ime_writes); SV(overlay_dispatches);
    /* Memory. */
    SV(ram); SV(dtcm); SV(itcm); SV(arm7_wram); SV(palette_ram); SV(oam_ram);
    SV(vram); SV(vram_control); SV(graphics_vram_attempts); SV(graphics_vram_control_writes);
    /* IRQ, IPC, math, CP15. */
    SV(IF); SV(IE); SV(IME); SV(irq_pending); SV(irq_accepts);
    SV(irq_trace_entry); SV(irq_trace_handler); SV(irq_trace_return);
    SV(irq_trace_vector); SV(irq_trace_handler_pc);
    SV(irq_wrapper_active); SV(irq_frame_sp);
    SV(return_depth); state_bytes("return_stack",return_stack_legacy,(uint32_t)sizeof(return_stack_legacy)); SV(return_depth_cpu); SV(return_stack_cpu);
    SV(video_power); SV(ipcsync); SV(queues); SV(fifo_control);
    SV(math_divcnt); SV(math_sqrtcnt); SV(math_div_numer); SV(math_div_denom);
    SV(math_div_quot); SV(math_div_rem); SV(math_sqrt_val); SV(math_sqrt_res);
    SV(cp15_control); SV(cp15_itcm_region); SV(cp15_dtcm_region);
    SV(cp15_cache_cfg); SV(cp15_access_perm); SV(cp15_mpu_region);
    /* Timers (struct has a 64-bit member: per field). */
    for(unsigned c=0;c<2;c++) for(unsigned t=0;t<4;t++) {
        SV(timers[c][t].reload); SV(timers[c][t].count);
        SV(timers[c][t].control); SV(timers[c][t].phase);
    }
    SV(timer_last); SV(timer_overflows); SV(timer_deadline); SV(timer_reads); SV(timer_writes);
    /* Sound hardware (SndChannel is 32-bit fields only). */
    SV(snd_regs); SV(snd_ch); SV(snd_cap); SV(snd_capture_unsupported); SV(snd_time); SV(snd_samples); SV(snd_starts); SV(snd_capture_starts); SV(snd_writes);
    /* DMA (32-bit fields only). */
    SV(dma_channels); SV(dma_fill); SV(dma_starts); SV(dma_completions); SV(dma_units);
    /* Cartridge bus and save chip. */
    SV(card.control); SV(card.length); SV(card.position); SV(card.starts);
    SV(card.words); SV(card.completions); SV(card.pending); SV(card.command);
    SV(card.cpu); SV(card.irq); SV(card.deadline); SV(card_response);
    SV(backup.bytes); SV(backup.cmd); SV(backup.status); SV(backup.data);
    SV(backup.control); SV(backup.address); SV(backup.position); SV(backup.transfers);
    SV(backup.hold); SV(backup.dirty); SV(backup.deadline);
    /* Keys, SPI touch controller, firmware flash. */
    SV(key_pressed); SV(key_control); SV(touch_down); SV(key_reads); SV(key_changes);
    SV(spi_cnt); SV(spi_out); SV(tsc_command); SV(tsc_phase); SV(touch_x); SV(touch_y);
    SV(spi_writes); SV(tsc_samples); SV(touch_changes);
    SV(fw_user); SV(fw_user_ready); SV(fw_cmd); SV(fw_count); SV(fw_reads); SV(fw_addr);
    /* Display timing and capture. */
    SV(display_regs); SV(display_stat); SV(display_vcount); SV(display_next_vcount);
    SV(display_next_valid); SV(display_vblank); SV(display_match); SV(display_frames);
    SV(display_vblank_irqs); SV(display_last); SV(display_next_edge);
    SV(dispcap_writes); SV(dispcap_active); SV(dispcap_completed); SV(dispcap_lines);
    SV(dispcap_pixels); SV(dispcap_unsupported); SV(dispcap_last_value);
    SV(graphics_display_writes); SV(graphics_palette_writes); SV(graphics_vram_writes);
    SV(graphics_oam_writes); SV(first_display_addr); SV(first_vram_addr); SV(first_vram_value);
    /* 3D engine: buffers, matrices, FIFO and material state. */
    SV(gx3d_frame); SV(gx3d_depth); SV(gx3d_covered); SV(gx3d_translucent_id);
    SV(gx3d_alpha_ref); SV(gx3d_alpha_rejected); SV(gx3d_id_rejected);
    SV(gx3d_completed); SV(gx3d_displayed); SV(gx3d_completed_alpha); SV(gx3d_displayed_alpha);
    SV(gx3d_swap_pending); SV(gx3d_publish_count); SV(gx3d_frame_triangles);
    SV(gx3d_budget_hits); SV(gx3d_frame_over_budget);
    SV(gx3d_projection); SV(gx3d_position); SV(gx3d_texture);
    SV(gx3d_projection_stack); SV(gx3d_position_stack); SV(gx3d_texture_stack);
    SV(gx3d_projection_stack_pointer); SV(gx3d_position_stack_pointer); SV(gx3d_matrix_mode);
    SV(gx3d_command_count); SV(gx3d_fifo_words); SV(gx3d_parameter_count);
    SV(gx3d_vertex_count); SV(gx3d_triangle_count); SV(gx3d_unknown_count); SV(gx3d_raster_pixels);
    SV(gx3d_triangle_attempts); SV(gx3d_reject_w); SV(gx3d_reject_area);
    SV(gx3d_reject_clip); SV(gx3d_reject_cull); SV(gx3d_command_hist);
    SV(gx3d_pending_command); SV(gx3d_pending_params); SV(gx3d_pending_index); SV(gx3d_params);
    SV(gx3d_fifo_command_word); SV(gx3d_fifo_commands); SV(gx3d_fifo_param_count);
    SV(gx3d_fifo_total_params); SV(gx3d_fifo_params);
    SV(gx3d_primitive); SV(gx3d_in_begin); SV(gx3d_color); SV(gx3d_polygon_attr);
    SV(gx3d_next_polygon_attr); SV(gx3d_viewport_x); SV(gx3d_viewport_y);
    SV(gx3d_viewport_width); SV(gx3d_viewport_height); SV(gx3d_swap_count);
    SV(gx3d_vertices); SV(gx3d_vertex_slot); SV(gx3d_current_vertex);
    SV(gx3d_tex_param); SV(gx3d_palette_base); SV(gx3d_tex_raw); SV(gx3d_tex_coord);
    SV(gx3d_direction); SV(gx3d_direction_stack); SV(gx3d_light); SV(gx3d_light_color);
    SV(gx3d_diffuse); SV(gx3d_ambient); SV(gx3d_specular); SV(gx3d_emission);
    SV(gx3d_shininess); SV(gx3d_shininess_enabled); SV(gx3d_disp_control);
    SV(gx3d_texture_samples); SV(gx3d_transparent_samples); SV(gx3d_lit_vertices);
    SV(gx3d_unsupported_modes);
    /* Last composed screens, so the first PSP frame shows the resume point. */
    SV(rendered_screen); SV(render_unsupported); SV(render_nonuniform); SV(render_hash);
    SV(rom_image_ready); SV(rom_image_engine); SV(rom_capture_first_frame);
}

static int state_header(void) {
    uint32_t h[3]={M5_STATE_MAGIC,M5_STATE_VERSION,0};
    if(state_saving) return fwrite(h,4,3,state_fp)==3;
    uint32_t got[3];
    return fread(got,4,3,state_fp)==3 && got[0]==h[0] && got[1]==h[1];
}

static int state_save(const char *path) {
    math_resolve();   /* divider/sqrt results are worked out on read */
#ifdef M5_GE3D
    gx3d_ge_readback(); /* the shown 3D frame is part of the state */
#endif
    state_fp=fopen(path,"wb");
    if(!state_fp) return 0;
    /* The record "return_stack" (older states) holds the running CPU's stack. */
    memset(return_stack_legacy,0,sizeof(return_stack_legacy));
    memcpy(return_stack_legacy,return_stack,return_depth*sizeof(return_stack[0]));
    return_depth_cpu[CurCPU]=return_depth;
    state_saving=1; state_bad=0; state_hash=2166136261u; state_records=0;
    int ok=state_header();
    if(ok) state_fields();
    ok=ok && !state_bad && fwrite(&state_hash,4,1,state_fp)==1;
    ok=!fclose(state_fp) && ok;
    state_fp=NULL;
    report("STATE_SAVE %s path=%s frame=%u records=%u hash=%08X%s%s\n",ok?"OK":"FAILED",path,
           display_frames,state_records,state_hash,state_bad?" bad=":"",state_bad?state_bad_name:"");
    return ok;
}

/* Rebuild everything derived from stored state.  Called after a load. */
static void state_after_load(void) {
    VRAM_TOUCH(0x1FFu); ++render_vram_cgen; /* VRAM/palette replaced: drops the cached 2D lines (key holds vgen) */
    rendered_power=video_power;
    CurCPU=NDS_ARM9; g_nds_active=NDS_ARM9; g_cpu=cpus[0]; g_cpu_live=-1;
    g_runtime_cycles=ARM9Timestamp;
    gx3d_clip_dirty=1;
    gx3d_current_matrix=gx3d_matrix_mode==0?gx3d_projection:
        gx3d_matrix_mode==3?gx3d_texture:gx3d_position;
    /* Code-check caches start empty: every guarded block re-verifies. */
    memset(ram_page_gen,0,sizeof(ram_page_gen));
#ifdef M5_PERF
    memset(overlay_check_state,0,sizeof(overlay_check_state));
#endif
    itcm_gen=itcm_gen+1u?itcm_gen+1u:1u;
    vram_map_changed();
    m5_sync_fast_windows();
    faults=0; fault_reason="NONE"; fault_pc=0;
    g_nds_unwinding=0; g_nds_fast_limit=0;
    rom_capture_done=0;
}

/* Returns 1 when the machine now holds the snapshot.  On any failure the
   partially-written state is discarded by a full reset; the caller then
   cold-boots, so a bad file can never run. */
static int state_load(const char *path) {
    state_fp=fopen(path,"rb");
    if(!state_fp) { report("STATE_LOAD NONE path=%s\n",path); return 0; }
    unsigned long long t0=benchmark_time_us();
    math_div_dirty=math_sqrt_dirty=0;
    state_saving=0; state_bad=0; state_hash=2166136261u; state_records=0;
    int ok=state_header();
    if(!ok) state_bad_name="header";
    if(ok) state_fields();
    uint32_t stored=0;
    ok=ok && !state_bad && fread(&stored,4,1,state_fp)==1 && stored==state_hash && fgetc(state_fp)==EOF;
    fclose(state_fp); state_fp=NULL;
    report("STATE_LOAD %s path=%s frame=%u records=%u hash=%08X ms=%llu%s%s\n",ok?"OK":"REJECTED",path,
           display_frames,state_records,state_hash,(benchmark_time_us()-t0)/1000ull,
           ok?"":" at=",ok?"":(state_bad?state_bad_name:"checksum"));
    if(!ok) return 0;
    /* return_stack_cpu[] was saved with the running CPU's row in sync
       (state_save, and older builds' run_cpu switch): point at it. */
    return_stack=return_stack_cpu[CurCPU&1u];
    memcpy(return_stack,return_stack_legacy,sizeof(return_stack_legacy));
    state_after_load();
    return 1;
}
