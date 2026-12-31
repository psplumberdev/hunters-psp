#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "runtime_arm.h"

extern const NdsDispatchEntry g_dispatch_recovered_coverage_arm7_037fd000_f4815851[];
extern const unsigned g_dispatch_recovered_coverage_arm7_037fd000_f4815851_len;
extern const NdsDispatchEntry g_dispatch_recovered_coverage_arm9_0214c000_14e5065a[];
extern const unsigned g_dispatch_recovered_coverage_arm9_0214c000_14e5065a_len;

static int check_bank(const char *name, const NdsDispatchEntry *rows, unsigned count) {
    uint8_t bytes[256];
    unsigned guarded = 0;
    if (!count) return fprintf(stderr, "%s: empty dispatch table\n", name), 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!rows[i].fn || !rows[i].validation || !rows[i].validation->expected)
            return fprintf(stderr, "%s: row %u is not linked/guarded\n", name, i), 0;
        if (i && rows[i - 1].addr > rows[i].addr)
            return fprintf(stderr, "%s: dispatch order broken\n", name), 0;
        if (rows[i].validation->size > sizeof(bytes))
            return fprintf(stderr, "%s: test buffer too small\n", name), 0;
        memcpy(bytes, rows[i].validation->expected, rows[i].validation->size);
        if (memcmp(bytes, rows[i].validation->expected, rows[i].validation->size))
            return fprintf(stderr, "%s: exact guard did not accept live bytes\n", name), 0;
        bytes[0] ^= 0x01u;
        if (!memcmp(bytes, rows[i].validation->expected, rows[i].validation->size))
            return fprintf(stderr, "%s: altered live bytes were accepted\n", name), 0;
        ++guarded;
    }
    printf("RUNTIME_LINK_PASS %s rows=%u guarded=%u first=%08X last=%08X\n",
           name, count, guarded, rows[0].addr, rows[count - 1].addr);
    return 1;
}

int main(void) {
    int ok7 = check_bank("ARM7", g_dispatch_recovered_coverage_arm7_037fd000_f4815851,
                        g_dispatch_recovered_coverage_arm7_037fd000_f4815851_len);
    int ok9 = check_bank("ARM9", g_dispatch_recovered_coverage_arm9_0214c000_14e5065a,
                        g_dispatch_recovered_coverage_arm9_0214c000_14e5065a_len);
    return (ok7 && ok9) ? 0 : 1;
}
