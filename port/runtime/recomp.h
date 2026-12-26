/* Support for MIPS functions recompiled to C by port/tools/recomp.py: the game's functions that
   have no C version yet run instruction by instruction on the emulated register file of
   ps2asm.h. Addresses are host addresses: on the 32-bit PC a PS2 pointer and a host pointer are
   the same value, so loads and stores go straight to memory. */
#ifndef RECOMP_H
#define RECOMP_H

#include "ps2asm.h" /* no C library headers: recompiled code calls game functions named strcmp etc. */
#include "ps2float.h"

#define GPR(n) ps2.gpr[n].d[0]
#define UW(n) ((uint32_t)ps2.gpr[n].d[0])
#define SW(n) ((int32_t)ps2.gpr[n].d[0])
#define S32(x) ((uint64_t)(int64_t)(int32_t)(x)) /* 32-bit results are sign-extended */
#define FPR(n) ps2.fpr[n]
#define FPRW(n) (*(int32_t *)&ps2.fpr[n])        /* the bits of an FPU register */

#define ADDR(base, off) ((uintptr_t)(uint32_t)(UW(base) + (int32_t)(off)))
/* ps2_load_address with one test on the way to RAM: INTC_STAT and every fenced range lie in
   [0x10000000, 0x12001100), the only addresses where it does more than ps2_ram_canonical. */
PS2_INLINE uintptr_t rc_load_address(uintptr_t address)
{
#ifdef PS2_VITA_ARM
    return PS2_VITA_IO(address) ? ps2_vita_io_load(address) : address;
#endif
    if (__builtin_expect((uint32_t)address - 0x10000000u < 0x02001100u, 0))
        return ps2_load_address(address);
    return ps2_ram_canonical(address);
}
#define M8(a) (*(int8_t *)rc_load_address(a))
#define MU8(a) (*(uint8_t *)rc_load_address(a))
#define M16(a) (*(int16_t *)rc_load_address(a))
#define MU16(a) (*(uint16_t *)rc_load_address(a))
#define MF32(a) (*(float *)rc_load_address(a))
#define M32(a) (*(int32_t *)rc_load_address(a))
#define MU32(a) (*(uint32_t *)rc_load_address(a))
#define M64(a) (*(uint64_t *)rc_load_address(a))
#define M128(a) (*(ps2_q128 *)ps2_memory_address((a) & ~(uintptr_t)15)) /* lq/sq ignore the low 4 bits */

/* A ps2_exec template that recomp.py turned into C (its COP2 register moves and vcallms, finding
   090 SP11). ps2asm_aot.py still reads the template, so its generated program keeps its slot in
   the function table: the game's RAM holds table indices, and SP1 saw the state trace differ
   when templates were dropped. The empty asm keeps the literal in .rodata as well. It costs no
   instruction. */
#define ps2_exec_kept(tmpl) __asm__ volatile("" : : "r"(tmpl))

/* ---- The wasm build's recompiled bodies (recomp.py WASM_EMIT, finding 090 SP15) ----
   Guest registers live in C locals as well as in ps2: a write goes to both (so ps2 is always
   current for calls, ps2_exec, interrupts and the state trace), a read takes the local, and the
   locals are read back from ps2 after anything that may change ps2 (a call, an instruction run
   through its generated code). The compiler then keeps registers in wasm locals across guest
   stores, which it otherwise has to assume may write ps2. */
typedef union { float f; int32_t w; } rc_fpr; /* an FPU register: value and bits */
typedef int16_t rc_i16x8 __attribute__((vector_size(16), aligned(8)));
#if defined(PS2_VITA_ARM) && !defined(PS2_VITA_EXACT)
/* Vita ARM keeps recompiled GPR/FPR/ACC writes in locals and flushes to ps2 only at calls,
   returns, PS2X and direct ps2.gpr reads (eliminates store-through stalls and unlocks jump tables). */
#define RC_W_GPR(n)
#define RC_W_FPR(n)
#define RC_W_FPRW(n)
#define RC_W_ACC
#define RC_FLUSH(x) x
/* What a call leaves alone by the EE ABI stays in the locals (recomp.py kept_registers). RC_KNOWN: a register
   whose value there is always the same (KNOWN_GPRS), so the compiler knows its addresses. */
#define RC_RELOAD_KEPT(x)
#define RC_KNOWN(n, v) rg##n = v;
#define RC_FACTS(x) x   /* recomp.py add_facts: true as they are, said for the compiler */
#else
#define RC_W_GPR(n) ps2.gpr[n].d[0] =
#define RC_W_FPR(n) ps2.fpr[n] =
#define RC_W_FPRW(n) *(int32_t *)&ps2.fpr[n] =
#define RC_W_ACC ps2.fpu_acc =
#define RC_FLUSH(x)
#define RC_RELOAD_KEPT(x) x
#define RC_KNOWN(n, v)
#define RC_FACTS(x)
#endif
#define RADDR(base, off) ((uintptr_t)(uint32_t)((uint32_t)(base) + (int32_t)(off)))
/* An integer moved into the FPU (mtc1) is opaque to the optimizer: the EE rounds toward zero at
   run time, and an operation the compiler folded on two constants would round to nearest. */
static inline int32_t rc_opaque32(int32_t x) { __asm__("" : "+r"(x)); return x; }
/* ps2_store32/64/128 without the call where they are only the store: outside
   [0x10000000, 0x13000000) nothing is fenced and nothing is MMIO, and ps2_memory_address is
   ps2_ram_canonical (SP14's fold of the low view and the 0x38 mirror). */
#ifdef PS2_VITA_ARM
#define RC_IO PS2_VITA_IO
#else
#define RC_IO(address) __builtin_expect((uint32_t)(address) - 0x10000000u < 0x03000000u, 0)
#endif
PS2_INLINE void rc_store32(uintptr_t address, uint32_t value)
{
    if (RC_IO(address))
        ps2_store32(address, value);
    else
#ifdef PS2_VITA_ARM
        *(uint32_t *)ps2_ram_canonical(address) = value;
#else
        *(volatile uint32_t *)ps2_ram_canonical(address) = value;
#endif
}
PS2_INLINE void rc_store64(uintptr_t address, uint64_t value)
{
    if (RC_IO(address))
        ps2_store64(address, value);
    else
#ifdef PS2_VITA_ARM
        *(uint64_t *)ps2_ram_canonical(address) = value;
#else
        *(volatile uint64_t *)ps2_ram_canonical(address) = value;
#endif
}
PS2_INLINE void rc_store128(uintptr_t address, const ps2_q128 *value)
{
    if (RC_IO(address))
        ps2_store128(address, value);
    else
        __builtin_memcpy((void *)ps2_ram_canonical(address), value, 16);
}
/* A load or store by its base register and offset (recomp.py by_base). The Vita tests the base for I/O, not the sum:
   an object is on one side of it, so the accesses through one register share the test and the lookup in vita_pages
   (arm_pass.cpp). The R forms are for a base that is never I/O ($sp) and test nothing. */
#ifdef PS2_VITA_ARM
/* The object that a word of memory points to is needed soon (recomp.py AHEAD): two of the A9's lines. */
#define RC_AHEAD(base, off) do { const uint32_t to_ = (uint32_t)RC_GET(M32, base, off); \
    __builtin_prefetch((const void *)(uintptr_t)to_); __builtin_prefetch((const void *)(uintptr_t)(to_ + 32)); } while (0)
#define RC_GET(m, base, off) rc_get_##m(base, off)
#define RC_PUT(m, base, off, value) rc_put_##m(base, off, value)
#define RC_STORE(bits, base, off, value) rc_put##bits(base, off, value)
#define RC_GETR(m, base, off) (*(rc_##m *)(uintptr_t)((uint32_t)(base) + (int32_t)(off)))
#define RC_PUTR(m, base, off, value) RC_GETR(m, base, off) = value
#define RC_STORER(bits, base, off, value) *(uint##bits##_t *)(uintptr_t)((uint32_t)(base) + (int32_t)(off)) = value
#define RC_ACCESS(m, type) typedef type rc_##m; \
PS2_INLINE type rc_get_##m(uint32_t base, int32_t off) \
{ return PS2_VITA_IO(base) ? *(type *)ps2_vita_io_load(base + off) : *(type *)(uintptr_t)(base + off); } \
PS2_INLINE void rc_put_##m(uint32_t base, int32_t off, type value) \
{ if (PS2_VITA_IO(base)) *(type *)ps2_vita_io_load(base + off) = value; else *(type *)(uintptr_t)(base + off) = value; }
RC_ACCESS(M8, int8_t) RC_ACCESS(MU8, uint8_t) RC_ACCESS(M16, int16_t) RC_ACCESS(MU16, uint16_t)
RC_ACCESS(M32, int32_t) RC_ACCESS(MU32, uint32_t) RC_ACCESS(MF32, float) RC_ACCESS(M64, uint64_t)
/* lq, sq, lqc2, sqc2 with an offset of whole quadwords; two doubles, as vldr and vstr take an offset and vld1 has none */
#define RC_LOADQ(to, base, off) do { const uint32_t b_ = (base); if (PS2_VITA_IO(b_)) (to) = M128(b_ + (off)); \
    else rc_copy128(&(to), (const void *)(uintptr_t)((b_ & ~15u) + (off))); } while (0)
#define RC_STOREQ(base, off, from) do { const uint32_t b_ = (base); if (PS2_VITA_IO(b_)) ps2_store128((b_ + (off)) & ~15u, from); \
    else rc_copy128((void *)(uintptr_t)((b_ & ~15u) + (off)), from); } while (0)
#define RC_LOADQR(to, base, off) rc_copy128(&(to), (const void *)(uintptr_t)(((uint32_t)(base) & ~15u) + (off)))
#define RC_STOREQR(base, off, from) rc_copy128((void *)(uintptr_t)(((uint32_t)(base) & ~15u) + (off)), from)
PS2_INLINE void rc_copy128(void *to, const void *from)
{
    const double a = ((const double *)from)[0], b = ((const double *)from)[1];
    ((double *)to)[0] = a; ((double *)to)[1] = b;
}
PS2_INLINE void rc_put32(uint32_t base, int32_t off, uint32_t value)
{ if (PS2_VITA_IO(base)) ps2_store32(base + off, value); else *(uint32_t *)(uintptr_t)(base + off) = value; }
PS2_INLINE void rc_put64(uint32_t base, int32_t off, uint64_t value)
{ if (PS2_VITA_IO(base)) ps2_store64(base + off, value); else *(uint64_t *)(uintptr_t)(base + off) = value; }
#else
#define RC_AHEAD(base, off)
#define RC_GET(m, base, off) m(RADDR(base, off))
#define RC_PUT(m, base, off, value) m(RADDR(base, off)) = value
#define RC_STORE(bits, base, off, value) rc_store##bits(RADDR(base, off), value)
#define RC_GETR RC_GET
#define RC_PUTR RC_PUT
#define RC_STORER RC_STORE
#define RC_LOADQ(to, base, off) to = M128(RADDR(base, off))
#define RC_STOREQ(base, off, from) rc_store128((RADDR(base, off)) & ~(uintptr_t)15, from)
#define RC_LOADQR RC_LOADQ
#define RC_STOREQR RC_STOREQ
#endif
/* EE MUL/ADD/SUB in single precision, the same bits as ps2float.h's double forms on clamped
   (finite, normal or zero) operands, in any rounding mode, with or without FTZ/DAZ:
   - the double product of two floats is exact, so (float) of it is one rounding of the exact
     product, as the float product is;
   - after ps2_ee_align the double sum is exact too (the operands' bits lie within 26 bits), so
     the same holds for the sum;
   - an overflow gives the largest magnitude (toward zero) or infinity (to nearest), which
     ps2_float_input turns into the largest magnitude of its sign, as ps2_float_result does;
     a denormal result is flushed by FTZ or by ps2_float_input, as after (float).
   No promote/demote pair per operation (wasm2c's NaN checks; the browser's helper calls). */
#if defined(PS2_VITA_ARM) && !defined(PS2_VITA_EXACT)  /* the console's FPU as it is, as build_arm.py's float_shim */
static inline float rc_float_mul(float a, float b) { return a * b; }
static inline float rc_ee_add(float a, float b) { return a + b; }
static inline float rc_ee_sub(float a, float b) { return a - b; }
#else
static inline float rc_float_mul(float a, float b)
{ return ps2_float_input(ps2_float_input(a) * ps2_float_input(b)); }
static inline float rc_ee_add(float a, float b)
{ ps2_ee_align(&a, &b); return ps2_float_input(ps2_float_input(a) + ps2_float_input(b)); }
static inline float rc_ee_sub(float a, float b)
{ ps2_ee_align(&a, &b); return ps2_float_input(ps2_float_input(a) - ps2_float_input(b)); }
#endif

/* The call stack of recompiled code (sp = $29): set up on the first entry from C. */
void ps2_recomp_enter(void);
/* Hot path of every recompiled wrapper: once $sp stands, entering is a load
   and a test, not a call. The slow path keeps the exact original semantics. */
static inline void ps2_recomp_enter_inline(void)
{
    if (!GPR(29))
        ps2_recomp_enter();
}
/* A VU0/MMI instruction of the wasm build: fn is its generated code in ps2asm_aot.inc
   (ps2asm_aot.py defines it from this text; the text's first run goes through ps2_exec). */
#define PS2X(fn, text) do { void fn(void); fn(); } while (0)
/* Unknown target of an indirect jump: reports and stops. */
void ps2_recomp_bad_jump(const char *func, uint32_t target);

/* EE FPU: division by zero gives +-max instead of infinity; sqrt takes |x|. */
float ps2_fdiv(float a, float b);
float ps2_fmul(float a, float b);
float ps2_fadd(float a, float b);
float ps2_fsub(float a, float b);
float ps2_fsqrt(float a);
int32_t ps2_cvt_w_s(float a); /* truncates toward zero, saturating */

/* Typed dispatch of known native scalar callbacks; zero means an integer-only
 * or external callback which can use the legacy GPR-only fallback. */
int ps2_recomp_scalar_call(uintptr_t target);

/* Software-float doubles live in a GPR as their IEEE bits. */
static inline uint64_t ps2_d2u(double d) { uint64_t u; __builtin_memcpy(&u, &d, 8); return u; }
static inline double ps2_u2d(uint64_t u) { double d; __builtin_memcpy(&d, &u, 8); return d; }

/* EE integer division: no trap, defined results for a zero divisor. */
void ps2_div(int32_t a, int32_t b);
void ps2_divu(uint32_t a, uint32_t b);

/* Unaligned loads (little-endian ldl/ldr, lwl/lwr). */
#if defined(PS2_VITA_ARM) && !defined(PS2_RECOMP_IMPL)
static inline uint64_t ps2_ldl(uint64_t rt, uintptr_t addr)
{
    unsigned s = (unsigned)(addr & 7);
    uint64_t d = *(uint64_t *)(ps2_ram_canonical(addr) & ~(uintptr_t)7);
    unsigned keep = (7 - s) * 8;
    return keep ? (d << keep) | (rt & ((1ull << keep) - 1)) : d;
}
static inline uint64_t ps2_ldr(uint64_t rt, uintptr_t addr)
{
    unsigned s = (unsigned)(addr & 7);
    uint64_t d = *(uint64_t *)(ps2_ram_canonical(addr) & ~(uintptr_t)7);
    return s ? (d >> (s * 8)) | (rt & ~(~0ull >> (s * 8))) : d;
}
static inline uint64_t ps2_lwl(uint64_t rt, uintptr_t addr)
{
    unsigned s = (unsigned)(addr & 3);
    uint32_t w = *(uint32_t *)(ps2_ram_canonical(addr) & ~(uintptr_t)3);
    unsigned keep = (3 - s) * 8;
    uint32_t r = keep ? (w << keep) | ((uint32_t)rt & ((1u << keep) - 1)) : w;
    return S32(r);
}
static inline uint64_t ps2_lwr(uint64_t rt, uintptr_t addr)
{
    unsigned s = (unsigned)(addr & 3);
    uint32_t w = *(uint32_t *)(ps2_ram_canonical(addr) & ~(uintptr_t)3);
    uint32_t r = s ? (w >> (s * 8)) | ((uint32_t)rt & ~(~0u >> (s * 8))) : w;
    return s ? (rt & ~0xFFFFFFFFull) | r : S32(r);
}
#else
uint64_t ps2_ldl(uint64_t rt, uintptr_t addr);
uint64_t ps2_ldr(uint64_t rt, uintptr_t addr);
uint64_t ps2_lwl(uint64_t rt, uintptr_t addr);
uint64_t ps2_lwr(uint64_t rt, uintptr_t addr);
#endif
PS2_INLINE uint64_t rc_load64_unaligned(uintptr_t addr)
{
#ifdef PS2_VITA_ARM
    if (__builtin_expect((addr & 0x3fffffu) > 0x3ffff8u, 0))
        return ps2_ldr(ps2_ldl(0, addr + 7), addr);
#endif
    uint64_t v;
    __builtin_memcpy(&v, (const void *)ps2_ram_canonical(addr), 8);
    return v;
}
PS2_INLINE uint32_t rc_load32_unaligned(uintptr_t addr)
{
#ifdef PS2_VITA_ARM
    if (__builtin_expect((addr & 0x3fffffu) > 0x3ffffcu, 0))
        return (uint32_t)ps2_lwr(ps2_lwl(0, addr + 3), addr);
#endif
    uint32_t v;
    __builtin_memcpy(&v, (const void *)ps2_ram_canonical(addr), 4);
    return v;
}

/* Unaligned stores (sdl/sdr, swl/swr). */
void ps2_sdl(uint64_t rt, uintptr_t addr);
void ps2_sdr(uint64_t rt, uintptr_t addr);
void ps2_swl(uint64_t rt, uintptr_t addr);
void ps2_swr(uint64_t rt, uintptr_t addr);

/* A COP0 register: Count (9) runs at the EE's 294.912 MHz from host time. */
uint32_t ps2_mfc0(int reg);

#endif
