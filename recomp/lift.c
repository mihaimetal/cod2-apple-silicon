// lift <thin-i386-macho> [-o out.c] [-f sym|addr]... [-stats N]
// Static recompiler: x86 (i386 Mach-O, function boundaries from the symbol table) -> C (see rt.h).
//   -f   lift only the named functions (default: all)
//   -stats N  print how many functions are fully liftable and the top N blocking mnemonics
// A function containing any unhandled instruction is not emitted (runtime falls back to Unicorn).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <capstone/capstone.h>

#define IMG_SZ 0x3000000u
static uint8_t *img;
typedef struct { uint32_t a; char *n; int stub; } Sym;   // stub: 1 = import stub "@name"
static Sym *sy; static int ns;
static uint32_t text_lo, text_hi;              // span of all code sections
static uint32_t code_lo[4], code_hi[4]; static int ncode;   // __text, __textcoal_nt
static int code_sec(uint32_t a) { for (int i = 0; i < ncode; i++) if (a >= code_lo[i] && a < code_hi[i]) return i; return -1; }
static csh cs;

static int symcmp(const void *a, const void *b) { uint32_t x = ((Sym *)a)->a, y = ((Sym *)b)->a; return x < y ? -1 : x > y; }
static int sym_find(uint32_t a) { int lo = 0, hi = ns - 1; while (lo <= hi) { int m = (lo + hi) / 2; if (sy[m].a == a) { while (m > 0 && sy[m - 1].a == a) m--; return m; } if (sy[m].a < a) lo = m + 1; else hi = m - 1; } return -1; }
static int is_func_start(uint32_t a) { int i = sym_find(a); return i >= 0 && !sy[i].stub && code_sec(a) >= 0; }
static uint32_t func_end(uint32_t a) { int i = sym_find(a), k = code_sec(a); while (i + 1 < ns && sy[i + 1].a == a) i++; return i + 1 < ns && sy[i + 1].a < code_hi[k] ? sy[i + 1].a : code_hi[k]; }

// ---- import table (index -> name) emitted at the end ----
static char *imps[4096]; static int nimps;
static int imp_index(const char *n) { for (int i = 0; i < nimps; i++) if (!strcmp(imps[i], n)) return i; imps[nimps] = strdup(n); return nimps++; }

static void load(const char *path) {
    int fd = open(path, O_RDONLY); struct stat st; if (fd < 0 || fstat(fd, &st)) { perror(path); exit(1); }
    uint8_t *f = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    img = calloc(1, IMG_SZ);
    struct mach_header *h = (void *)f; uint8_t *lc = (uint8_t *)(h + 1);
    struct symtab_command *stc = 0; struct dysymtab_command *dy = 0; struct section *ss[32]; int nss = 0;
    for (uint32_t i = 0; i < h->ncmds; i++) {
        struct load_command *l = (void *)lc;
        if (l->cmd == LC_SEGMENT) {
            struct segment_command *s = (void *)l;
            if (s->filesize && s->vmaddr + s->filesize <= IMG_SZ && strcmp(s->segname, "__LINKEDIT")) memcpy(img + s->vmaddr, f + s->fileoff, s->filesize);
            struct section *sc = (void *)(s + 1);
            for (uint32_t k = 0; k < s->nsects; k++) {
                uint32_t t = sc[k].flags & SECTION_TYPE;
                if (t == S_SYMBOL_STUBS || t == S_NON_LAZY_SYMBOL_POINTERS || t == S_LAZY_SYMBOL_POINTERS) ss[nss++] = &sc[k];
                if ((!strcmp(sc[k].sectname, "__text") || !strcmp(sc[k].sectname, "__textcoal_nt")) && !strcmp(sc[k].segname, "__TEXT")) {
                    code_lo[ncode] = sc[k].addr; code_hi[ncode] = sc[k].addr + sc[k].size; ncode++;
                    if (!text_lo || sc[k].addr < text_lo) text_lo = sc[k].addr;
                    if (sc[k].addr + sc[k].size > text_hi) text_hi = sc[k].addr + sc[k].size;
                }
            }
        }
        if (l->cmd == LC_DYSYMTAB) dy = (void *)l;
        if (l->cmd == LC_SYMTAB) stc = (void *)l;
        lc += l->cmdsize;
    }
    struct nlist *n = (void *)(f + stc->symoff); char *str = (char *)f + stc->stroff;
    sy = calloc(stc->nsyms + 200000, sizeof *sy);
    for (uint32_t i = 0; i < stc->nsyms; i++)
        if (!(n[i].n_type & N_STAB) && (n[i].n_type & N_TYPE) == N_SECT) { sy[ns].a = n[i].n_value; sy[ns].n = str + n[i].n_un.n_strx; ns++; }
    uint32_t *ind = (void *)(f + dy->indirectsymoff);
    for (int j = 0; j < nss; j++) {
        uint32_t t = ss[j]->flags & SECTION_TYPE, es = t == S_SYMBOL_STUBS ? ss[j]->reserved2 : 4;
        if (t != S_SYMBOL_STUBS) continue;
        for (uint32_t k = 0; k < ss[j]->size / es; k++) {
            uint32_t ix = ind[ss[j]->reserved1 + k];
            if (ix & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS)) continue;
            sy[ns].a = ss[j]->addr + k * es; sy[ns].n = str + n[ix].n_un.n_strx; sy[ns].stub = 1; ns++;
        }
    }
    qsort(sy, ns, sizeof *sy, symcmp);
}

// ---------------------------------------------------------------------------
// Emission helpers
// ---------------------------------------------------------------------------
static char *out; static size_t outn, outcap;
static void E(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    char b[4096]; int k = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (outn + k + 1 > outcap) { outcap = (outcap + k + 1) * 2; out = realloc(out, outcap); }
    memcpy(out + outn, b, k + 1); outn += k;
}
static uint8_t *called, *lifted;   // per-address bitmaps (byte per address in __text range)
static const char *fail_reason;   // set when an instruction cannot be lifted
static void fail(const char *why) { if (!fail_reason) fail_reason = strdup(why); }

static const char *full_reg(x86_reg r, int *part) {
    // part: 4 = full 32, 2 = low 16, 1 = low 8, 8 = high 8
    switch (r) {
#define R4(e, x, l, h) case X86_REG_##e: *part = 4; return #x; case X86_REG_##l: *part = 1; return #x; case X86_REG_##h: *part = 8; return #x;
    R4(EAX, eax, AL, AH) R4(ECX, ecx, CL, CH) R4(EDX, edx, DL, DH) R4(EBX, ebx, BL, BH)
#undef R4
    case X86_REG_AX: *part = 2; return "eax"; case X86_REG_CX: *part = 2; return "ecx";
    case X86_REG_DX: *part = 2; return "edx"; case X86_REG_BX: *part = 2; return "ebx";
    case X86_REG_ESP: *part = 4; return "esp"; case X86_REG_EBP: *part = 4; return "ebp";
    case X86_REG_ESI: *part = 4; return "esi"; case X86_REG_EDI: *part = 4; return "edi";
    case X86_REG_SP: *part = 2; return "esp"; case X86_REG_BP: *part = 2; return "ebp";
    case X86_REG_SI: *part = 2; return "esi"; case X86_REG_DI: *part = 2; return "edi";
    default: return 0;
    }
}

// effective address expression of a memory operand
static const char *ea(cs_x86_op *o) {
    static char b[8][160]; static int bi; char *s = b[bi++ & 7];
    if (o->mem.segment != X86_REG_INVALID) fail("segment override");
    int p; int k = snprintf(s, 160, "(uint32_t)(");
    if (o->mem.base != X86_REG_INVALID) { const char *n = full_reg(o->mem.base, &p); if (!n || p != 4) fail("ea base"); k += snprintf(s + k, 160 - k, "%s + ", n ? n : "?"); }
    if (o->mem.index != X86_REG_INVALID) { const char *n = full_reg(o->mem.index, &p); if (!n || p != 4) fail("ea index"); k += snprintf(s + k, 160 - k, "%s*%d + ", n ? n : "?", o->mem.scale); }
    snprintf(s + k, 160 - k, "0x%xu)", (uint32_t)o->mem.disp);
    return s;
}

// C expression reading integer operand o (zero-extended to uint32_t)
static const char *rd(cs_x86_op *o) {
    static char b[8][200]; static int bi; char *s = b[bi++ & 7]; int p;
    switch (o->type) {
    case X86_OP_REG: {
        const char *n = full_reg(o->reg, &p); if (!n) { fail("reg"); return "0"; }
        if (p == 4) snprintf(s, 200, "%s", n);
        else if (p == 2) snprintf(s, 200, "(uint16_t)%s", n);
        else if (p == 1) snprintf(s, 200, "(uint8_t)%s", n);
        else snprintf(s, 200, "(uint8_t)(%s >> 8)", n);
        return s;
    }
    case X86_OP_IMM: {
        uint32_t v = (uint32_t)o->imm; if (o->size == 1) v &= 0xff; else if (o->size == 2) v &= 0xffff;
        snprintf(s, 200, "0x%xu", v); return s;
    }
    case X86_OP_MEM:
        snprintf(s, 200, "%s(%s)", o->size == 1 ? "RD8" : o->size == 2 ? "RD16" : o->size == 4 ? "RD32" : (fail("mem size"), "RD32"), ea(o));
        return s;
    default: fail("op type"); return "0";
    }
}
// statement writing value expression v to operand o
static void wr(cs_x86_op *o, const char *v) {
    int p;
    if (o->type == X86_OP_REG) {
        const char *n = full_reg(o->reg, &p); if (!n) { fail("wreg"); return; }
        if (p == 4) E("%s = %s;", n, v);
        else if (p == 2) E("%s = (%s & 0xffff0000u) | (uint16_t)(%s);", n, n, v);
        else if (p == 1) E("%s = (%s & ~0xffu) | (uint8_t)(%s);", n, n, v);
        else E("%s = (%s & ~0xff00u) | ((uint32_t)(uint8_t)(%s) << 8);", n, n, v);
    } else if (o->type == X86_OP_MEM) {
        E("%s(%s, %s);", o->size == 1 ? "WR8" : o->size == 2 ? "WR16" : "WR32", ea(o), v);
    } else fail("write to imm");
}
#define SZI(sz) ((sz) == 1 ? 0 : (sz) == 2 ? 1 : 2)
#define CC_LOGIC_OP(sz) (4 * 4 + SZI(sz))
static const char *uty(int sz) { return sz == 1 ? "uint8_t" : sz == 2 ? "uint16_t" : "uint32_t"; }
static const char *sty(int sz) { return sz == 1 ? "int8_t" : sz == 2 ? "int16_t" : "int32_t"; }

// ---------------------------------------------------------------------------
// Per-function lifting
// ---------------------------------------------------------------------------
// PIC jump table: `mov R,[B+I*4+d]; add R,B; jmp R` with B = pc from get_pc_thunk; entries are (target - bval)
typedef struct { uint32_t jmp, bval, tab; int n; } PicTab;
typedef struct { uint32_t lo, hi; uint32_t *labels; int nl, capl; PicTab pt[64]; int npt; } Fn;
static void add_label(Fn *f, uint32_t a) {
    for (int i = 0; i < f->nl; i++) if (f->labels[i] == a) return;
    if (f->nl == f->capl) { f->capl = f->capl ? f->capl * 2 : 16; f->labels = realloc(f->labels, f->capl * sizeof(uint32_t)); }
    f->labels[f->nl++] = a;
}
static int is_label(Fn *f, uint32_t a) { for (int i = 0; i < f->nl; i++) if (f->labels[i] == a) return 1; return 0; }

static int cond_of(unsigned id) {
    switch (id) {
    case X86_INS_JO: case X86_INS_SETO: case X86_INS_CMOVO: return 0;
    case X86_INS_JNO: case X86_INS_SETNO: case X86_INS_CMOVNO: return 1;
    case X86_INS_JB: case X86_INS_SETB: case X86_INS_CMOVB: return 2;
    case X86_INS_JAE: case X86_INS_SETAE: case X86_INS_CMOVAE: return 3;
    case X86_INS_JE: case X86_INS_SETE: case X86_INS_CMOVE: return 4;
    case X86_INS_JNE: case X86_INS_SETNE: case X86_INS_CMOVNE: return 5;
    case X86_INS_JBE: case X86_INS_SETBE: case X86_INS_CMOVBE: return 6;
    case X86_INS_JA: case X86_INS_SETA: case X86_INS_CMOVA: return 7;
    case X86_INS_JS: case X86_INS_SETS: case X86_INS_CMOVS: return 8;
    case X86_INS_JNS: case X86_INS_SETNS: case X86_INS_CMOVNS: return 9;
    case X86_INS_JP: case X86_INS_SETP: case X86_INS_CMOVP: return 10;
    case X86_INS_JNP: case X86_INS_SETNP: case X86_INS_CMOVNP: return 11;
    case X86_INS_JL: case X86_INS_SETL: case X86_INS_CMOVL: return 12;
    case X86_INS_JGE: case X86_INS_SETGE: case X86_INS_CMOVGE: return 13;
    case X86_INS_JLE: case X86_INS_SETLE: case X86_INS_CMOVLE: return 14;
    case X86_INS_JG: case X86_INS_SETG: case X86_INS_CMOVG: return 15;
    default: return -1;
    }
}

// target of a direct call/jmp (or 0)
static uint32_t direct_target(cs_insn *in) {
    cs_x86 *x = &in->detail->x86;
    return x->op_count == 1 && x->operands[0].type == X86_OP_IMM ? (uint32_t)x->operands[0].imm : 0;
}

// jump table `jmp *TABLE(,%reg,4)` inside [f->lo,f->hi): returns entry count, records labels
static int jump_table(Fn *f, cs_insn *in, uint32_t *tab) {
    cs_x86_op *o = &in->detail->x86.operands[0];
    if (o->type != X86_OP_MEM || o->mem.base != X86_REG_INVALID || o->mem.scale != 4 || o->mem.index == X86_REG_INVALID) return 0;
    *tab = (uint32_t)o->mem.disp; int n = 0;
    for (;; n++) {
        uint32_t a = *tab + 4 * n; if (a + 4 > IMG_SZ) break;
        uint32_t t; memcpy(&t, img + a, 4);
        if (t < f->lo || t >= f->hi) break;
    }
    return n;
}

static void emit_call_target(uint32_t t, uint32_t ret, int tail) {
    int i = sym_find(t);
    if (i >= 0 && sy[i].stub) {
        if (!strcmp(sy[i].n, "_setjmp")) {   // host setjmp in this frame; guest longjmp resumes here (rt.h)
            if (tail) { fail("tail call setjmp"); return; }
            E("PUSH32(0x%xu); STORER; if (_setjmp(rt_setjmp(r))) {} LOADR; esp += 4; /* setjmp */", ret); return;
        }
        if (strstr(sy[i].n, "setjmp")) { fail("calls setjmp"); return; }
        int k = imp_index(sy[i].n);
        if (tail) E("STORER; rt_call_import(r, %d); r->esp += 4; return; /* %s */", k, sy[i].n);
        else E("CALL_IMPORT(%d, 0x%xu); /* %s */", k, ret, sy[i].n);
    } else if (is_func_start(t)) {
        called[t - text_lo] = 1;
        if (tail) E("TAILCALL(f_%08x); /* %s */", t, sy[i].n);
        else E("CALL(f_%08x, 0x%xu); /* %s */", t, ret, sy[i].n);
    } else { char b[64]; snprintf(b, sizeof b, "call/jmp to non-function %x", t); fail(b); }
}


// ---- SSE operands ----
static int xreg(cs_x86_op *o) { return o->type == X86_OP_REG && o->reg >= X86_REG_XMM0 && o->reg <= X86_REG_XMM7 ? o->reg - X86_REG_XMM0 : -1; }
// scalar lane read: kind 'f' float, 'd' double
static const char *xrd(cs_x86_op *o, char k) {
    static char b[8][200]; static int bi; char *s = b[bi++ & 7]; int x = xreg(o);
    if (x >= 0) snprintf(s, 200, "r->xmm[%d].%c[0]", x, k == 'f' ? 'f' : 'g');
    else if (o->type == X86_OP_MEM) snprintf(s, 200, "%s(%s)", k == 'f' ? "RDF" : "RDD", ea(o));
    else { fail("xmm operand"); return "0"; }
    return s;
}
static void xwr(cs_x86_op *o, char k, const char *v) {
    int x = xreg(o);
    if (x >= 0) E("r->xmm[%d].%c[0] = %s;", x, k == 'f' ? 'f' : 'g', v);
    else if (o->type == X86_OP_MEM) E("%s(%s, %s);", k == 'f' ? "WRF" : "WRD", ea(o), v);
    else fail("xmm write");
}
// 128-bit value as an X expression
static const char *xrd128(cs_x86_op *o) {
    static char b[8][200]; static int bi; char *s = b[bi++ & 7]; int x = xreg(o);
    if (x >= 0) snprintf(s, 200, "r->xmm[%d]", x);
    else if (o->type == X86_OP_MEM) snprintf(s, 200, "RDX(%s)", ea(o));
    else { fail("xmm128 operand"); return "r->xmm[0]"; }
    return s;
}
static void xwr128(cs_x86_op *o, const char *v) {
    int x = xreg(o);
    if (x >= 0) E("r->xmm[%d] = %s;", x, v);
    else if (o->type == X86_OP_MEM) E("WRX(%s, %s);", ea(o), v);
    else fail("xmm128 write");
}

static int lift_sse(cs_insn *in) {
    cs_x86 *x = &in->detail->x86; cs_x86_op *o = x->operands;
    const char *m = in->mnemonic; size_t ml = strlen(m);
    char k = ml > 2 && m[ml - 1] == 'd' && m[ml - 2] == 's' ? 'd' : 'f';
    char b[512];
    unsigned id = in->id;
    if (!strncmp(m, "cmp", 3) && ml > 5 && xreg(&o[0]) >= 0 && m[ml - 2] == 's' && (m[ml - 1] == 's' || m[ml - 1] == 'd')) id = m[ml - 1] == 's' ? X86_INS_CMPSS : X86_INS_CMPSD;
    switch (id) {
    case X86_INS_MOVSS: case X86_INS_MOVSD:
        if (x->op_count != 2) return 0;   // string movsd
        if (xreg(&o[0]) >= 0 && xreg(&o[1]) >= 0) { xwr(&o[0], k, xrd(&o[1], k)); return 1; }
        if (xreg(&o[0]) >= 0) { E("{ X _t = {0}; _t.%c[0] = %s; r->xmm[%d] = _t; }", k == 'f' ? 'f' : 'g', xrd(&o[1], k), xreg(&o[0])); return 1; }
        xwr(&o[0], k, xrd(&o[1], k)); return 1;
    case X86_INS_MOVAPS: case X86_INS_MOVAPD: case X86_INS_MOVUPS: case X86_INS_MOVNTPS: case X86_INS_MOVDQA: case X86_INS_MOVDQU:
        xwr128(&o[0], xrd128(&o[1])); return 1;
    case X86_INS_ADDSS: case X86_INS_ADDSD: case X86_INS_SUBSS: case X86_INS_SUBSD:
    case X86_INS_MULSS: case X86_INS_MULSD: case X86_INS_DIVSS: case X86_INS_DIVSD: {
        char op = m[0] == 'a' ? '+' : m[0] == 's' ? '-' : m[0] == 'm' ? '*' : '/';
        snprintf(b, sizeof b, "%s %c %s", xrd(&o[0], k), op, xrd(&o[1], k)); xwr(&o[0], k, b); return 1; }
    case X86_INS_MINSS: case X86_INS_MINSD: case X86_INS_MAXSS: case X86_INS_MAXSD: {
        // x86: min = a < b ? a : b (else second operand, incl. NaN); max = a > b ? a : b
        const char *a = xrd(&o[0], k), *c = xrd(&o[1], k);
        snprintf(b, sizeof b, "({ __typeof__(%s) _a = %s, _b = %s; _a %c _b ? _a : _b; })", a, a, c, m[1] == 'i' ? '<' : '>'); xwr(&o[0], k, b); return 1; }
    case X86_INS_SQRTSS: case X86_INS_SQRTSD:
        snprintf(b, sizeof b, "%s(%s)", k == 'f' ? "__builtin_sqrtf" : "__builtin_sqrt", xrd(&o[1], k)); xwr(&o[0], k, b); return 1;
    case X86_INS_ANDPS: case X86_INS_ANDPD: case X86_INS_ORPS: case X86_INS_XORPS: case X86_INS_XORPD: case X86_INS_PXOR: case X86_INS_ANDNPS: case X86_INS_ANDNPD: case X86_INS_PAND: case X86_INS_POR: {
        if ((in->id == X86_INS_XORPS || in->id == X86_INS_PXOR || in->id == X86_INS_XORPD) && xreg(&o[0]) >= 0 && xreg(&o[0]) == xreg(&o[1])) { E("r->xmm[%d] = (X){0};", xreg(&o[0])); return 1; }
        const char *op = strstr(m, "andn") ? "&~" : (m[0] == 'a' || !strcmp(m, "pand")) ? "&" : (m[0] == 'o' || !strcmp(m, "por")) ? "|" : "^";
        int inv = !strcmp(op, "&~");
        E("{ X _a = %s, _b = %s, _r; _r.q[0] = %s_a.q[0] & _b.q[0]; _r.q[1] = %s_a.q[1] & _b.q[1]; ", xrd128(&o[0]), xrd128(&o[1]), inv ? "~" : "", inv ? "~" : "");
        if (!inv && op[0] != '&') E("_r.q[0] = _a.q[0] %s _b.q[0]; _r.q[1] = _a.q[1] %s _b.q[1]; ", op, op);
        xwr128(&o[0], "_r"); E(" }"); return 1; }
    case X86_INS_CVTSI2SS: case X86_INS_CVTSI2SD:
        snprintf(b, sizeof b, "(%s)(int32_t)%s", in->id == X86_INS_CVTSI2SS ? "float" : "double", rd(&o[1])); xwr(&o[0], in->id == X86_INS_CVTSI2SS ? 'f' : 'd', b); return 1;
    case X86_INS_CVTTSS2SI: case X86_INS_CVTTSD2SI:
        snprintf(b, sizeof b, "rt_cvtt(%s)", xrd(&o[1], in->id == X86_INS_CVTTSS2SI ? 'f' : 'd')); wr(&o[0], b); return 1;
    case X86_INS_CVTSS2SI: case X86_INS_CVTSD2SI:
        snprintf(b, sizeof b, "rt_cvtn(%s)", xrd(&o[1], in->id == X86_INS_CVTSS2SI ? 'f' : 'd')); wr(&o[0], b); return 1;
    case X86_INS_CVTSS2SD: snprintf(b, sizeof b, "(double)%s", xrd(&o[1], 'f')); xwr(&o[0], 'd', b); return 1;
    case X86_INS_CVTSD2SS: snprintf(b, sizeof b, "(float)%s", xrd(&o[1], 'd')); xwr(&o[0], 'f', b); return 1;
    case X86_INS_UCOMISS: case X86_INS_COMISS: case X86_INS_UCOMISD: case X86_INS_COMISD: {
        char kk = in->id == X86_INS_UCOMISS || in->id == X86_INS_COMISS ? 'f' : 'd';
        E("{ __typeof__(%s) _a = %s, _b = %s; cc_dst = _a != _a || _b != _b ? (F_ZF | F_PF | F_CF) : _a < _b ? F_CF : _a == _b ? F_ZF : 0; cc_op = %d; }",
          xrd(&o[0], kk), xrd(&o[0], kk), xrd(&o[1], kk), 8 * 4 + 2);
        return 1; }
    case X86_INS_CMPSS: case X86_INS_CMPSD: {
        // capstone 5 folds the predicate into the mnemonic (cmpltss) with op_count 2; older: imm third operand
        static const char *pn[] = { "eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord" };
        int pr = -1;
        if (x->op_count == 3) pr = (int)o[2].imm & 7;
        else for (int i = 0; i < 8; i++) { size_t l = strlen(pn[i]); if (!strncmp(m + 3, pn[i], l) && ml == 3 + l + 2) pr = i; }
        if (pr < 0 || x->op_count < 2) return 0;
        static const char *ex[] = { "_a == _b", "_a < _b", "_a <= _b", "_a != _a || _b != _b", "!(_a == _b)", "!(_a < _b)", "!(_a <= _b)", "_a == _a && _b == _b" };
        int xr = xreg(&o[0]); if (xr < 0) return 0;
        E("{ __typeof__(%s) _a = %s, _b = %s; r->xmm[%d].%s[0] = (%s) ? %s : 0; }", xrd(&o[0], k), xrd(&o[0], k), xrd(&o[1], k), xr,
          k == 'f' ? "d" : "q", ex[pr], k == 'f' ? "0xffffffffu" : "~0ull");
        return 1; }
    case X86_INS_ADDPS: case X86_INS_SUBPS: case X86_INS_MULPS: case X86_INS_DIVPS: case X86_INS_MINPS: case X86_INS_MAXPS: {
        const char *f = in->id == X86_INS_ADDPS ? "_a.f[i] + _b.f[i]" : in->id == X86_INS_SUBPS ? "_a.f[i] - _b.f[i]" : in->id == X86_INS_MULPS ? "_a.f[i] * _b.f[i]" :
                        in->id == X86_INS_DIVPS ? "_a.f[i] / _b.f[i]" : in->id == X86_INS_MINPS ? "(_a.f[i] < _b.f[i] ? _a.f[i] : _b.f[i])" : "(_a.f[i] > _b.f[i] ? _a.f[i] : _b.f[i])";
        E("{ X _a = %s, _b = %s; for (int i = 0; i < 4; i++) _a.f[i] = %s; ", xrd128(&o[0]), xrd128(&o[1]), f); xwr128(&o[0], "_a"); E(" }"); return 1; }
    case X86_INS_SHUFPS: {
        int im = (int)o[2].imm;
        E("{ X _a = %s, _b = %s, _r; _r.d[0] = _a.d[%d]; _r.d[1] = _a.d[%d]; _r.d[2] = _b.d[%d]; _r.d[3] = _b.d[%d]; ", xrd128(&o[0]), xrd128(&o[1]), im & 3, (im >> 2) & 3, (im >> 4) & 3, (im >> 6) & 3);
        xwr128(&o[0], "_r"); E(" }"); return 1; }
    case X86_INS_UNPCKLPS: case X86_INS_UNPCKHPS: {
        int h = in->id == X86_INS_UNPCKHPS ? 2 : 0;
        E("{ X _a = %s, _b = %s, _r; _r.d[0] = _a.d[%d]; _r.d[1] = _b.d[%d]; _r.d[2] = _a.d[%d]; _r.d[3] = _b.d[%d]; ", xrd128(&o[0]), xrd128(&o[1]), h, h, h + 1, h + 1);
        xwr128(&o[0], "_r"); E(" }"); return 1; }
    case X86_INS_PREFETCHNTA: case X86_INS_PREFETCHT0: return 1;
    }
    return 0;
}


// ---- x87: r->st[(r->top + i) & 7], 64-bit precision (80-bit fldt/fstpt converted) ----
static int streg(cs_x86_op *o) { return o->type == X86_OP_REG && o->reg >= X86_REG_ST0 && o->reg <= X86_REG_ST7 ? o->reg - X86_REG_ST0 : -1; }
#define ST(i) "r->st[(r->top + " #i ") & 7]"
static const char *fmem_rd(cs_x86_op *o, int integer) {
    static char b[4][200]; static int bi; char *s = b[bi++ & 3];
    if (integer) snprintf(s, 200, o->size == 2 ? "(double)(int16_t)RD16(%s)" : o->size == 4 ? "(double)(int32_t)RD32(%s)" : "(double)(int64_t)RD64(%s)", ea(o));
    else snprintf(s, 200, o->size == 4 ? "(double)RDF(%s)" : o->size == 8 ? "RDD(%s)" : "rt_rd80(%s)", ea(o));
    return s;
}
static int lift_x87(cs_insn *in) {
    cs_x86 *x = &in->detail->x86; cs_x86_op *o = x->operands; int st;
    switch (in->id) {
    case X86_INS_FLD: case X86_INS_FILD:
        if ((st = streg(&o[0])) >= 0) E("{ double _v = r->st[(r->top + %d) & 7]; r->top = (r->top - 1) & 7; r->st[r->top] = _v; }", st);
        else E("{ double _v = %s; r->top = (r->top - 1) & 7; r->st[r->top] = _v; }", fmem_rd(&o[0], in->id == X86_INS_FILD));
        return 1;
    case X86_INS_FLDZ: E("r->top = (r->top - 1) & 7; r->st[r->top] = 0.0;"); return 1;
    case X86_INS_FLD1: E("r->top = (r->top - 1) & 7; r->st[r->top] = 1.0;"); return 1;
    case X86_INS_FST: case X86_INS_FSTP: {
        int pop = in->id == X86_INS_FSTP;
        if ((st = streg(&o[0])) >= 0) E("r->st[(r->top + %d) & 7] = r->st[r->top];", st);
        else if (o[0].size == 4) E("WRF(%s, (float)r->st[r->top]);", ea(&o[0]));
        else if (o[0].size == 8) E("WRD(%s, r->st[r->top]);", ea(&o[0]));
        else E("rt_wr80(%s, r->st[r->top]);", ea(&o[0]));
        if (pop) E(" r->top = (r->top + 1) & 7;");
        return 1; }
    case X86_INS_FISTP: case X86_INS_FIST:
        E("{ int64_t _v = rt_fround(r, r->st[r->top]); ");
        if (o[0].size == 2) E("WR16(%s, (uint16_t)_v);", ea(&o[0]));   // (overflow -> indefinite not modelled)
        else if (o[0].size == 4) E("WR32(%s, (uint32_t)_v);", ea(&o[0]));
        else E("WR64(%s, (uint64_t)_v);", ea(&o[0]));
        if (in->id == X86_INS_FISTP) E(" r->top = (r->top + 1) & 7;");
        E(" }"); return 1;
    case X86_INS_FNSTCW: E("WR16(%s, r->fcw);", ea(&o[0])); return 1;
    case X86_INS_FLDCW: E("r->fcw = RD16(%s);", ea(&o[0])); return 1;
    case X86_INS_FXCH: { int i = x->op_count ? streg(&o[0]) : 1; E("{ double _t = r->st[r->top]; r->st[r->top] = r->st[(r->top + %d) & 7]; r->st[(r->top + %d) & 7] = _t; }", i, i); return 1; }
    case X86_INS_FCHS: E("r->st[r->top] = -r->st[r->top];"); return 1;
    case X86_INS_FABS: E("r->st[r->top] = __builtin_fabs(r->st[r->top]);"); return 1;
    case X86_INS_FADD: case X86_INS_FMUL: case X86_INS_FSUB: case X86_INS_FDIV: case X86_INS_FSUBR: case X86_INS_FDIVR:
    case X86_INS_FMULP: case X86_INS_FSUBP: case X86_INS_FDIVP: case X86_INS_FSUBRP: case X86_INS_FDIVRP:
    case X86_INS_FIADD: case X86_INS_FIMUL: case X86_INS_FISUB: case X86_INS_FIDIV: case X86_INS_FISUBR: case X86_INS_FIDIVR: {
        const char *m = in->mnemonic; int integer = m[1] == 'i';
        const char *base = m + 1 + integer;   // add/mul/sub/subr/div/divr[p]
        char op = base[0] == 'a' ? '+' : base[0] == 'm' ? '*' : base[0] == 's' ? '-' : '/';
        int rev = strncmp(base + 3, "r", 1) == 0, pop = m[strlen(m) - 1] == 'p';
        if (o[0].type == X86_OP_MEM && x->op_count == 1) {   // st0 = st0 op mem
            E("{ double _m = %s; r->st[r->top] = %s; }", fmem_rd(&o[0], integer), rev ? (op == '-' ? "_m - r->st[r->top]" : "_m / r->st[r->top]") :
              op == '+' ? "r->st[r->top] + _m" : op == '*' ? "r->st[r->top] * _m" : op == '-' ? "r->st[r->top] - _m" : "r->st[r->top] / _m");
            return 1;
        }
        // register forms: dst = operand 0, src = operand 1 (capstone gives both; faddp with no ops: st1 += st0, pop)
        int d = x->op_count >= 1 ? streg(&o[0]) : 1, sidx = x->op_count >= 2 ? streg(&o[1]) : 0;
        if (d < 0 || sidx < 0) return 0;
        // Intel semantics: fsub dst, src => dst = dst - src; fsubr => dst = src - dst (AT&T name swap handled by capstone's Intel ids)
        E("{ double *_d = &r->st[(r->top + %d) & 7], _s = r->st[(r->top + %d) & 7]; *_d = %s; }", d, sidx,
          rev ? (op == '-' ? "_s - *_d" : "_s / *_d") : op == '+' ? "*_d + _s" : op == '*' ? "*_d * _s" : op == '-' ? "*_d - _s" : "*_d / _s");
        if (pop) E(" r->top = (r->top + 1) & 7;");
        return 1; }
    }
    return 0;
}

// emit one instruction. Returns 0 on success.
static void lift_insn(Fn *f, cs_insn *in) {
    cs_x86 *x = &in->detail->x86; cs_x86_op *o = x->operands;
    uint32_t next = (uint32_t)in->address + in->size;
    int sz = x->op_count ? o[0].size : 4;
    int c;
    if (x->prefix[0] == X86_PREFIX_LOCK) { fail("lock"); return; }
    if (lift_sse(in) || lift_x87(in)) return;
    switch (in->id) {
    case X86_INS_NOP: return;
    case X86_INS_MOV:
        wr(&o[0], rd(&o[1])); return;
    case X86_INS_MOVZX:
        wr(&o[0], rd(&o[1])); return;   // rd() zero-extends
    case X86_INS_MOVSX: {
        char b[256]; snprintf(b, sizeof b, "(uint32_t)(int32_t)(%s)(%s)", sty(o[1].size), rd(&o[1])); wr(&o[0], b); return; }
    case X86_INS_LEA:
        if (o[1].type != X86_OP_MEM) { fail("lea"); return; }
        wr(&o[0], ea(&o[1])); return;
    case X86_INS_PUSH:
        if (sz != 4) { fail("push16"); return; }
        E("PUSH32(%s);", rd(&o[0])); return;
    case X86_INS_POP:
        if (sz != 4) { fail("pop16"); return; }
        if (o[0].type == X86_OP_REG && o[0].reg == X86_REG_ESP) { E("esp = RD32(esp);"); return; }
        E("{ uint32_t _v = RD32(esp); esp += 4; "); wr(&o[0], "_v"); E(" }"); return;
    case X86_INS_LEAVE:
        E("esp = ebp; ebp = RD32(esp); esp += 4;"); return;
    case X86_INS_ADD: case X86_INS_SUB: case X86_INS_CMP: {
        int sub = in->id != X86_INS_ADD;
        E("{ %s _a = %s, _b = %s, _r = _a %c _b; ", uty(sz), rd(&o[0]), rd(&o[1]), sub ? '-' : '+');
        if (in->id != X86_INS_CMP) wr(&o[0], "_r");
        E(" cc_op = %d; cc_dst = _r; cc_src = _b; }", (sub ? 1 : 0) * 4 + (sz == 1 ? 0 : sz == 2 ? 1 : 2));
        return; }
    case X86_INS_AND: case X86_INS_OR: case X86_INS_XOR: case X86_INS_TEST: {
        char op = in->id == X86_INS_OR ? '|' : in->id == X86_INS_XOR ? '^' : '&';
        if (in->id == X86_INS_XOR && o[0].type == X86_OP_REG && o[1].type == X86_OP_REG && o[0].reg == o[1].reg)
            { wr(&o[0], "0"); E(" cc_op = %d; cc_dst = 0;", CC_LOGIC_OP(sz)); return; }
        E("{ %s _r = %s %c %s; ", uty(sz), rd(&o[0]), op, rd(&o[1]));
        if (in->id != X86_INS_TEST) wr(&o[0], "_r");
        E(" cc_op = %d; cc_dst = _r; }", CC_LOGIC_OP(sz));
        return; }
    case X86_INS_INC: case X86_INS_DEC: {
        int inc = in->id == X86_INS_INC;
        E("{ uint32_t _cf = CF_NOW; %s _r = %s %c 1; ", uty(sz), rd(&o[0]), inc ? '+' : '-');
        wr(&o[0], "_r");
        E(" cc_op = %d; cc_dst = _r; cc_aux = _cf; }", (inc ? 5 : 6) * 4 + (sz == 1 ? 0 : sz == 2 ? 1 : 2));
        return; }
    case X86_INS_JMP: {
        uint32_t t = direct_target(in);
        if (t) {
            if (t >= f->lo && t < f->hi) E("goto L_%x;", t);
            else emit_call_target(t, 0, 1);
            return;
        }
        uint32_t tab; int n = jump_table(f, in, &tab);
        if (n) {
            int p; E("switch (%s) {", full_reg(o[0].mem.index, &p));
            for (int i = 0; i < n; i++) { uint32_t t2; memcpy(&t2, img + tab + 4 * i, 4); E(" case %d: goto L_%x;", i, t2); }
            E(" default: rt_unreachable(r, 0x%xu, \"jump table\"); }", (uint32_t)in->address);
            return;
        }
        for (int k = 0; k < f->npt; k++) if (f->pt[k].jmp == (uint32_t)in->address) {
            PicTab *pt = &f->pt[k]; int p; E("switch (%s) {", full_reg(o[0].reg, &p));
            for (int i = 0; i < pt->n; i++) { int32_t e; memcpy(&e, img + pt->tab + 4 * i, 4); uint32_t t2 = pt->bval + e;
                int dup = 0; for (int j = 0; j < i; j++) { int32_t e2; memcpy(&e2, img + pt->tab + 4 * j, 4); if (e2 == e) dup = 1; }
                if (!dup) E(" case 0x%xu: goto L_%x;", t2, t2); }
            E(" default: rt_unreachable(r, 0x%xu, \"pic jump table\"); }", (uint32_t)in->address);
            return;
        }
        E("{ uint32_t _t = %s; STORER; rt_jump_indirect(r, _t); return; }", rd(&o[0]));
        return; }
    case X86_INS_CALL: {
        uint32_t t = direct_target(in);
        if (t == next) { E("PUSH32(0x%xu);", next); return; }   // PIC: call next; pop reg
        if (t) { emit_call_target(t, next, 0); return; }
        E("CALL_IND(%s, 0x%xu);", rd(&o[0]), next);
        return; }
    case X86_INS_CLD: E("df = 0;"); return;
    case X86_INS_STD: E("df = 1;"); return;
    case X86_INS_NOT: { char b[256]; snprintf(b, sizeof b, "~%s", rd(&o[0])); wr(&o[0], b); return; }
    case X86_INS_NEG:
        E("{ %s _b = %s, _r = -_b; ", uty(sz), rd(&o[0])); wr(&o[0], "_r");
        E(" cc_op = %d; cc_dst = _r; cc_src = _b; }", 1 * 4 + SZI(sz)); return;   // 0 - b: SUB flags
    case X86_INS_ADC: case X86_INS_SBB: {
        int sb = in->id == X86_INS_SBB;
        E("{ uint32_t _c = CF_NOW; %s _a = %s, _b = %s, _r = _a %c _b %c _c; ", uty(sz), rd(&o[0]), rd(&o[1]), sb ? '-' : '+', sb ? '-' : '+');
        wr(&o[0], "_r");
        E(" cc_op = %d; cc_dst = _r; cc_src = _b; cc_aux = _c; }", (sb ? 3 : 2) * 4 + SZI(sz)); return; }
    case X86_INS_CDQ: E("edx = (uint32_t)((int32_t)eax >> 31);"); return;
    case X86_INS_CWDE: E("eax = (uint32_t)(int32_t)(int16_t)eax;"); return;
    case X86_INS_CBW: E("eax = (eax & 0xffff0000u) | (uint16_t)(int16_t)(int8_t)eax;"); return;
    case X86_INS_BSWAP: { char b[256]; snprintf(b, sizeof b, "__builtin_bswap32(%s)", rd(&o[0])); wr(&o[0], b); return; }
    case X86_INS_SHLD: case X86_INS_SHRD: {
        if (sz != 4) { fail("shld/shrd16"); return; }
        const char *cnt = rd(&o[2]);
        E("{ uint32_t _n = (%s) & 31; if (_n) { uint32_t _a = %s, _b = %s, _r, _cf; ", cnt, rd(&o[0]), rd(&o[1]));
        if (in->id == X86_INS_SHLD) E("_r = (_a << _n) | (_b >> (32 - _n)); _cf = (_a >> (32 - _n)) & 1;");
        else E("_r = (_a >> _n) | (_b << (32 - _n)); _cf = (_a >> (_n - 1)) & 1;");
        wr(&o[0], "_r");
        E(" cc_op = %d; cc_dst = _r; cc_src = _cf; cc_aux = ((_r ^ _a) >> 31) & 1; } }", 7 * 4 + 2);
        return; }
    case X86_INS_RDTSC: E("{ uint64_t _t = rt_rdtsc(); eax = (uint32_t)_t; edx = (uint32_t)(_t >> 32); }"); return;
    case X86_INS_EMMS: return;
    case X86_INS_SHL: case X86_INS_SHR: case X86_INS_SAR: case X86_INS_ROL: case X86_INS_ROR: {
        // count: imm, cl, or implicit 1
        const char *cnt = x->op_count > 1 ? rd(&o[1]) : "1";
        int bits = sz * 8; const char *ut = uty(sz), *st = sty(sz);
        E("{ uint32_t _n = (%s) & 31; if (_n) { %s _a = %s, _r; uint32_t _cf, _of; ", cnt, ut, rd(&o[0]));
        switch (in->id) {
        case X86_INS_SHL: E("_r = (%s)((uint32_t)_a << _n); _cf = _n <= %d ? ((uint32_t)_a >> (%d - _n)) & 1 : 0; _of = ((_r >> %d) & 1) ^ _cf;", ut, bits, bits, bits - 1); break;
        case X86_INS_SHR: E("_r = (%s)((uint32_t)_a >> _n); _cf = ((uint32_t)_a >> (_n - 1)) & 1; _of = (_a >> %d) & 1;", ut, bits - 1); break;
        case X86_INS_SAR: E("_r = (%s)((int32_t)(%s)_a >> _n); _cf = ((int32_t)(%s)_a >> (_n - 1)) & 1; _of = 0;", ut, st, st); break;
        case X86_INS_ROL: E("uint32_t _m = _n %% %d; _r = (%s)(((uint32_t)_a << _m) | ((uint32_t)_a >> ((%d - _m) %% %d))); _cf = _r & 1; _of = ((_r >> %d) & 1) ^ _cf;", bits, ut, bits, bits, bits - 1); break;
        case X86_INS_ROR: E("uint32_t _m = _n %% %d; _r = (%s)(((uint32_t)_a >> _m) | ((uint32_t)_a << ((%d - _m) %% %d))); _cf = (_r >> %d) & 1; _of = _cf ^ ((_r >> %d) & 1);", bits, ut, bits, bits, bits - 1, bits - 2); break;
        }
        wr(&o[0], "_r");
        if (in->id == X86_INS_ROL || in->id == X86_INS_ROR)   // rotates only touch CF/OF: materialize as EFL
            E(" cc_aux = (uint32_t)(cc_zf(cc_op, cc_dst) * F_ZF | cc_sf(cc_op, cc_dst) * F_SF | cc_pf(cc_op, cc_dst) * F_PF | _cf * F_CF | _of * F_OF); cc_op = %d; cc_dst = cc_aux; } }", 8 * 4 + 2);
        else E(" cc_op = %d; cc_dst = _r; cc_src = _cf; cc_aux = _of; } }", 7 * 4 + SZI(sz));
        return; }
    case X86_INS_IMUL: {
        // flags: CF=OF=overflow; we model as SHIFT kind with src=aux=overflow and dst=result (ZF/SF undefined)
        if (x->op_count == 1) {
            if (sz != 4) { fail("imul8/16"); return; }
            E("{ int64_t _p = (int64_t)(int32_t)eax * (int32_t)%s; eax = (uint32_t)_p; edx = (uint32_t)(_p >> 32); uint32_t _o = _p != (int32_t)_p; cc_op = %d; cc_dst = eax; cc_src = _o; cc_aux = _o; }", rd(&o[0]), 7 * 4 + 2);
            return;
        }
        if (sz != 4) { fail("imul16"); return; }
        const char *a = rd(&o[x->op_count == 3 ? 1 : 0]), *b = rd(&o[x->op_count == 3 ? 2 : 1]);
        E("{ int64_t _p = (int64_t)(int32_t)%s * (int32_t)%s; uint32_t _o = _p != (int32_t)_p; ", a, b);
        wr(&o[0], "(uint32_t)_p");
        E(" cc_op = %d; cc_dst = (uint32_t)_p; cc_src = _o; cc_aux = _o; }", 7 * 4 + 2);
        return; }
    case X86_INS_MUL:
        if (sz != 4) { fail("mul8/16"); return; }
        E("{ uint64_t _p = (uint64_t)eax * %s; eax = (uint32_t)_p; edx = (uint32_t)(_p >> 32); uint32_t _o = edx != 0; cc_op = %d; cc_dst = eax; cc_src = _o; cc_aux = _o; }", rd(&o[0]), 7 * 4 + 2);
        return;
    case X86_INS_DIV: case X86_INS_IDIV:
        if (sz != 4) { fail("div8/16"); return; }
        if (in->id == X86_INS_DIV)
            E("{ uint64_t _n = ((uint64_t)edx << 32) | eax; uint32_t _d = %s; eax = (uint32_t)(_n / _d); edx = (uint32_t)(_n %% _d); }", rd(&o[0]));
        else
            E("{ int64_t _n = (int64_t)(((uint64_t)edx << 32) | eax); int32_t _d = (int32_t)%s; eax = (uint32_t)(int32_t)(_n / _d); edx = (uint32_t)(int32_t)(_n %% _d); }", rd(&o[0]));
        return;
    case X86_INS_XCHG: {
        E("{ uint32_t _t = %s; ", rd(&o[0])); wr(&o[0], rd(&o[1])); wr(&o[1], "_t"); E(" }"); return; }
    case X86_INS_STOSD: case X86_INS_STOSB: case X86_INS_STOSW: {
        int w = in->id == X86_INS_STOSD ? 4 : in->id == X86_INS_STOSW ? 2 : 1;
        int rep = x->prefix[0] == X86_PREFIX_REP;
        if (rep) E("while (ecx) { ");
        E("%s(edi, %s); edi += df ? -%d : %d; ", w == 4 ? "WR32" : w == 2 ? "WR16" : "WR8", w == 4 ? "eax" : w == 2 ? "(uint16_t)eax" : "(uint8_t)eax", w, w);
        if (rep) E("ecx--; }");
        return; }
    case X86_INS_SCASB: case X86_INS_CMPSB: {
        // repne scasb / repe cmpsb (also bare). Flags from last compare (SUB of bytes)
        int pre = x->prefix[0];
        const char *a = in->id == X86_INS_SCASB ? "(uint8_t)eax" : "RD8(esi)";
        const char *adv = in->id == X86_INS_SCASB ? "edi += df ? -1 : 1;" : "esi += df ? -1 : 1; edi += df ? -1 : 1;";
        if (pre == X86_PREFIX_REPNE || pre == X86_PREFIX_REP) {
            E("while (ecx) { uint8_t _a = %s, _b = RD8(edi), _r = _a - _b; %s ecx--; cc_op = %d; cc_dst = _r; cc_src = _b; if (%s) break; }",
              a, adv, 1 * 4 + 0, pre == X86_PREFIX_REPNE ? "_r == 0" : "_r != 0");
        } else
            E("{ uint8_t _a = %s, _b = RD8(edi), _r = _a - _b; %s cc_op = %d; cc_dst = _r; cc_src = _b; }", a, adv, 1 * 4 + 0);
        return; }
    case X86_INS_RET:
        E("esp += %u; STORER; return;", 4 + (x->op_count ? (uint32_t)o[0].imm : 0));
        return;
    default:
        if ((c = cond_of(in->id)) >= 0) {
            char b[300];
            if (in->mnemonic[0] == 'j') {
                uint32_t t = direct_target(in); if (!t) break;
                if (t >= f->lo && t < f->hi) E("if (COND(%d)) goto L_%x;", c, t);
                else { E("if (COND(%d)) { ", c); emit_call_target(t, 0, 1); E(" }"); }
                return;
            }
            if (in->mnemonic[0] == 's') { snprintf(b, sizeof b, "COND(%d)", c); wr(&o[0], b); return; }
            snprintf(b, sizeof b, "COND(%d) ? %s : %s", c, rd(&o[1]), rd(&o[0])); wr(&o[0], b); return;   // cmov
        }
        break;
    }
    fail(in->mnemonic);
}

// lift [lo,hi) to C. Returns 1 if fully liftable (and appended to out), 0 otherwise.
// find PIC jump table ending at ins[i] (jmp reg); returns 1 and fills *pt
static int pic_table(Fn *f, cs_insn **ins, size_t i, PicTab *pt) {
    if (i < 2 || ins[i]->id != X86_INS_JMP) return 0;
    cs_x86_op *j = &ins[i]->detail->x86.operands[0];
    if (ins[i]->detail->x86.op_count != 1 || j->type != X86_OP_REG) return 0;
    cs_x86 *a = &ins[i - 1]->detail->x86, *m = &ins[i - 2]->detail->x86;
    if (ins[i - 1]->id != X86_INS_ADD || a->operands[0].type != X86_OP_REG || a->operands[0].reg != j->reg || a->operands[1].type != X86_OP_REG) return 0;
    x86_reg B = a->operands[1].reg;
    if (ins[i - 2]->id != X86_INS_MOV || m->operands[0].type != X86_OP_REG || m->operands[0].reg != j->reg || m->operands[1].type != X86_OP_MEM) return 0;
    cs_x86_op *mo = &m->operands[1];
    if (mo->mem.base != B || mo->mem.scale != 4 || mo->mem.index == X86_REG_INVALID || mo->mem.segment != X86_REG_INVALID) return 0;
    // B's value: nearest preceding `call ___i686.get_pc_thunk.<b>` (sets B = return address)
    uint32_t bval = 0;
    for (size_t k = i - 2; k-- > 0;) {
        if (ins[k]->id != X86_INS_CALL) continue;
        uint32_t t = direct_target(ins[k]); int si = t ? sym_find(t) : -1;
        if (si < 0 || sy[si].a != t || !strstr(sy[si].n, "get_pc_thunk.")) continue;
        const char *rn = strstr(sy[si].n, "get_pc_thunk.") + 13;
        x86_reg tr = !strcmp(rn, "bx") ? X86_REG_EBX : !strcmp(rn, "cx") ? X86_REG_ECX : !strcmp(rn, "ax") ? X86_REG_EAX : !strcmp(rn, "dx") ? X86_REG_EDX : X86_REG_INVALID;
        if (tr == B) { bval = (uint32_t)(ins[k]->address + ins[k]->size); break; }
    }
    if (!bval) return 0;
    // bound from `cmp I, imm; ja` within the few preceding instructions
    int n = -1;
    for (size_t k = i - 2; k-- > 0 && k + 8 > i;) {
        cs_x86 *c = &ins[k]->detail->x86;
        if (ins[k]->id == X86_INS_CMP && c->operands[1].type == X86_OP_IMM
            && ins[k + 1]->id == X86_INS_JA) { n = (int)c->operands[1].imm + 1; break; }
    }
    uint32_t tab = bval + (uint32_t)mo->mem.disp;
    if (tab < f->lo || tab >= f->hi) return 0;   // table outside the function: decoding is fine, only targets matter
    if (n < 0) for (n = 0; tab + 4 * n + 4 <= f->hi; n++) { int32_t e; memcpy(&e, img + tab + 4 * n, 4); uint32_t t = bval + e; if (t < f->lo || t >= f->hi) break; }
    for (int k = 0; k < n; k++) { int32_t e; memcpy(&e, img + tab + 4 * k, 4); uint32_t t = bval + e; if (t < f->lo || t >= f->hi) return 0; }
    pt->jmp = (uint32_t)ins[i]->address; pt->bval = bval; pt->tab = tab; pt->n = n;
    return n > 0;
}

// lift [lo,hi) to C. Returns 1 if fully liftable (and appended to out), 0 otherwise.
static int lift_fn(uint32_t lo, uint32_t hi, const char *name, const char **why) {
    Fn f = { lo, hi };
    fail_reason = 0;
    // decode [lo,hi) skipping embedded PIC jump tables; repeat until no new table is found
    static cs_insn *chunks[1000]; static size_t chn[1000]; int nch = 0, gap = 0; cs_insn **ins = 0; size_t n = 0;
    for (;;) {
        for (int c = 0; c < nch; c++) cs_free(chunks[c], chn[c]);
        nch = 0; n = 0; free(ins); ins = 0;
        uint32_t a = lo; gap = 0;
        while (a < hi) {
            uint32_t e = hi, skip = hi;   // next data range at/after a
            for (int k = 0; k < f.npt; k++) { uint32_t ts = f.pt[k].tab, te = ts + 4 * f.pt[k].n; if (te > a && ts < e) { e = ts > a ? ts : a; skip = te; } }
            uint32_t resume = skip;
            if (e > a) {
                cs_insn *c; size_t cn = cs_disasm(cs, img + a, e - a, a, 0, &c);
                uint32_t end = cn ? (uint32_t)(c[cn - 1].address + c[cn - 1].size) : a;
                for (uint32_t b = end; b < e; b++) if (img[b] && img[b] != 0x90) { gap = 1; resume = b + 1; break; }
                if (cn) {
                    if (nch == 1000) { cs_free(c, cn); for (int k = 0; k < nch; k++) cs_free(chunks[k], chn[k]); free(ins); *why = "too many chunks"; return 0; }
                    chunks[nch] = c; chn[nch++] = cn;
                    ins = realloc(ins, (n + cn) * sizeof *ins); for (size_t k = 0; k < cn; k++) ins[n++] = &c[k];
                }
            }
            if (resume >= hi) break;
            a = resume;
        }
        int added = 0;
        for (size_t i = 0; i < n; i++) {
            PicTab pt;
            if (pic_table(&f, ins, i, &pt)) {
                int k; for (k = 0; k < f.npt; k++) if (f.pt[k].jmp == pt.jmp) break;
                if (k == f.npt && f.npt < 64) { f.pt[f.npt++] = pt; added = 1; }
            }
        }
        if (!added) break;
    }
    if (gap) { for (int c = 0; c < nch; c++) cs_free(chunks[c], chn[c]); free(ins); *why = "decode gap"; return 0; }
    if (!n) { *why = "decode"; return 0; }
    // pass 1: labels
    for (size_t i = 0; i < n; i++) {
        cs_insn *in = ins[i];
        if (in->id == X86_INS_JMP || cond_of(in->id) >= 0) {
            uint32_t t = direct_target(in);
            if (t >= lo && t < hi) add_label(&f, t);
            uint32_t tab; int k = in->id == X86_INS_JMP && !t ? jump_table(&f, in, &tab) : 0;
            for (int j = 0; j < k; j++) { uint32_t t2; memcpy(&t2, img + tab + 4 * j, 4); add_label(&f, t2); }
        }
    }
    for (int k = 0; k < f.npt; k++) for (int j = 0; j < f.pt[k].n; j++) { int32_t e; memcpy(&e, img + f.pt[k].tab + 4 * j, 4); add_label(&f, f.pt[k].bval + e); }
    // pass 2: code
    size_t mark = outn;
    E("// %s\nvoid f_%08x(R *r) {\n  uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi; int cc_op = 0, df = 0; uint32_t cc_dst = 0, cc_src = 0, cc_aux = 0;\n  LOADR;\n", name, lo);
    int labels_found = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t a = (uint32_t)ins[i]->address;
        if (is_label(&f, a)) { E("L_%x:", a); labels_found++; }
        E("  ");
        lift_insn(&f, ins[i]);
        E("  // %x: %s %s\n", a, ins[i]->mnemonic, ins[i]->op_str);
        if (fail_reason) break;
    }
    if (!fail_reason && labels_found != f.nl) fail("branch into instruction");
    E("  rt_unreachable(r, 0x%xu, \"fell off end\");\n}\n\n", hi);
    for (int c = 0; c < nch; c++) cs_free(chunks[c], chn[c]);
    free(ins); free(f.labels);
    if (fail_reason) { outn = mark; out[outn] = 0; *why = fail_reason; return 0; }
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: lift <macho> [-o out.c] [-f sym|addr]... [-stats N]\n"); return 1; }
    load(argv[1]);
    const char *outp = 0; const char *only[256]; int nonly = 0, stats = 0;
    static char *excl[1024]; int nexcl = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-o")) outp = argv[++i];
        else if (!strcmp(argv[i], "-f")) only[nonly++] = argv[++i];
        else if (!strcmp(argv[i], "-stats")) stats = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-x")) {   // file with guest symbols that must not be lifted (host-hooked functions)
            FILE *xf = fopen(argv[++i], "r"); char ln[1024];
            if (!xf) { perror(argv[i]); return 1; }
            while (fgets(ln, sizeof ln, xf)) { ln[strcspn(ln, "\r\n")] = 0; if (*ln && nexcl < 1024) excl[nexcl++] = strdup(ln); }
            fclose(xf);
        }
    }
    called = calloc(1, text_hi - text_lo); lifted = calloc(1, text_hi - text_lo);
    cs_open(CS_ARCH_X86, CS_MODE_32, &cs); cs_option(cs, CS_OPT_DETAIL, CS_OPT_ON);
    E("// generated by recomp/lift — do not edit\n#include \"rt.h\"\n\n");
    size_t hdr = outn;
    // collect unique function starts in __text
    int nf = 0, ok = 0; struct { const char *why; int n; } bl[512]; int nbl = 0;
    char *fwd = 0; size_t fwdn = 0; FILE *fw = open_memstream(&fwd, &fwdn);
    for (int i = 0; i < ns; i++) {
        uint32_t a = sy[i].a;
        if (sy[i].stub || code_sec(a) < 0 || (i > 0 && sy[i - 1].a == a)) continue;
        if (nonly) {
            int hit = 0; for (int k = 0; k < nonly; k++) if (!strcmp(only[k], sy[i].n) || strtoul(only[k], 0, 0) == a) hit = 1;
            if (!hit) continue;
        }
        nf++;
        const char *why = 0;
        int ex = 0; for (int k = 0; k < nexcl; k++) if (!strcmp(excl[k], sy[i].n)) ex = 1;
        if (ex) why = "excluded (host hook)";
        else if (lift_fn(a, func_end(a), sy[i].n, &why)) { ok++; lifted[a - text_lo] = 1; }
        else {
            if (nonly) fprintf(stderr, "%s: not liftable: %s\n", sy[i].n, why);
            int k; for (k = 0; k < nbl; k++) if (!strcmp(bl[k].why, why)) break;
            if (k == nbl && nbl < 512) { bl[nbl].why = why; bl[nbl].n = 0; nbl++; }
            if (k < nbl) bl[k].n++;
        }
    }
    // prototypes; called-but-not-lifted functions get a fallback stub (runs the guest code under Unicorn)
    for (uint32_t a = text_lo; a < text_hi; a++) if (lifted[a - text_lo] || called[a - text_lo]) fprintf(fw, "void f_%08x(R *r);\n", a);
    fprintf(fw, "\n");
    fclose(fw);
    fprintf(stderr, "lifted %d / %d functions\n", ok, nf);
    if (stats) {
        for (int i = 0; i < nbl; i++) for (int j = i + 1; j < nbl; j++) if (bl[j].n > bl[i].n) { __typeof__(bl[0]) t = bl[i]; bl[i] = bl[j]; bl[j] = t; }
        for (int i = 0; i < nbl && i < stats; i++) fprintf(stderr, "  %6d  %s\n", bl[i].n, bl[i].why);
    }
    if (outp) {   // outp is a directory: lifted.h (prototypes), fn_NN.c (chunks of ~250 functions), imports.c
        char path[1024];
        snprintf(path, sizeof path, "%s/lifted.h", outp); FILE *o = fopen(path, "w");
        if (!o) { perror(path); return 1; }
        fprintf(o, "// generated by recomp/lift — do not edit\n#pragma once\n#include \"../rt.h\"\n"); fwrite(fwd, 1, fwdn, o); fclose(o);
        // split function bodies at "// " header lines (each function starts with a comment line at column 0)
        char *p = out + hdr, *end = out + outn; int chunk = 0;
        while (p < end) {
            char *q = p; int k = 0;
            while (q < end) { char *nx = strstr(q + 1, "\n// "); if (!nx) { q = end; break; } q = nx + 1; if (++k == 250) break; }
            snprintf(path, sizeof path, "%s/fn_%02d.c", outp, chunk++); o = fopen(path, "w");
            fprintf(o, "#include \"lifted.h\"\n#pragma clang diagnostic ignored \"-Wunused\"\n\n"); fwrite(p, 1, q - p, o); fclose(o);
            p = q;
        }
        snprintf(path, sizeof path, "%s/imports.c", outp); o = fopen(path, "w");
        fprintf(o, "#include \"lifted.h\"\n");
        for (uint32_t a = text_lo; a < text_hi; a++) if (called[a - text_lo] && !lifted[a - text_lo]) fprintf(o, "void f_%08x(R *r) { rt_fallback(r, 0x%xu); }\n", a, a);
        fprintf(o, "const char *const lifted_imports[] = {\n"); for (int i = 0; i < nimps; i++) fprintf(o, "  \"%s\",\n", imps[i]); fprintf(o, "  0 };\n");
        // address -> lifted function (sorted), for indirect calls and for enabling lifted code
        fprintf(o, "const LiftedEnt lifted_table[] = {\n");
        int nt = 0; for (uint32_t a = text_lo; a < text_hi; a++) if (lifted[a - text_lo]) { fprintf(o, "  {0x%xu, f_%08x},\n", a, a); nt++; }
        fprintf(o, "};\nconst int lifted_count = %d;\n", nt);
        fclose(o);
        fprintf(stderr, "wrote %d chunks to %s\n", chunk, outp);
    }
    return 0;
}
