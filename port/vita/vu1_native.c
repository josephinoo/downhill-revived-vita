/* The Vita's VU1 native kernels and passes compiled at Clang -O2 separately from vu1_aot.inc
   (which stays at -O1 in vu0_interp.c so compile time stays short). */
#define PS2_VU1_NATIVE_ONLY 1
#include "../runtime/vu0_interp.c"
#include "vu1c.h"
