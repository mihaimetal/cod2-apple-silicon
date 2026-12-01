// NO_UNICORN builds: just enough of the Unicorn API to compile the fallback paths without libunicorn.
// cpu_uc() is fatal in such builds, so none of these are ever reached with a real engine.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
typedef struct uc_struct uc_engine;
typedef size_t uc_hook;
typedef enum { UC_ERR_OK = 0, UC_ERR_NOUNICORN = 1 } uc_err;
typedef enum { UC_MEM_READ_UNMAPPED = 19, UC_MEM_WRITE_UNMAPPED, UC_MEM_FETCH_UNMAPPED } uc_mem_type;
enum { UC_ARCH_X86 = 4, UC_MODE_32 = 4, UC_PROT_READ = 1, UC_PROT_WRITE = 2, UC_PROT_ALL = 7,
       UC_HOOK_INTR = 1, UC_HOOK_INSN_INVALID = 1 << 14, UC_HOOK_MEM_UNMAPPED = 0x70 };
enum { UC_X86_REG_EAX = 19, UC_X86_REG_EBP, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDI, UC_X86_REG_EDX,
       UC_X86_REG_EFLAGS, UC_X86_REG_EIP, UC_X86_REG_ESI, UC_X86_REG_ESP, UC_X86_REG_CR0, UC_X86_REG_CR4,
       UC_X86_REG_FPSW, UC_X86_REG_FPTAG, UC_X86_REG_ST0 };
static inline void uc_none_(void) { abort(); }
static inline uc_err uc_open(int a, int m, uc_engine **u) { (void)a; (void)m; *u = 0; return UC_ERR_NOUNICORN; }
static inline const char *uc_strerror(uc_err e) { (void)e; return "built without Unicorn (NO_UNICORN)"; }
static inline uc_err uc_reg_read(uc_engine *u, int r, void *v) { (void)u; (void)r; (void)v; uc_none_(); return 1; }
static inline uc_err uc_reg_write(uc_engine *u, int r, const void *v) { (void)u; (void)r; (void)v; uc_none_(); return 1; }
static inline uc_err uc_reg_read_batch(uc_engine *u, int *r, void **v, int n) { (void)u; (void)r; (void)v; (void)n; uc_none_(); return 1; }
static inline uc_err uc_reg_write_batch(uc_engine *u, int *r, void *const *v, int n) { (void)u; (void)r; (void)v; (void)n; uc_none_(); return 1; }
static inline uc_err uc_emu_start(uc_engine *u, uint64_t b, uint64_t e, uint64_t t, size_t c) { (void)u; (void)b; (void)e; (void)t; (void)c; uc_none_(); return 1; }
static inline uc_err uc_mem_map_ptr(uc_engine *u, uint64_t a, size_t s, uint32_t p, void *h) { (void)u; (void)a; (void)s; (void)p; (void)h; uc_none_(); return 1; }
static inline uc_err uc_hook_add(uc_engine *u, uc_hook *h, int t, void *cb, void *ud, uint64_t b, uint64_t e, ...) { (void)u; (void)h; (void)t; (void)cb; (void)ud; (void)b; (void)e; uc_none_(); return 1; }
