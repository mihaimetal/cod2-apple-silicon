// cod2 native arm64 runner — core emulation interfaces
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef NO_UNICORN
#include "uc_none.h"
#else
#include <unicorn/unicorn.h>
#endif

// ---------------------------------------------------------------------------
// Guest memory: one 4 GiB host reservation; guest address a lives at G + a.
// ---------------------------------------------------------------------------
extern uint8_t *G;
#define GP(a) ((void *)(G + (uint32_t)(a)))
static inline void *GPn(uint32_t a) { return a ? (void *)(G + a) : NULL; }
static inline uint32_t H2G(const void *p) { return p ? (uint32_t)((const uint8_t *)p - G) : 0; }
static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, G + a, 4); return v; }
static inline uint16_t rd16(uint32_t a) { uint16_t v; memcpy(&v, G + a, 2); return v; }
static inline uint8_t rd8(uint32_t a) { return G[a]; }
static inline void wr32(uint32_t a, uint32_t v) { memcpy(G + a, &v, 4); }
static inline void wr16(uint32_t a, uint16_t v) { memcpy(G + a, &v, 2); }
static inline void wr8(uint32_t a, uint8_t v) { G[a] = v; }
static inline float rdf(uint32_t a) { float v; memcpy(&v, G + a, 4); return v; }
static inline double rdd(uint32_t a) { double v; memcpy(&v, G + a, 8); return v; }
static inline void wrf(uint32_t a, float v) { memcpy(G + a, &v, 4); }
static inline void wrd(uint32_t a, double v) { memcpy(G + a, &v, 8); }
static inline uint64_t rd64(uint32_t a) { uint64_t v; memcpy(&v, G + a, 8); return v; }
static inline void wr64(uint32_t a, uint64_t v) { memcpy(G + a, &v, 8); }

// Guest memory map
#define GUEST_THUNKS     0x03000000u  // import thunks (16 bytes each)
#define GUEST_THUNKS_SZ  0x00010000u
#define GUEST_FPRET      0x0300fff0u  // double slot loaded by fp-returning thunks
#define GUEST_RETMAGIC   0x0300ffe0u  // 'int 0x81' : end of host->guest call
#define GUEST_DATA       0x03010000u  // imported data objects
#define GUEST_DATA_SZ    0x00100000u
#define GUEST_HANDLES    0x03200000u  // opaque handle space (never dereferenced)
#define GUEST_HANDLES_SZ 0x00e00000u
#define GUEST_LTHUNKS    0x07000000u  // entry thunks of lifted functions (8 bytes each)
#define GUEST_LTHUNKS_SZ 0x00010000u
#define GUEST_STACK_TOP  0x06000000u  // main thread stack: 0x04000000..0x06000000
#define GUEST_STACK_SZ   0x02000000u
#define GUEST_HEAP       0x10000000u
#define GUEST_HEAP_END   0xF0000000u

// guest heap (dlmalloc mspace over the guest region)
uint32_t gmalloc(uint32_t n);
uint32_t gcalloc(uint32_t n, uint32_t m);
uint32_t grealloc(uint32_t p, uint32_t n);
void gfree(uint32_t p);
uint32_t gstrdup(const char *s);
// bump allocator for permanent imported data
uint32_t gdata_alloc(uint32_t n, uint32_t align);

// ---------------------------------------------------------------------------
// Per-thread CPU
// ---------------------------------------------------------------------------
typedef struct Cpu {
    uc_engine *uc;
    uint32_t esp;          // esp at thunk entry: [esp] = return address, args at esp+4
    uint32_t eax, edx;     // return values
    double fret;           // floating point return
    int regs_dirty;        // handler wrote registers itself (setjmp/longjmp), skip eax/edx writeback
    int depth;             // nested guest call depth
    uint32_t stack_lo, stack_hi;
    int tid;
    uint32_t errno_addr;   // guest int holding this thread's errno
    uint32_t gsp, gbp;     // guest esp/ebp where host->guest calls build their frame (set at every import entry)
} Cpu;

extern __thread Cpu *cur_cpu;

static inline uint32_t arg32(Cpu *c, int i) { return rd32(c->esp + 4 + 4 * i); }
static inline float argf(Cpu *c, int i) { return rdf(c->esp + 4 + 4 * i); }
static inline double argd(Cpu *c, int i) { return rdd(c->esp + 4 + 4 * i); }  // occupies slots i,i+1
static inline uint64_t arg64(Cpu *c, int i) { return rd64(c->esp + 4 + 4 * i); }

#define A(i)  arg32(c, i)
#define AS(i) ((int32_t)arg32(c, i))
#define AF(i) argf(c, i)
#define AD(i) argd(c, i)
#define P(i)  GPn(arg32(c, i))
#define S(i)  ((const char *)GPn(arg32(c, i)))
#define RET(v)   do { c->eax = (uint32_t)(v); return; } while (0)
#define RET64(v) do { uint64_t _v = (uint64_t)(v); c->eax = (uint32_t)_v; c->edx = (uint32_t)(_v >> 32); return; } while (0)
#define RETF(v)  do { c->fret = (double)(v); return; } while (0)

// ---------------------------------------------------------------------------
// Import registry
// ---------------------------------------------------------------------------
typedef void (*import_fn)(Cpu *c);
enum {
    IMP_FPRET  = 1,   // returns float/double in st(0)
    IMP_SRET   = 2,   // returns struct via hidden pointer (callee pops 4)
    IMP_QUIET  = 4,   // don't trace
};
void reg_import(const char *sym, import_fn fn, int flags);
void reg_data(const char *sym, uint32_t (*make)(void));   // returns guest address of data object
uint32_t data_addr(const char *sym);   // guest address of registered data object (made once, cached)

#define HOOKN(cname, sym, flags)                                               \
    static void h_##cname(Cpu *c);                                             \
    __attribute__((constructor)) static void r_##cname(void) { reg_import(sym, h_##cname, flags); } \
    static void h_##cname(Cpu *c)
#define HOOK(name, flags) HOOKN(name, "_" #name, flags)

// replace a function defined in the game binary with a host implementation (same calling convention as imports)
#define GHOOK(cname, guestsym, flags) HOOKN(cname, "!" guestsym, flags)

#define DATAN(cname, sym)                                                       \
    static uint32_t d_##cname(void);                                           \
    __attribute__((constructor)) static void rd_##cname(void) { reg_data(sym, d_##cname); } \
    static uint32_t d_##cname(void)

// ---------------------------------------------------------------------------
// Execution
// ---------------------------------------------------------------------------
Cpu *cpu_new(uint32_t stack_lo, uint32_t stack_hi);
uc_engine *cpu_uc(Cpu *c);
void emu_note_fallback(uint32_t fn, const char *why);   // Unicorn engine of this thread, created on first use (fallback for non-lifted code)
// call a guest function (cdecl) from host code; works nested inside a handler
uint32_t guest_call(Cpu *c, uint32_t fn, int nargs, const uint32_t *args);
uint64_t guest_call64(Cpu *c, uint32_t fn, int nargs, const uint32_t *args);
void guest_backtrace(Cpu *c, const char *why);
const char *sym_name(uint32_t addr, uint32_t *off);
uint32_t sym_addr(const char *name);   // guest symbol lookup (defined symbols of the game binary)
void emu_fatal(Cpu *c, const char *fmt, ...) __attribute__((noreturn, format(printf, 2, 3)));

// handle table: map opaque guest handles <-> host pointers
uint32_t handle_new(void *host, int type);
void *handle_get(uint32_t h, int type);
void handle_free(uint32_t h);

// import thunk for a symbol (creates one if needed); used by dlsym-style lookups
uint32_t import_thunk(const char *sym);
int import_lookup(const char *sym);      // import id (creates the thunk if needed)
int import_invoke(Cpu *c, int id);       // run import with c->esp at return address; returns IMP_* flags
// lifted (statically recompiled) code: entry hook called on 'int 0x82' at GUEST_LTHUNKS + idx*8
typedef void (*lifted_entry_fn)(Cpu *c, uint32_t idx, uint32_t eip);
void emu_set_lifted_entry(lifted_entry_fn fn);
uint32_t emu_lifted_thunk(uint32_t idx);
int recomp_call(Cpu *c, uint32_t fn, uint32_t esp, uint64_t *ret);   // src/recomp.c
void recomp_longjmp(Cpu *c, uint32_t b, uint32_t v) __attribute__((noreturn));   // src/recomp.c
// set guest errno from host errno
static inline void set_gerrno(Cpu *c, int e) { if (c->errno_addr) wr32(c->errno_addr, (uint32_t)e); }

extern int g_trace;   // trace import calls
#define LOG(...) do { fprintf(stderr, __VA_ARGS__); } while (0)

// guest-format helpers (gfmt.c)
int gvformat(char *out, size_t n, const char *fmt, uint32_t ap);
int gvscan(const char *in, const char *fmt, uint32_t ap);

int import_count(void);
void import_snapshot(uint32_t *out);
void import_report(FILE *f, const uint32_t *snap, int frames);
