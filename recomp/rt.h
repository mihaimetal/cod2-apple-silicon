// Runtime support for lifted (statically recompiled) guest code.
// Generated code: one `void f_XXXXXXXX(R *r)` per guest function; registers live in
// locals inside a function and are synced to *r around calls/returns.
#pragma once
#include <stdint.h>
#include <string.h>
#include <mach/mach_time.h>
#include <setjmp.h>

extern uint8_t *G;   // guest memory base (emu.h)

typedef union { uint8_t b[16]; uint32_t d[4]; uint64_t q[2]; float f[4]; double g[2]; } X;  // xmm

typedef struct R {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    X xmm[8];
    double st[8]; int top; uint16_t fcw;   // x87 stack (64-bit precision), st(i) = st[(top+i)&7]
    double fret;             // set by fp-returning imports
} R;

typedef void (*lifted_fn)(R *r);
// rdtsc: a 3.2 GHz counter (matches the hw.cpufrequency our sysctl bridge reports)
static inline uint64_t rt_rdtsc(void) {
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    return (uint64_t)((unsigned __int128)mach_absolute_time() * tb.numer * 16 / ((uint64_t)tb.denom * 5));
}
typedef struct { uint32_t a; lifted_fn f; } LiftedEnt;   // gen/imports.c: lifted_table (sorted by a)

// ---- memory ----
#define M8(a)  (*(uint8_t *)(G + (uint32_t)(a)))
static inline uint16_t RD16(uint32_t a) { uint16_t v; memcpy(&v, G + a, 2); return v; }
static inline uint32_t RD32(uint32_t a) { uint32_t v; memcpy(&v, G + a, 4); return v; }
static inline uint64_t RD64(uint32_t a) { uint64_t v; memcpy(&v, G + a, 8); return v; }
static inline float    RDF(uint32_t a)  { float v; memcpy(&v, G + a, 4); return v; }
static inline double   RDD(uint32_t a)  { double v; memcpy(&v, G + a, 8); return v; }
#define RD8(a) M8(a)
static inline X    RDX(uint32_t a)  { X v; memcpy(&v, G + a, 16); return v; }
static inline void WRX(uint32_t a, X v) { memcpy(G + a, &v, 16); }
// cvtt*2si / cvt*2si: out-of-range and NaN give 0x80000000 (integer indefinite)
static inline uint32_t rt_cvtt(double v) { return v != v || v >= 2147483648.0 || v < -2147483648.0 ? 0x80000000u : (uint32_t)(int32_t)v; }
static inline uint32_t rt_cvtn(double v) { return rt_cvtt(__builtin_nearbyint(v)); }   // assumes MXCSR round-to-nearest
static inline void WR8(uint32_t a, uint8_t v)   { G[a] = v; }
static inline void WR16(uint32_t a, uint16_t v) { memcpy(G + a, &v, 2); }
static inline void WR32(uint32_t a, uint32_t v) { memcpy(G + a, &v, 4); }
static inline void WR64(uint32_t a, uint64_t v) { memcpy(G + a, &v, 8); }
static inline void WRF(uint32_t a, float v)     { memcpy(G + a, &v, 4); }
static inline void WRD(uint32_t a, double v)    { memcpy(G + a, &v, 8); }

// x87 helpers: 80-bit extended <-> double; fistp rounding per control word (RC bits 10-11)
double rt_rd80(uint32_t a);
void rt_wr80(uint32_t a, double v);
static inline int64_t rt_fround(R *r, double v) {
    switch ((r->fcw >> 10) & 3) {
    case 0: return (int64_t)__builtin_nearbyint(v);
    case 1: return (int64_t)__builtin_floor(v);
    case 2: return (int64_t)__builtin_ceil(v);
    default: return (int64_t)v;
    }
}

// ---- lazy flags ----
// cc_op = kind*4 + size index (0: 8-bit, 1: 16-bit, 2: 32-bit). Locals cc_op/cc_dst/cc_src/cc_aux.
//   ADD: dst=result src=operand2      SUB: dst=result src=operand2 (a = dst+src)
//   ADC/SBB: as ADD/SUB, aux=carry in  LOGIC: dst=result (CF=OF=0)
//   INC/DEC: dst=result aux=old CF     SHIFT: dst=result src=CF aux=OF
//   EFL: dst = explicit EFLAGS bits (ucomiss, sahf, bt...)
enum { CC_ADD = 0, CC_SUB, CC_ADC, CC_SBB, CC_LOGIC, CC_INC, CC_DEC, CC_SHIFT, CC_EFL };
#define CCOP(kind, bytes) ((kind) * 4 + ((bytes) == 1 ? 0 : (bytes) == 2 ? 1 : 2))
enum { F_CF = 1, F_PF = 4, F_ZF = 0x40, F_SF = 0x80, F_OF = 0x800 };

static inline uint32_t cc_mask(int op) { int s = op & 3; return s == 0 ? 0xffu : s == 1 ? 0xffffu : 0xffffffffu; }
static inline uint32_t cc_sign(int op) { int s = op & 3; return s == 0 ? 0x80u : s == 1 ? 0x8000u : 0x80000000u; }

static inline int cc_cf(int op, uint32_t dst, uint32_t src, uint32_t aux) {
    uint32_t m = cc_mask(op); dst &= m; src &= m;
    switch (op >> 2) {
    case CC_ADD: return dst < src;
    case CC_SUB: return ((dst + src) & m) < src;
    case CC_ADC: return aux ? dst <= src : dst < src;
    case CC_SBB: { uint32_t a = (dst + src + aux) & m; return aux ? a <= src : a < src; }
    case CC_LOGIC: return 0;
    case CC_INC: case CC_DEC: return aux & 1;
    case CC_SHIFT: return src & 1;
    default: return dst & F_CF;   // CC_EFL
    }
}
static inline int cc_of(int op, uint32_t dst, uint32_t src, uint32_t aux) {
    uint32_t m = cc_mask(op), sg = cc_sign(op);
    switch (op >> 2) {
    case CC_ADD: case CC_ADC: { uint32_t a = dst - src - (op >> 2 == CC_ADC ? aux : 0); return !!(((a ^ dst) & (src ^ dst)) & sg); }
    case CC_SUB: case CC_SBB: { uint32_t a = dst + src + (op >> 2 == CC_SBB ? aux : 0); return !!(((a ^ src) & (a ^ dst)) & sg); }
    case CC_LOGIC: return 0;
    case CC_INC: return (dst & m) == sg;
    case CC_DEC: return (dst & m) == sg - 1;
    case CC_SHIFT: return aux & 1;
    default: return !!(dst & F_OF);
    }
}
static inline int cc_zf(int op, uint32_t dst) { return (op >> 2) == CC_EFL ? !!(dst & F_ZF) : (dst & cc_mask(op)) == 0; }
static inline int cc_sf(int op, uint32_t dst) { return (op >> 2) == CC_EFL ? !!(dst & F_SF) : !!(dst & cc_sign(op)); }
static inline int cc_pf(int op, uint32_t dst) { return (op >> 2) == CC_EFL ? !!(dst & F_PF) : !__builtin_parity(dst & 0xff); }

enum { C_O, C_NO, C_B, C_AE, C_E, C_NE, C_BE, C_A, C_S, C_NS, C_P, C_NP, C_L, C_GE, C_LE, C_G };
static inline int cc_cond(int c, int op, uint32_t dst, uint32_t src, uint32_t aux) {
    int r;
    switch (c >> 1) {
    case 0: r = cc_of(op, dst, src, aux); break;
    case 1: r = cc_cf(op, dst, src, aux); break;
    case 2: r = cc_zf(op, dst); break;
    case 3: r = cc_cf(op, dst, src, aux) || cc_zf(op, dst); break;
    case 4: r = cc_sf(op, dst); break;
    case 5: r = cc_pf(op, dst); break;
    case 6: r = cc_sf(op, dst) != cc_of(op, dst, src, aux); break;
    default: r = cc_zf(op, dst) || (cc_sf(op, dst) != cc_of(op, dst, src, aux)); break;
    }
    return (c & 1) ? !r : r;
}
#define COND(c) cc_cond(c, cc_op, cc_dst, cc_src, cc_aux)
#define CF_NOW cc_cf(cc_op, cc_dst, cc_src, cc_aux)

// ---- register sync ----
#define LOADR  eax = r->eax; ecx = r->ecx; edx = r->edx; ebx = r->ebx; esp = r->esp; ebp = r->ebp; esi = r->esi; edi = r->edi
#define STORER r->eax = eax; r->ecx = ecx; r->edx = edx; r->ebx = ebx; r->esp = esp; r->ebp = ebp; r->esi = esi; r->edi = edi
#define PUSH32(v) do { uint32_t _v = (v); esp -= 4; WR32(esp, _v); } while (0)

// ---- calls ----
// direct call to another lifted function: push guest return address (keeps stack layout identical)
#define CALL(fn, ret) do { PUSH32(ret); STORER; fn(r); LOADR; } while (0)
#define TAILCALL(fn)  do { STORER; fn(r); return; } while (0)
// import call / unknown target: provided by the runtime glue
void rt_call_import(R *r, int idx);           // r->esp points at pushed return address; does NOT pop it (caller does)
void rt_call_indirect(R *r, uint32_t target); // lifted if known, else Unicorn fallback; pops ret
void rt_jump_indirect(R *r, uint32_t target); // tail jump to unknown target
void rt_fallback(R *r, uint32_t fn);         // run a non-lifted guest function (r->esp at ret addr); pops ret
void rt_unreachable(R *r, uint32_t eip, const char *why) __attribute__((noreturn));
// guest setjmp(buf) called from lifted code (r->esp at the pushed return address, buf at r->esp+4): records the
// guest jmp_buf, sets r->eax = 0 and returns the host jmp_buf to _setjmp() in the caller's frame. A guest longjmp
// to that buf restores r (eax = value) and host-_longjmps back there.
int *rt_setjmp(R *r);
#define CALL_IMPORT(idx, ret) do { PUSH32(ret); STORER; rt_call_import(r, idx); LOADR; esp += 4; } while (0)
#define CALL_IND(t, ret) do { uint32_t _t = (t); PUSH32(ret); STORER; rt_call_indirect(r, _t); LOADR; } while (0)
