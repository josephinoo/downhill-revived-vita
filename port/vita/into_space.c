/* func_00212500 by hand (build_arm.py, finding 299): a point into the space of what is tested, a node of the scenery
   or something that moves. */
#include "vec.h"

typedef struct { uint32_t node, actor; } Reference;   /* spatial.h's SpatialReference; a node's matrix is its first field */
extern void func_00209460(uint32_t actor, Vec4 *position, Vec4 *matrix, float t);

void func_00212500(const Reference *p, const Vec4 *input, Vec4 *output, float t)
{
    if (p->node) {
        const Vec4 *matrix = (const Vec4 *)(uintptr_t)*(const uint32_t *)(uintptr_t)p->node;
        *output = xyz_add(turned_back(matrix, *input), matrix[3]);
    } else if (p->actor) {
        Vec4 position, matrix[4];
        func_00209460(p->actor, &position, matrix, t);
        *output = turned_back(matrix, xyz_sub(*input, position));
    }
}
