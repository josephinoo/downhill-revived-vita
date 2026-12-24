/* What host.c uses of POSIX that the Vita's C library lacks (finding 299). A crash is the console's own
   dump (or Vita3K's log), so signal handlers are accepted and never called. */
#ifndef DHD_POSIX_VITA_H
#define DHD_POSIX_VITA_H
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#include <signal.h>
#include <setjmp.h>
#include <stdint.h>
#include <string.h>
typedef struct { struct { unsigned long pc, sp, r[16]; } uc_mcontext; } ucontext_t;
#define CTX_IP(c) ((uintptr_t)(c)->uc_mcontext.pc)
#define CTX_SP(c) ((uintptr_t)(c)->uc_mcontext.sp)
typedef struct { int si_code; void *si_addr; } vita_siginfo;
struct vita_sigaction {
    void (*sa_handler)(int);
    void (*sa_sigaction)(int, vita_siginfo *, void *);
    sigset_t sa_mask;
    int sa_flags;
};
static inline int vita_sigaction(int sig, const struct vita_sigaction *set, struct vita_sigaction *old)
{
    (void)sig; (void)set; (void)old;
    return 0;
}
#define siginfo_t vita_siginfo
#define sigaction vita_sigaction
#define sigjmp_buf jmp_buf
#define sigsetjmp(env, save) setjmp(env)
#define siglongjmp longjmp
#undef SA_SIGINFO
#define SA_SIGINFO 4
#undef SA_RESETHAND
#define SA_RESETHAND 8
#define pthread_kill(thread, sig) ((void)(thread), (void)(sig), 0)
#define pthread_sigmask(how, set, old) ((void)(how), (void)(set), (void)(old), 0)
#define pthread_getname_np(thread, name, size) ((void)(thread), (void)(size), strcpy((name), "?"))
#endif
