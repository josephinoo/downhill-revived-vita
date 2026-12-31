/* func_00221888 by hand (build_arm.py, finding 299): a vector by a matrix's rows. The collision, the riders and the
   cameras all call it, and its steps stay in registers here. */
#include "vec.h"

void func_00221888(uint32_t matrix, uint32_t vector, uint32_t result)
{
    *(Vec4 *)(uintptr_t)(result & ~15u) = turned_back((const Vec4 *)(uintptr_t)(matrix & ~15u), *(const Vec4 *)(uintptr_t)(vector & ~15u));
}
