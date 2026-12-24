/* Built into imports_gen.c only: every call out of the game asks which thread it is on, and vitasdk's
   pthread_self is a chain of calls (6 % of the game thread's time). A thread's own memory is as good a name. */
#include <pthread.h>
#include <stdint.h>
static inline pthread_t vita_thread_self(void)
{
    uint32_t own;
    __asm__("mrc p15, 0, %0, c13, c0, 3" : "=r"(own));
    return (pthread_t)own;
}
#define pthread_self vita_thread_self
#undef pthread_equal
#define pthread_equal(a, b) ((a) == (b))
