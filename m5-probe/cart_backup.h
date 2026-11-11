/* Hunters 256 KiB flash: C adaptation of pinned ndsrecomp
 * runner/src/cart_backup.cpp and io.cpp AUXSPI controller. See upstream
 * license in vendor/ndsrecomp. Volatile diagnostic save, no disk writes. */
#ifndef M5_CART_BACKUP_H
#define M5_CART_BACKUP_H
#include <stdint.h>
#include <string.h>
typedef struct {
    uint8_t bytes[262144], cmd, status, data;
    uint16_t control;
    uint32_t address, position, transfers;
    unsigned hold, dirty;
    uint64_t deadline;
} M5CartBackup;
static M5CartBackup backup;
static void backup_reset(void) {
    memset(&backup,0,sizeof(backup));
    memset(backup.bytes,0xFF,sizeof(backup.bytes));
    backup.deadline=UINT64_MAX;
}
static uint8_t backup_byte(uint8_t value,uint32_t pos,unsigned last) {
    if(!pos) {
        if(value==4) { backup.status&=~2u; return 0; }
        if(value==6) { backup.status|=2u; return 0; }
        backup.cmd=value; backup.address=0; return 0xFF;
    }
    switch(backup.cmd) {
    case 5: return backup.status;
    case 2: case 0x0A:
        if(pos<=3) backup.address=(backup.address<<8)|value;
        else {
            if(backup.status&2u) {
                uint8_t *dst=&backup.bytes[backup.address&0x3FFFFu];
                /* Preserve pinned reference's program/page-write distinction. */
                uint8_t next=backup.cmd==2?0:value;
                if(*dst!=next) { *dst=next; backup.dirty=1; }
            }
            ++backup.address;
        }
        if(last) backup.status&=~2u;
        return 0;
    case 3: case 0x0B:
        if(pos<=3) { backup.address=(backup.address<<8)|value; return 0; }
        if(backup.cmd==0x0B && pos==4) return 0;
        return backup.bytes[backup.address++&0x3FFFFu];
    case 0xD8: case 0xDB:
        if(pos<=3) backup.address=(backup.address<<8)|value;
        if(pos==3 && (backup.status&2u)) {
            uint32_t n=backup.cmd==0xD8?0x10000u:0x100u;
            for(uint32_t i=0;i<n;i++) {
                uint8_t *dst=&backup.bytes[(backup.address+i)&0x3FFFFu];
                if(*dst) { *dst=0; backup.dirty=1; }
            }
        }
        if(last) backup.status&=~2u;
        return 0;
    default: return 0xFF;
    }
}
static void backup_poll(uint64_t now) {
    if(now>=backup.deadline) {
        backup.control&=~0x80u; backup.deadline=UINT64_MAX;
    }
}
static uint32_t backup_read(uint64_t now) {
    backup_poll(now);
    unsigned ready=(backup.control&0xA080u)==0xA000u;
    return backup.control|((uint32_t)(ready?backup.data:0)<<16);
}
static void backup_control(uint16_t value) {
    if((backup.control&0x2040u)==0x2040u && !(value&0x2000u)) backup.hold=0;
    backup.control=(backup.control&0x80u)|(value&0xE043u);
}
static void backup_transfer(uint8_t value,uint64_t now) {
    backup_poll(now);
    if((backup.control&0xA080u)!=0xA000u) return;
    backup.control|=0x80u;
    unsigned hold=!!(backup.control&0x40u);
    backup.position=backup.hold?backup.position+1:0;
    backup.hold=hold;
    backup.data=backup_byte(value,backup.position,!hold);
    ++backup.transfers;
    backup.deadline=now+8u*(8u<<(backup.control&3u));
}
static int backup_write(uint32_t a,uint32_t value,unsigned width,uint64_t now) {
    if(a<0x040001A0u || a>0x040001A3u) return 0;
    backup_poll(now);
    if(a==0x040001A0u) {
        backup_control(width==1?(backup.control&0xFF00u)|(value&255u):value);
        if(width==4) backup_transfer(value>>16,now);
    } else if(a==0x040001A1u) backup_control((backup.control&255u)|((value&255u)<<8));
    else if(a==0x040001A2u) backup_transfer(value,now);
    return 1;
}
#endif
