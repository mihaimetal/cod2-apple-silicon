// Runtime glue between Unicorn-emulated guest code and statically recompiled (lifted) guest functions
// (recomp/lift -> recomp/liblifted.a). See recomp/rt.h for the lifted-code model.
//
// COD2_LIFT=all (default) | 0/none (pure Unicorn) | sym,sym,0xaddr,...   enable lifted code for these functions (entry patched with jmp to an
//                                      'int 0x82' thunk); lifted code then calls other lifted code directly.
// COD2_LIFT_SKIP=sym,0xaddr,...        never enter lifted code at these functions.
#include <math.h>
#include <setjmp.h>
#include "emu.h"
#include "../recomp/rt.h"

extern const LiftedEnt lifted_table[];
extern const int lifted_count;
extern const char *const lifted_imports[];

// guest longjmp from lifted code: the bridge sets Unicorn's registers, then we unwind the host C frames of
// lifted code back to the innermost lifted_enter (same guest nesting depth as the jmp_buf's setjmp).
typedef struct EnterFrame { jmp_buf jb; struct EnterFrame *up; } EnterFrame;
static __thread EnterFrame *enter_top;

// guest setjmp from lifted code: the host jmp_buf lives in a per-thread slot keyed by the guest jmp_buf address
typedef struct { uint32_t gbuf; R *r; EnterFrame *enter; int depth; uint32_t cesp, esp, ebx, esi, edi, ebp; jmp_buf hj; } LJmp;
#define NLJMP 32
static __thread LJmp ljmp[NLJMP];
int *rt_setjmp(R *r) {
    Cpu *c = cur_cpu; uint32_t b = rd32(r->esp + 4); int i, fr = -1;
    for (i = 0; i < NLJMP; i++) { if (ljmp[i].gbuf == b) break; if (fr < 0 && !ljmp[i].gbuf) fr = i; }
    if (i == NLJMP) { if (fr < 0) emu_fatal(c, "rt_setjmp: too many jmp_bufs"); i = fr; }
    LJmp *j = &ljmp[i];
    *j = (LJmp){ b, r, enter_top, c->depth, c->esp, r->esp, r->ebx, r->esi, r->edi, r->ebp };
    wr32(b + 0, r->ebx); wr32(b + 4, r->esi); wr32(b + 8, r->edi); wr32(b + 12, r->ebp);
    wr32(b + 16, r->esp + 4); wr32(b + 20, rd32(r->esp));
    wr32(b + 24, 0x80000000u | i);   // tag: lifted setjmp slot i (Unicorn setjmp stores the call depth here)
    r->eax = 0;
    return j->hj;
}
// called by the longjmp bridge when the guest jmp_buf was set by lifted code; does not return
void recomp_longjmp(Cpu *c, uint32_t b, uint32_t v) {
    uint32_t tag = rd32(b + 24); LJmp *j = &ljmp[tag & (NLJMP - 1)];
    if ((tag & ~(uint32_t)(NLJMP - 1)) != 0x80000000u || j->gbuf != b) emu_fatal(c, "longjmp: stale lifted jmp_buf %08x", b);
    if (j->depth != c->depth) emu_fatal(c, "longjmp to lifted setjmp across Unicorn frames (depth %d -> %d)", c->depth, j->depth);
    R *r = j->r;
    r->ebx = j->ebx; r->esi = j->esi; r->edi = j->edi; r->ebp = j->ebp; r->esp = j->esp; r->eax = v ? v : 1; r->top = 0;
    enter_top = j->enter; c->esp = j->cesp; c->regs_dirty = 0;
    _longjmp(j->hj, 1);
}

static int imap[1024];
static void call_import_id(R *r, int id, const char *name);   // lifted import index -> emu import id + 1

static const LiftedEnt *find(uint32_t a) {
    int lo = 0, hi = lifted_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (lifted_table[m].a == a) return &lifted_table[m];
        if (lifted_table[m].a < a) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}

// ---- x87 80-bit extended <-> double ----
static double from80(const uint8_t *p) {
    uint64_t m; uint16_t se; memcpy(&m, p, 8); memcpy(&se, p + 8, 2);
    int e = se & 0x7fff; double s = (se & 0x8000) ? -1.0 : 1.0;
    if (e == 0 && m == 0) return s * 0.0;
    if (e == 0x7fff) return (m << 1) ? NAN : s * INFINITY;
    return s * ldexp((double)m, e - 16383 - 63);
}
static void to80(uint8_t *p, double v) {
    uint64_t m = 0; uint16_t se = signbit(v) ? 0x8000 : 0;
    if (isnan(v)) { se |= 0x7fff; m = 0xC000000000000000ull; }
    else if (isinf(v)) { se |= 0x7fff; m = 0x8000000000000000ull; }
    else if (v != 0) { int e; double f = frexp(fabs(v), &e); m = (uint64_t)ldexp(f, 64); se |= (uint16_t)(e - 1 + 16383); }
    memcpy(p, &m, 8); memcpy(p + 8, &se, 2);
}
double rt_rd80(uint32_t a) { return from80(G + a); }
void rt_wr80(uint32_t a, double v) { to80(G + a, v); }

static inline void fpush(R *r, double v) { r->top = (r->top - 1) & 7; r->st[r->top] = v; }

// ---- register sync with Unicorn ----
static const int gpr_ids[8] = { UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBX,
                                UC_X86_REG_ESP, UC_X86_REG_EBP, UC_X86_REG_ESI, UC_X86_REG_EDI };
static void uc_to_r(uc_engine *uc, R *r) {
    void *p[8] = { &r->eax, &r->ecx, &r->edx, &r->ebx, &r->esp, &r->ebp, &r->esi, &r->edi };
    uc_reg_read_batch(uc, (int *)gpr_ids, p, 8);
}
static void r_to_uc(uc_engine *uc, R *r) {
    void *p[8] = { &r->eax, &r->ecx, &r->edx, &r->ebx, &r->esp, &r->ebp, &r->esi, &r->edi };
    uc_reg_write_batch(uc, (int *)gpr_ids, p, 8);
}

// ---- run guest code under Unicorn from lifted code (r->esp at the pushed return address) ----
static const int save_ids[] = { UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_ESI,
                                UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP, UC_X86_REG_EIP, UC_X86_REG_EFLAGS };
#define NSAVE 10
static void run_unicorn(R *r, uint32_t fn) {
    Cpu *c = cur_cpu; emu_note_fallback(fn, "lifted call"); uc_engine *uc = cpu_uc(c);
    uint32_t saved[NSAVE]; void *ptrs[NSAVE];
    for (int i = 0; i < NSAVE; i++) ptrs[i] = &saved[i];
    uc_reg_read_batch(uc, (int *)save_ids, ptrs, NSAVE);
    Cpu keep = *c;
    uint32_t slot = r->esp, oldret = rd32(slot), magic = GUEST_RETMAGIC + c->depth;
    wr32(slot, magic);
    r_to_uc(uc, r);
    if (++c->depth >= 16) emu_fatal(c, "guest call nesting too deep (lifted fallback)");
    uc_err e = uc_emu_start(uc, fn, magic, 0, 0);
    c->depth--;
    if (e) emu_fatal(c, "uc_emu_start(%08x) from lifted code: %s", fn, uc_strerror(e));
    uint32_t eip = 0; uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    if (eip != magic) emu_fatal(c, "lifted fallback %08x stopped at %08x", fn, eip);
    uc_to_r(uc, r);
    wr32(slot, oldret);
    // float/double return value left in st(0)
    uint32_t fpsw = 0; uc_reg_read(uc, UC_X86_REG_FPSW, &fpsw);
    if ((fpsw >> 11) & 7) {
        uint8_t st0[10] = {0}; uc_reg_read(uc, UC_X86_REG_ST0, st0);
        fpush(r, from80(st0));
        fpsw &= ~0x3800u; uc_reg_write(uc, UC_X86_REG_FPSW, &fpsw);
        uint32_t tag = 0xffff; uc_reg_write(uc, UC_X86_REG_FPTAG, &tag);
    }
    uc_reg_write_batch(uc, (int *)save_ids, ptrs, NSAVE);
    int depth = c->depth; *c = keep; c->depth = depth;
}

// target is an import thunk, or a game function patched with 'jmp <import thunk>' (GHOOK): call the host
// function directly instead of entering Unicorn. Returns 0 if not.
static int try_import(R *r, uint32_t t) {
    if (G[t] == 0xE9) { int32_t rel; memcpy(&rel, G + t + 1, 4); t = t + 5 + rel; }
    if (t < GUEST_THUNKS || t >= GUEST_THUNKS + GUEST_THUNKS_SZ || (t & 15) || G[t] != 0xB8) return 0;
    call_import_id(r, (int)rd32(t + 1), NULL);
    r->esp += 4;   // the thunk's ret
    return 1;
}
void rt_fallback(R *r, uint32_t fn) { if (!try_import(r, fn)) run_unicorn(r, fn); }
void rt_call_indirect(R *r, uint32_t t) {
    const LiftedEnt *e = find(t);
    if (e) e->f(r); else if (!try_import(r, t)) run_unicorn(r, t);
}
void rt_jump_indirect(R *r, uint32_t t) { rt_call_indirect(r, t); }
void rt_unreachable(R *r, uint32_t eip, const char *why) {
    emu_fatal(cur_cpu, "lifted code: unreachable at %08x (%s), esp=%08x", eip, why, r->esp);
}

// run emu import `id` with r->esp at the pushed return address (does not pop it)
static void call_import_id(R *r, int id, const char *name) {
    Cpu *c = cur_cpu;
    // nested guest calls (callbacks) and backtraces start from here
    c->gsp = r->esp; c->gbp = r->ebp;
    uint32_t keep_esp = c->esp;
    c->esp = r->esp;
    int fl = import_invoke(c, id);
    if (c->regs_dirty) {
        if (!name || !strstr(name, "longjmp") || !enter_top) emu_fatal(c, "import %s rewrote registers from lifted code", name ? name : "?");
        _longjmp(enter_top->jb, 1);   // _setjmp/_longjmp: no signal-mask syscalls (were 12% of main thread)
    }
    c->esp = keep_esp;
    r->eax = c->eax; r->edx = c->edx;
    if (fl & IMP_FPRET) fpush(r, c->fret);
    if (fl & IMP_SRET) r->esp += 4;
}
void rt_call_import(R *r, int idx) {
    int id = imap[idx] - 1;
    if (id < 0) {
        const char *n = lifted_imports[idx];
        if (strstr(n, "setjmp")) emu_fatal(cur_cpu, "lifted code calls %s (unsupported)", n);
        imap[idx] = (id = import_lookup(n)) + 1;
    }
    call_import_id(r, id, lifted_imports[idx]);
}

// ---- entry from Unicorn ----
static uint32_t *ent_addr;   // thunk index -> lifted_table index
static uint32_t n_enabled;
static int lift_all;   // COD2_LIFT=all without COD2_LIFT_SKIP: any lifted function may be entered

static void lifted_enter(Cpu *c, uint32_t idx, uint32_t eip) {
    uc_engine *uc = c->uc;
    R r; memset(&r, 0, sizeof r);
    r.fcw = 0x37f;
    uc_to_r(uc, &r);
    uint32_t esp0 = r.esp, ret = rd32(esp0);
    EnterFrame fr; fr.up = enter_top;
    if (_setjmp(fr.jb)) { enter_top = fr.up; return; }   // guest longjmp: Unicorn registers already set
    enter_top = &fr;
    lifted_table[ent_addr[idx]].f(&r);
    enter_top = fr.up;
    uint32_t nesp = r.esp - 4;   // thunk's 'ret' pops `ret` again (callee-popped args already gone)
    wr32(nesp, ret);
    r.esp = nesp;
    r_to_uc(uc, &r);
    if (r.top != 0) {            // float return in st(0): continue at the thunk's 'fld qword [esp-16]; ret'
        wrd(nesp - 16, r.st[r.top]);
        uint32_t ne = eip + 1; uc_reg_write(uc, UC_X86_REG_EIP, &ne);
    }
}

static int in_list(const char *list, uint32_t a) {
    if (!list) return 0;
    uint32_t off; const char *n = sym_name(a, &off);
    char buf[512]; snprintf(buf, sizeof buf, "%s", list);
    for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
        if (!strncmp(t, "0x", 2) ? strtoul(t, 0, 16) == a : (n && off == 0 && !strcmp(t, n))) return 1;
    }
    return 0;
}

void recomp_init(void) {
    const char *on = getenv("COD2_LIFT"), *skip = getenv("COD2_LIFT_SKIP");
    if (!on || !*on) on = "all";                       // default: everything lifted
    if (!strcmp(on, "0") || !strcmp(on, "none")) return; // COD2_LIFT=0: pure Unicorn
    int all = !strcmp(on, "all");
    lift_all = all && !(skip && *skip);
    ent_addr = calloc(lifted_count, sizeof *ent_addr);
    emu_set_lifted_entry(lifted_enter);
    int n = 0, small = 0;
    for (int i = 0; i < lifted_count; i++) {
        uint32_t a = lifted_table[i].a;
        if (!all && !in_list(on, a)) continue;
        if (in_list(skip, a)) continue;
        int ok = 1;   // need 5 bytes of this function for the jmp
        for (uint32_t k = 1; k < 5; k++) { uint32_t off; sym_name(a + k, &off); if (off == 0) ok = 0; }
        if (!ok) { small++; continue; }
        uint32_t t = emu_lifted_thunk(n);
        if (!t) break;
        ent_addr[n] = i;
        uint8_t *p = G + a; p[0] = 0xE9; uint32_t rel = t - (a + 5); memcpy(p + 1, &rel, 4);
        n++;
    }
    n_enabled = n;
    LOG("[recomp] %d lifted functions enabled (%d too small to patch), %d available\n", n, small, lifted_count);
}

// host -> guest call fast path (guest_call): if `fn` is patched to a lifted entry, run it natively with esp at the
// pushed return address. Returns 0 = not lifted, 1 = done (*ret = edx:eax), 2 = guest longjmp out of it
// (Unicorn registers already point at the longjmp target; caller resumes Unicorn there).
int recomp_call(Cpu *c, uint32_t fn, uint32_t esp, uint64_t *ret) {
    if (!n_enabled) return 0;
    const LiftedEnt *le = NULL;
    if (G[fn] == 0xE9) {
        int32_t rel; memcpy(&rel, G + fn + 1, 4);
        uint32_t t = fn + 5 + rel;
        if (t >= GUEST_LTHUNKS && t < GUEST_LTHUNKS + n_enabled * 8 && !(t & 7)) le = &lifted_table[ent_addr[(t - GUEST_LTHUNKS) / 8]];
    }
    if (!le && lift_all) le = find(fn);   // e.g. functions too small to patch
    if (!le) return 0;
    R r; memset(&r, 0, sizeof r);
    r.fcw = 0x37f;
    r.esp = esp;
    r.ebp = c->gbp;
    EnterFrame fr; fr.up = enter_top;
    if (_setjmp(fr.jb)) { enter_top = fr.up; return 2; }
    enter_top = &fr;
    le->f(&r);
    enter_top = fr.up;
    *ret = r.eax | ((uint64_t)r.edx << 32);
    return 1;
}
