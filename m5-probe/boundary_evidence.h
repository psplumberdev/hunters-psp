/* Host-only, local evidence. Never ship snapshots or link the oracle on PSP. */
static int boundary_blob(const char *name,const void *data,size_t size) {
    FILE *f=fopen(name,"wb");
    if(!f) return 0;
    int ok=fwrite(data,1,size,f)==size;
    return fclose(f)==0 && ok;
}
static int dump_boundary_evidence(void) {
    FILE *f=fopen("build/m5-boundary-state.txt","w");
    if(!f) return 0;
    /* Portable hex words, no host struct layout or endian dependency.
       R15 is the next instruction, not the ARM pipeline-visible PC. */
    fprintf(f,"M5_BOUNDARY_V1\n");
    for(unsigned cpu=0;cpu<2;cpu++) {
        for(unsigned r=0;r<16;r++) fprintf(f,"%08X ",cpus[cpu].R[r]);
        fprintf(f,"%08X\n",cpus[cpu].cpsr);
    }
    fprintf(f,"%08X %08X %08X\n",cp15_control,cp15_dtcm_region,cp15_itcm_region);
    for(unsigned i=0;i<8;i++) fprintf(f,"%08X %08X %08X\n",
        cp15_cache_cfg[i],cp15_access_perm[i],cp15_mpu_region[i]);
    for(unsigned cpu=0;cpu<2;cpu++) fprintf(f,"%08X %08X %08X\n",IME[cpu],IE[cpu],IF[cpu]);
    fprintf(f,"%llu %llu %llu\n",ARM9Timestamp,ARM7Timestamp,SysTimestamp);
    fprintf(f,"%u %08X %08X %s\n",first_cpu,first_pc,fault_pc,fault_reason);
    int ok=!ferror(f); if(fclose(f)) ok=0;
    return boundary_blob("build/m5-ram-at-stop.bin",ram,sizeof(ram)) &&
        boundary_blob("build/m5-dtcm-at-stop.bin",dtcm,sizeof(dtcm)) &&
        boundary_blob("build/m5-itcm-at-stop.bin",itcm,sizeof(itcm)) && ok;
}
