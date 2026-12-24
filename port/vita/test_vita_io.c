/* clang -O2 -w -DPS2_VITA_ARM -Iport/runtime -Iport/include port/vita/test_vita_io.c -o build/vita/test_vita_io && build/vita/test_vita_io
   the short test sends every address the long one treats specially to the full check, and no RAM address */
#include <stdio.h>
#include <stdint.h>
#include "ps2asm.h"
static int synced; static void sync_(void) { synced++; }
int main(void) {
    unsigned bad = 0;
    for (uint64_t a = 0; a < 0x40000000u; a += 4) {
        int fenced = (a >= 0x11008000 && a < 0x11010000) || (a >= 0x10003C00 && a < 0x10004000) || (a >= 0x10005000 && a < 0x10005010) ||
                     (a >= 0x10003000 && a < 0x10003030) || (a >= 0x12001000 && a < 0x12001100);
        int special = fenced || a == 0x1000F000 || a - 0x10000000u < 0x03000000u;
        int io = PS2_VITA_IO(a) != 0;
        if ((special && !io) || (io && a < 0x10000000u) || (io && a >= 0x14000000u) || (fenced != !!PS2_FENCED(a))) bad++;
    }
    printf("bad %u\n", bad); return bad != 0;
}
