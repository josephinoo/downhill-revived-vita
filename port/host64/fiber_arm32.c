/* fiber.c's switch for AAPCS32 with VFP (the Vita): r4-r11, the link register, d8-d15 and FPSCR's
   control bits are callee-saved. */
#include <stdint.h>
#include <string.h>
#include "fiber_switch.h"

/* r0 = &save, r1 = resume. One 112-byte frame: d8-d15, FPSCR, padding, r4-r11, r12 (unused), pc.
   A new fiber's frame returns into fiber_start with r4 holding fiber_entry's argument. */
__asm__(
".text\n.syntax unified\n.arm\n.p2align 2\n"
".global fiber_switch_asm\n.type fiber_switch_asm, %function\nfiber_switch_asm:\n"
"  push {r4-r12, lr}\n"
"  vmrs r2, fpscr\n"
"  push {r2, r3}\n"
"  vpush {d8-d15}\n"
"  str sp, [r0]\n"
"  mov sp, r1\n"
"  vpop {d8-d15}\n"
"  pop {r2, r3}\n"
"  vmsr fpscr, r2\n"
"  pop {r4-r12, pc}\n"
".global fiber_start\n.type fiber_start, %function\nfiber_start:\n"
"  mov r0, r4\n"
"  bl fiber_entry\n"
"  udf #0\n"
);
void fiber_start(void);

void *fiber_frame(uintptr_t lo, uintptr_t hi, void *arg)
{
    (void)lo;
    uint32_t *frame = (uint32_t *)(((hi - 16) & ~(uintptr_t)7) - 112), fpscr;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
    memset(frame, 0, 112);
    frame[16] = fpscr;
    frame[18] = (uintptr_t)arg;
    frame[27] = (uintptr_t)fiber_start;
    return frame;
}
