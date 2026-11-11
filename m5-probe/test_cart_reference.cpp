#include "cart_backup.h"
#include "../vendor/ndsrecomp/runner/src/cart_backup.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
int main() {
    backup_reset();
    NdsCartBackup ref;
    ref.config.type=NdsCartridgeSaveType::Flash;
    ref.config.size=262144; ref.sram.assign(262144,255);
    unsigned checks=0;
    auto transfer=[&](std::initializer_list<uint8_t> bytes) {
        unsigned pos=0;
        for(auto byte:bytes) {
            bool last=pos+1==bytes.size();
            assert(backup_byte(byte,pos,last)==nds_cart_backup_spi_write(ref,byte,pos,last));
            assert(backup.status==ref.status && backup.address==ref.addr);
            ++pos; ++checks;
        }
        assert(!memcmp(backup.bytes,ref.sram.data(),ref.sram.size()));
        assert(backup.dirty==ref.dirty);
    };
    transfer({3,0,0,0,0,0});
    transfer({0x0A,0,0,0,42}); // write-disabled
    transfer({6}); transfer({5,0}); // status poll preserves write-enable
    transfer({0x0A,3,255,255,42,43}); // address wraps
    transfer({3,3,255,255,0,0});
    transfer({0x0B,3,255,255,0,0,0});
    transfer({6}); transfer({2,0,0,0,255,255});
    transfer({6}); transfer({0xDB,0,0,0});
    transfer({6}); transfer({0xD8,3,255,255});
    transfer({6}); transfer({4}); transfer({5,0});
    transfer({0x9F,0,0,0}); transfer({0x77,0});
    backup_reset();
    backup_write(0x040001A2,6,1,100); assert(!backup.transfers);
    backup_write(0x040001A0,0xA000,2,100);
    backup_write(0x040001A2,6,1,100);
    assert(backup_read(163)==0xA080 && backup.transfers==1);
    backup_write(0x040001A2,4,1,163); assert(backup.transfers==1);
    assert(backup_read(164)==0xA000 && backup.status==2);
    backup_write(0x040001A0,0xA043,2,200);
    backup_write(0x040001A2,5,2,200);
    assert(backup.deadline==712 && backup.hold);
    backup_write(0x040001A0,0xA003,2,712);
    backup_write(0x040001A2,0,1,712);
    assert(backup_read(1224)==0x0002A003 && !backup.hold);
    backup_write(0x040001A0,0xA040,2,1300);
    backup_write(0x040001A2,3,1,1300); assert(backup.hold);
    backup_write(0x040001A1,0x80,1,1364); assert(!backup.hold);
    assert((backup_read(1364)>>16)==0);
    printf("CART_REFERENCE PASS: %u byte comparisons, flash contents, write latch, wrap, controller busy/hold/masks\n",checks);
}
