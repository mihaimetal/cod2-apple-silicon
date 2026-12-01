// cod2 native arm64 runner — Mach-O i386 loader + Unicorn execution core
#include "emu.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdarg.h>
#include <pthread.h>
#include <mach-o/loader.h>
#include <mach-o/fat.h>
#include <mach-o/nlist.h>
#include <mach-o/reloc.h>
#include <libkern/OSByteOrder.h>

uint8_t *G;
__thread Cpu *cur_cpu;
int g_trace;

// ---------------------------------------------------------------------------
// guest heap
// ---------------------------------------------------------------------------
typedef void *mspace;
mspace create_mspace_with_base(void *base, size_t capacity, int locked);
void *mspace_malloc(mspace msp, size_t bytes);
void *mspace_calloc(mspace msp, size_t n, size_t elem_size);
void *mspace_realloc(mspace msp, void *mem, size_t newsize);
void *mspace_memalign(mspace msp, size_t alignment, size_t bytes);
void mspace_free(mspace msp, void *mem);
static mspace heap;

uint32_t gmalloc(uint32_t n) {
    void *p = mspace_malloc(heap, n ? n : 1);
    if (!p) { LOG("guest heap exhausted (%u bytes)\n", n); abort(); }
    return H2G(p);
}
uint32_t gcalloc(uint32_t n, uint32_t m) { return H2G(mspace_calloc(heap, n, m ? m : 1)); }
uint32_t grealloc(uint32_t p, uint32_t n) {
    if (!p) return gmalloc(n);
    return H2G(mspace_realloc(heap, GP(p), n ? n : 1));
}
void gfree(uint32_t p) { if (p) mspace_free(heap, GP(p)); }
uint32_t gstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    uint32_t g = gmalloc((uint32_t)n);
    memcpy(GP(g), s, n);
    return g;
}
static uint32_t data_top = GUEST_DATA;
static pthread_mutex_t data_lock = PTHREAD_MUTEX_INITIALIZER;
uint32_t gdata_alloc(uint32_t n, uint32_t align) {
    pthread_mutex_lock(&data_lock);
    if (!align) align = 4;
    data_top = (data_top + align - 1) & ~(align - 1);
    uint32_t r = data_top;
    data_top += n;
    if (data_top > GUEST_DATA + GUEST_DATA_SZ) { LOG("guest data area exhausted\n"); abort(); }
    pthread_mutex_unlock(&data_lock);
    memset(GP(r), 0, n);
    return r;
}

// ---------------------------------------------------------------------------
// handles
// ---------------------------------------------------------------------------
#define MAX_HANDLES (GUEST_HANDLES_SZ / 16)
static struct { void *p; int type; } *htab;
static uint32_t hnext = 1;
static uint32_t hfree_list[65536];
static int hfree_n;
static pthread_mutex_t hlock = PTHREAD_MUTEX_INITIALIZER;
uint32_t handle_new(void *host, int type) {
    pthread_mutex_lock(&hlock);
    uint32_t i = hfree_n ? hfree_list[--hfree_n] : hnext++;
    if (i >= MAX_HANDLES) { LOG("out of handles\n"); abort(); }
    htab[i].p = host;
    htab[i].type = type;
    pthread_mutex_unlock(&hlock);
    return GUEST_HANDLES + i * 16;
}
void *handle_get(uint32_t h, int type) {
    if (h < GUEST_HANDLES || h >= GUEST_HANDLES + GUEST_HANDLES_SZ) return NULL;
    uint32_t i = (h - GUEST_HANDLES) / 16;
    if (type && htab[i].type != type) return NULL;
    return htab[i].p;
}
void handle_free(uint32_t h) {
    if (h < GUEST_HANDLES || h >= GUEST_HANDLES + GUEST_HANDLES_SZ) return;
    pthread_mutex_lock(&hlock);
    uint32_t i = (h - GUEST_HANDLES) / 16;
    htab[i].p = NULL;
    htab[i].type = 0;
    if (hfree_n < 65536) hfree_list[hfree_n++] = i;
    pthread_mutex_unlock(&hlock);
}

// ---------------------------------------------------------------------------
// import registry
// ---------------------------------------------------------------------------
typedef struct { const char *sym; import_fn fn; int flags; uint32_t (*make)(void); uint32_t made; } RegEntry;
static RegEntry *reg;
static int nreg, capreg;
static void reg_add(RegEntry e) {
    if (nreg == capreg) { capreg = capreg ? capreg * 2 : 1024; reg = realloc(reg, capreg * sizeof *reg); }
    reg[nreg++] = e;
}
void reg_import(const char *sym, import_fn fn, int flags) { reg_add((RegEntry){sym, fn, flags, NULL, 0}); }
void reg_data(const char *sym, uint32_t (*make)(void)) { reg_add((RegEntry){sym, NULL, 0, make, 0}); }
static uint32_t reg_data_addr(RegEntry *r) {
    if (!r->made) r->made = r->make();
    return r->made;
}
static RegEntry *reg_find(const char *sym) {
    for (int i = 0; i < nreg; i++) if (!strcmp(reg[i].sym, sym)) return &reg[i];
    return NULL;
}

// guest address of a registered imported data object (0 if none)
uint32_t data_addr(const char *sym) {
    RegEntry *r = reg_find(sym);
    return r && r->make ? reg_data_addr(r) : 0;
}

typedef struct { const char *name; import_fn fn; int flags; uint32_t thunk; uint32_t calls; } Import;
static Import imports[2048];
static int nimports;

static int import_id(const char *name) {
    for (int i = 0; i < nimports; i++) if (!strcmp(imports[i].name, name)) return i;
    RegEntry *r = reg_find(name);
    Import *im = &imports[nimports];
    im->name = name;
    im->fn = r ? r->fn : NULL;
    im->flags = r ? r->flags : 0;
    // build the thunk
    uint32_t t = GUEST_THUNKS + nimports * 16;
    uint8_t *p = GP(t);
    *p++ = 0xB8; memcpy(p, &(uint32_t){nimports}, 4); p += 4;     // mov eax, id
    *p++ = 0xCD; *p++ = 0x80;                                       // int 0x80
    if (im->flags & IMP_FPRET) { *p++ = 0xDD; *p++ = 0x44; *p++ = 0x24; *p++ = 0xF0; } // fld qword [esp-16]
    if (im->flags & IMP_SRET) { *p++ = 0xC2; *p++ = 0x04; *p++ = 0x00; }  // ret 4
    else *p++ = 0xC3;                                                // ret
    im->thunk = t;
    return nimports++;
}

// profiling: snapshot call counters / write per-frame deltas sorted by count
int import_count(void) { return nimports; }
void import_snapshot(uint32_t *out) { for (int i = 0; i < nimports; i++) out[i] = imports[i].calls; }
void import_report(FILE *f, const uint32_t *snap, int frames) {
    static int idx[2048]; int n = 0; uint64_t tot = 0;
    for (int i = 0; i < nimports; i++) if (imports[i].calls != snap[i]) { idx[n++] = i; tot += imports[i].calls - snap[i]; }
    for (int a = 1; a < n; a++) for (int b = a; b > 0 && imports[idx[b]].calls - snap[idx[b]] > imports[idx[b-1]].calls - snap[idx[b-1]]; b--) { int t = idx[b]; idx[b] = idx[b-1]; idx[b-1] = t; }
    fprintf(f, "import calls: total %llu, %.1f per frame (%d frames)\n", (unsigned long long)tot, frames ? (double)tot / frames : 0, frames);
    for (int k = 0; k < n; k++) { uint32_t d = imports[idx[k]].calls - snap[idx[k]]; fprintf(f, "%10u %9.1f/frame  %s\n", d, frames ? (double)d / frames : 0, imports[idx[k]].name); }
}

uint32_t import_thunk(const char *sym) { return imports[import_id(strdup(sym))].thunk; }
int import_lookup(const char *sym) { return import_id(strdup(sym)); }

// run import `id` as if called from guest code with c->esp at the return address; returns its IMP_* flags
int import_invoke(Cpu *c, int id) {
    Import *im = &imports[id];
    c->eax = 0; c->edx = 0; c->fret = 0; c->regs_dirty = 0;
    im->calls++;
    if (im->fn) im->fn(c);
    else if (im->calls <= 3) {
        uint32_t off; const char *caller = sym_name(rd32(c->esp), &off);
        LOG("[unimpl] %s(%x, %x, %x, %x) from %s+0x%x (lifted)\n", im->name, rd32(c->esp + 4), rd32(c->esp + 8), rd32(c->esp + 12), rd32(c->esp + 16), caller, off);
        if (getenv("COD2_STRICT")) emu_fatal(c, "unimplemented import %s", im->name);
    }
    return im->flags;
}

// entry thunks for lifted (recompiled) functions: 'int 0x82; ret; fld qword [esp-16]; ret'
static lifted_entry_fn lifted_entry;
static uint32_t nlthunks;
void emu_set_lifted_entry(lifted_entry_fn fn) { lifted_entry = fn; }
uint32_t emu_lifted_thunk(uint32_t idx) {
    uint32_t t = GUEST_LTHUNKS + idx * 8;
    if (idx >= GUEST_LTHUNKS_SZ / 8) return 0;
    static const uint8_t code[8] = { 0xCD, 0x82, 0xC3, 0xDD, 0x44, 0x24, 0xF0, 0xC3 };
    memcpy(GP(t), code, 8);
    if (idx >= nlthunks) nlthunks = idx + 1;
    return t;
}

// ---------------------------------------------------------------------------
// symbols of the game binary
// ---------------------------------------------------------------------------
typedef struct { uint32_t addr; const char *name; } Sym;
static Sym *syms;
static int nsyms;
static int sym_cmp(const void *a, const void *b) {
    const Sym *x = a, *y = b;
    return x->addr < y->addr ? -1 : x->addr > y->addr;
}
const char *sym_name(uint32_t addr, uint32_t *off) {
    if (addr >= GUEST_THUNKS && addr < GUEST_THUNKS + GUEST_THUNKS_SZ) {
        uint32_t id = (addr - GUEST_THUNKS) / 16;
        if (off) *off = (addr - GUEST_THUNKS) % 16;
        return id < (uint32_t)nimports ? imports[id].name : "?thunk";
    }
    int lo = 0, hi = nsyms - 1, best = -1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (syms[m].addr <= addr) { best = m; lo = m + 1; } else hi = m - 1;
    }
    if (best < 0) { if (off) *off = addr; return "?"; }
    if (off) *off = addr - syms[best].addr;
    return syms[best].name;
}
uint32_t sym_addr(const char *name) {
    for (int i = 0; i < nsyms; i++) if (!strcmp(syms[i].name, name)) return syms[i].addr;
    return 0;
}

// ---------------------------------------------------------------------------
// loader
// ---------------------------------------------------------------------------
uint32_t g_cfstring_lo, g_cfstring_hi;
uint32_t g_modinit, g_modinit_n;

// executable guest ranges (page aligned); everything else is mapped RW so Unicorn keeps stores on its fast path
// (a page mapped with EXEC sets addr_code in its TLB entry, and notdirty_write then never clears TLB_NOTDIRTY)
static struct { uint32_t lo, hi; } exec_rng[16];
static int nexec;
static void add_exec(uint32_t lo, uint32_t hi) { exec_rng[nexec].lo = lo & ~0xfffu; exec_rng[nexec].hi = (hi + 0xfff) & ~0xfffu; nexec++; }

static void load_macho(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { perror(path); exit(1); }
    struct stat st; fstat(fd, &st);
    uint8_t *file = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    uint8_t *mh = file;
    struct fat_header *fh = (void *)file;
    if (OSSwapBigToHostInt32(fh->magic) == FAT_MAGIC) {
        uint32_t n = OSSwapBigToHostInt32(fh->nfat_arch);
        struct fat_arch *fa = (void *)(fh + 1);
        mh = NULL;
        for (uint32_t i = 0; i < n; i++)
            if (OSSwapBigToHostInt32(fa[i].cputype) == CPU_TYPE_I386) mh = file + OSSwapBigToHostInt32(fa[i].offset);
        if (!mh) { LOG("no i386 slice\n"); exit(1); }
    }
    struct mach_header *h = (void *)mh;
    if (h->magic != MH_MAGIC || h->cputype != CPU_TYPE_I386) { LOG("not an i386 mach-o\n"); exit(1); }

    struct symtab_command *symtab = NULL;
    struct dysymtab_command *dysym = NULL;
    struct section *ptr_sects[16]; int nptr = 0;
    uint8_t *lc = (uint8_t *)(h + 1);
    for (uint32_t i = 0; i < h->ncmds; i++) {
        struct load_command *l = (void *)lc;
        if (l->cmd == LC_SEGMENT) {
            struct segment_command *sg = (void *)l;
            if (sg->vmsize && strcmp(sg->segname, "__PAGEZERO") && strcmp(sg->segname, "__LINKEDIT")) {
                if (sg->filesize) memcpy(GP(sg->vmaddr), mh + sg->fileoff, sg->filesize);
                if (sg->initprot & VM_PROT_EXECUTE) add_exec(sg->vmaddr, sg->vmaddr + sg->vmsize);
            }
            struct section *s = (void *)(sg + 1);
            for (uint32_t k = 0; k < sg->nsects; k++, s++) {
                uint32_t type = s->flags & SECTION_TYPE;
                if (type == S_SYMBOL_STUBS || type == S_NON_LAZY_SYMBOL_POINTERS || type == S_LAZY_SYMBOL_POINTERS)
                    ptr_sects[nptr++] = s;
                if (!strcmp(s->sectname, "__cfstring")) { g_cfstring_lo = s->addr; g_cfstring_hi = s->addr + s->size; }
                if (!strcmp(s->sectname, "__mod_init_func")) { g_modinit = s->addr; g_modinit_n = s->size / 4; }
            }
        } else if (l->cmd == LC_SYMTAB) symtab = (void *)l;
        else if (l->cmd == LC_DYSYMTAB) dysym = (void *)l;
        lc += l->cmdsize;
    }
    if (!symtab || !dysym) { LOG("missing symtab\n"); exit(1); }
    struct nlist *nl = (void *)(mh + symtab->symoff);
    const char *strs = (const char *)mh + symtab->stroff;

    // defined symbols for backtraces
    syms = calloc(symtab->nsyms, sizeof *syms);
    for (uint32_t i = 0; i < symtab->nsyms; i++) {
        if ((nl[i].n_type & N_STAB) || (nl[i].n_type & N_TYPE) != N_SECT) continue;
        syms[nsyms].addr = nl[i].n_value;
        syms[nsyms].name = strdup(strs + nl[i].n_un.n_strx);
        nsyms++;
    }
    qsort(syms, nsyms, sizeof *syms, sym_cmp);

    // bind imports
    uint32_t *ind = (void *)(mh + dysym->indirectsymoff);
    int nfunc = 0, ndata = 0, nlocal = 0;
    for (int si = 0; si < nptr; si++) {
        struct section *s = ptr_sects[si];
        uint32_t type = s->flags & SECTION_TYPE;
        uint32_t esz = type == S_SYMBOL_STUBS ? s->reserved2 : 4;
        uint32_t n = s->size / esz;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t idx = ind[s->reserved1 + k];
            if (idx & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS)) continue;
            const char *name = strdup(strs + nl[idx].n_un.n_strx);
            uint32_t slot = s->addr + k * esz;
            if ((nl[idx].n_type & N_TYPE) == N_SECT) {   // defined in the binary itself
                uint32_t v = nl[idx].n_value;
                if (type == S_SYMBOL_STUBS) {
                    if (esz != 5) continue;
                    int32_t rel = (int32_t)(v - (slot + 5));
                    wr8(slot, 0xE9); memcpy(GP(slot + 1), &rel, 4);
                } else wr32(slot, v);
                nlocal++;
                continue;
            }
            if (type == S_SYMBOL_STUBS) {
                if (esz != 5) continue;  // PIC stubs jump through lazy pointers, bound separately
                int id = import_id(name);
                uint8_t *p = GP(slot);
                p[0] = 0xE9;                                    // jmp rel32
                int32_t rel = (int32_t)(imports[id].thunk - (slot + 5));
                memcpy(p + 1, &rel, 4);
                nfunc++;
            } else {
                RegEntry *r = reg_find(name);
                if (r && r->make) {
                    wr32(slot, reg_data_addr(r));
                    ndata++;
                } else {
                    // either a function pointer or an unknown data object
                    int id = import_id(name);
                    wr32(slot, imports[id].thunk);
                    nfunc++;
                }
            }
        }
    }
    // external relocations: data words that hold (addend + address of an imported symbol)
    struct relocation_info *xr = (void *)(mh + dysym->extreloff);
    int nxr = 0;
    for (uint32_t i = 0; i < dysym->nextrel; i++) {
        struct relocation_info *r = &xr[i];
        if (!r->r_extern || r->r_pcrel || r->r_length != 2 || r->r_type != GENERIC_RELOC_VANILLA) {
            LOG("[loader] unsupported external reloc at %08x\n", r->r_address); exit(1);
        }
        const char *name = strs + nl[r->r_symbolnum].n_un.n_strx;
        RegEntry *re = reg_find(name);
        uint32_t target;
        if (re && re->make) target = reg_data_addr(re);
        else {
            int id = import_id(strdup(name));
            target = imports[id].thunk;
            if (!imports[id].fn) LOG("[loader] extrel to unimplemented %s\n", name);
        }
        uint32_t a = (uint32_t)r->r_address;
        wr32(a, rd32(a) + target);
        nxr++;
    }
    LOG("[loader] applied %d external relocations\n", nxr);
    LOG("[loader] %d symbols, %d import slots (%d data, %d bound locally), %d unique imports\n", nsyms, nfunc + ndata + nlocal, ndata, nlocal, nimports);
    int unimpl = 0;
    for (int i = 0; i < nimports; i++) if (!imports[i].fn) unimpl++;
    LOG("[loader] %d imports have no implementation yet\n", unimpl);
    if (getenv("COD2_LIST_UNIMPL"))
        for (int i = 0; i < nimports; i++) if (!imports[i].fn) LOG("  unimpl: %s\n", imports[i].name);
}

// ---------------------------------------------------------------------------
// CPU / hooks
// ---------------------------------------------------------------------------
static uint32_t reg32(uc_engine *uc, int r) { uint32_t v = 0; uc_reg_read(uc, r, &v); return v; }

void guest_backtrace(Cpu *c, const char *why) {
    uint32_t off;
    LOG("==== %s ====\n", why);
    uint32_t ebp = c->gbp, eip = rd32(c->gsp);
    if (c->uc) {
        eip = reg32(c->uc, UC_X86_REG_EIP); ebp = reg32(c->uc, UC_X86_REG_EBP);
        LOG("eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x ebp=%08x esp=%08x (Unicorn)\n",
            reg32(c->uc, UC_X86_REG_EAX), reg32(c->uc, UC_X86_REG_EBX), reg32(c->uc, UC_X86_REG_ECX),
            reg32(c->uc, UC_X86_REG_EDX), reg32(c->uc, UC_X86_REG_ESI), reg32(c->uc, UC_X86_REG_EDI), ebp, reg32(c->uc, UC_X86_REG_ESP));
    } else LOG("last import entry: esp=%08x ebp=%08x\n", c->gsp, c->gbp);
    const char *n = sym_name(eip, &off);
    LOG("  #0 %08x %s+0x%x\n", eip, n, off);
    for (int i = 1; i < 40 && ebp && ebp < 0xFFFFFFF0u && ebp >= 0x1000; i++) {
        uint32_t ret = rd32(ebp + 4);
        n = sym_name(ret, &off);
        LOG("  #%d %08x %s+0x%x\n", i, ret, n, off);
        uint32_t next = rd32(ebp);
        if (next <= ebp) break;
        ebp = next;
    }
}

void emu_fatal(Cpu *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    char buf[1024]; vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (c) guest_backtrace(c, buf); else LOG("FATAL: %s\n", buf);
    fflush(stderr);
    _exit(3);
}

static void hook_intr(uc_engine *uc, uint32_t intno, void *ud) {
    Cpu *c = ud;
    if (intno == 0x82 && lifted_entry) {
        uint32_t eip = reg32(uc, UC_X86_REG_EIP);   // after 'int 0x82'
        lifted_entry(c, (eip - 2 - GUEST_LTHUNKS) / 8, eip);
        return;
    }
    if (intno != 0x80) emu_fatal(c, "unexpected interrupt 0x%x", intno);
    uint32_t id = reg32(uc, UC_X86_REG_EAX);
    if (id >= (uint32_t)nimports) emu_fatal(c, "bad import id %u", id);
    Import *im = &imports[id];
    uint32_t esp = reg32(uc, UC_X86_REG_ESP);
    c->esp = esp; c->gsp = esp; c->gbp = reg32(uc, UC_X86_REG_EBP);
    c->eax = 0; c->edx = 0; c->fret = 0; c->regs_dirty = 0;
    im->calls++;
    if (g_trace && !(im->flags & IMP_QUIET)) {
        uint32_t off; const char *caller = sym_name(rd32(esp), &off);
        LOG("[t%d] %s(%x, %x, %x, %x) from %s+0x%x\n", c->tid, im->name, rd32(esp + 4), rd32(esp + 8), rd32(esp + 12), rd32(esp + 16), caller, off);
    }
    if (im->fn) im->fn(c);
    else if (im->calls <= 3) {
        uint32_t off; const char *caller = sym_name(rd32(esp), &off);
        LOG("[unimpl] %s(%x, %x, %x, %x) from %s+0x%x\n", im->name, rd32(esp + 4), rd32(esp + 8), rd32(esp + 12), rd32(esp + 16), caller, off);
        if (getenv("COD2_STRICT")) emu_fatal(c, "unimplemented import %s", im->name);
    }
    if (!c->regs_dirty) {
        uc_reg_write(uc, UC_X86_REG_EAX, &c->eax);
        uc_reg_write(uc, UC_X86_REG_EDX, &c->edx);
        if (im->flags & IMP_FPRET) wrd(esp - 16, c->fret);
    }
}

static bool hook_badmem(uc_engine *uc, uc_mem_type type, uint64_t addr, int size, int64_t value, void *ud) {
    Cpu *c = ud;
    emu_fatal(c, "invalid memory %s at 0x%llx (size %d)", type == UC_MEM_WRITE_UNMAPPED ? "write" : type == UC_MEM_FETCH_UNMAPPED ? "fetch" : "read",
              (unsigned long long)addr, size);
}
static bool hook_badinsn(uc_engine *uc, void *ud) {
    Cpu *c = ud;
    uint32_t eip = reg32(uc, UC_X86_REG_EIP);
    uint8_t *b = GP(eip);
    emu_fatal(c, "invalid instruction at %08x: %02x %02x %02x %02x", eip, b[0], b[1], b[2], b[3]);
}

static int next_tid;
Cpu *cpu_new(uint32_t stack_lo, uint32_t stack_hi) {
    Cpu *c = calloc(1, sizeof *c);
    c->stack_lo = stack_lo; c->stack_hi = stack_hi;
    c->tid = __atomic_fetch_add(&next_tid, 1, __ATOMIC_SEQ_CST);
    c->errno_addr = gdata_alloc(4, 4);
    c->gsp = stack_hi - 64;
    return c;
}

// log each distinct guest address that had to run under Unicorn (first 64)
void emu_note_fallback(uint32_t fn, const char *why) {
    static uint32_t seen[64]; static int n;
    for (int i = 0; i < n; i++) if (seen[i] == fn) return;
    if (n < 64) seen[n++] = fn;
    uint32_t off; const char *s = sym_name(fn, &off);
    LOG("[emu] Unicorn fallback (%s): %08x %s+0x%x\n", why, fn, s ? s : "?", off);
}

uc_engine *cpu_uc(Cpu *c) {
    if (c->uc) return c->uc;
    static int nuc;
#ifdef NO_UNICORN
    (void)nuc;
    emu_fatal(c, "guest code needs Unicorn, but this is a NO_UNICORN build (see the fallback line above)");
#endif
    LOG("[emu] Unicorn engine #%d created (thread %d)\n", ++nuc, c->tid);
    uc_err e = uc_open(UC_ARCH_X86, UC_MODE_32, &c->uc);
    if (e) { LOG("uc_open: %s\n", uc_strerror(e)); abort(); }
    uint64_t at = 0x1000, end = 0xFFFFF000ull;
    for (int i = 0; i <= nexec; i++) {        // RW gaps between the sorted exec ranges, RWX ranges themselves
        uint64_t lo = i < nexec ? exec_rng[i].lo : end, hi = i < nexec ? exec_rng[i].hi : end;
        if (lo > at) e = uc_mem_map_ptr(c->uc, at, lo - at, UC_PROT_READ | UC_PROT_WRITE, G + at);
        else e = UC_ERR_OK;
        if (!e && hi > lo) e = uc_mem_map_ptr(c->uc, lo, hi - lo, UC_PROT_ALL, G + lo);
        if (e) { LOG("uc_mem_map_ptr: %s\n", uc_strerror(e)); abort(); }
        if (hi > at) at = hi;
    }
    uc_hook hh;
    uc_hook_add(c->uc, &hh, UC_HOOK_INTR, hook_intr, c, 1, 0);
    uc_hook_add(c->uc, &hh, UC_HOOK_MEM_UNMAPPED, hook_badmem, c, 1, 0);
    uc_hook_add(c->uc, &hh, UC_HOOK_INSN_INVALID, hook_badinsn, c, 1, 0);
    // enable SSE (OSFXSR | OSXMMEXCPT)
    uint64_t cr4 = 0; uc_reg_read(c->uc, UC_X86_REG_CR4, &cr4);
    cr4 |= (1 << 9) | (1 << 10);
    uc_reg_write(c->uc, UC_X86_REG_CR4, &cr4);
    uint64_t cr0 = 0; uc_reg_read(c->uc, UC_X86_REG_CR0, &cr0);
    cr0 &= ~(1ull << 2); cr0 |= (1ull << 1);  // clear EM, set MP
    uc_reg_write(c->uc, UC_X86_REG_CR0, &cr0);
    uc_reg_write(c->uc, UC_X86_REG_ESP, &c->gsp);
    uc_reg_write(c->uc, UC_X86_REG_EBP, &c->gbp);
    return c->uc;
}

static const int save_regs[] = { UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_ESI,
                                 UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP, UC_X86_REG_EIP, UC_X86_REG_EFLAGS };
#define NSAVE (int)(sizeof save_regs / sizeof save_regs[0])

uint64_t guest_call64(Cpu *c, uint32_t fn, int nargs, const uint32_t *args) {
    uint32_t saved[NSAVE];
    void *ptrs[NSAVE];
    uc_engine *uc0 = c->uc;   // Unicorn state only needs saving if this thread already runs emulated code
    if (uc0) {
        for (int i = 0; i < NSAVE; i++) ptrs[i] = &saved[i];
        uc_reg_read_batch(uc0, (int *)save_regs, ptrs, NSAVE);
    }
    Cpu keep = *c;

    uint32_t esp = c->gsp;
    esp -= 64;                          // keep away from the red zone used by fp-return thunks
    esp -= 4 * nargs;
    esp &= ~15u;
    for (int i = 0; i < nargs; i++) wr32(esp + 4 * i, args[i]);
    uint32_t retaddr = GUEST_RETMAGIC + c->depth;   // distinct stop address per nesting level
    esp -= 4;
    wr32(esp, retaddr);
    c->depth++;
    if (c->depth >= 16) emu_fatal(c, "guest call nesting too deep");
    uint64_t r;
    int lk = recomp_call(c, fn, esp, &r);   // lifted: run natively
    if (lk != 1) {
        if (lk == 0) emu_note_fallback(fn, "host call");
        uc_engine *uc = cpu_uc(c);
        uint32_t start = fn;
        if (lk == 2) start = reg32(uc, UC_X86_REG_EIP);   // guest longjmp out of lifted code: continue there
        else { uc_reg_write(uc, UC_X86_REG_ESP, &esp); uc_reg_write(uc, UC_X86_REG_EBP, &c->gbp); }
        uc_err e = uc_emu_start(uc, start, retaddr, 0, 0);
        if (e) emu_fatal(c, "uc_emu_start(%08x): %s", fn, uc_strerror(e));
        uint32_t eip = reg32(uc, UC_X86_REG_EIP);
        if (eip != retaddr) emu_fatal(c, "guest call %08x stopped at %08x", fn, eip);
        r = reg32(uc, UC_X86_REG_EAX) | ((uint64_t)reg32(uc, UC_X86_REG_EDX) << 32);
    }
    c->depth--;

    if (uc0) uc_reg_write_batch(uc0, (int *)save_regs, ptrs, NSAVE);
    int depth = c->depth;
    uc_engine *ucn = c->uc;
    *c = keep;
    c->depth = depth; c->uc = ucn;
    return r;
}
uint32_t guest_call(Cpu *c, uint32_t fn, int nargs, const uint32_t *args) {
    return (uint32_t)guest_call64(c, fn, nargs, args);
}

// ---------------------------------------------------------------------------
// startup
// ---------------------------------------------------------------------------
void emu_init(const char *binary) {
    size_t sz = 0x100000000ull;
    G = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (G == MAP_FAILED) { perror("mmap guest"); exit(1); }
    htab = calloc(MAX_HANDLES, sizeof *htab);
    heap = create_mspace_with_base(G + GUEST_HEAP, GUEST_HEAP_END - GUEST_HEAP, 1);
    // stop markers for host->guest calls: plain 'hlt' (never executed: emu stops on arrival)
    memset(GP(GUEST_RETMAGIC), 0xF4, 16);
    load_macho(binary);
    add_exec(GUEST_THUNKS, GUEST_THUNKS + GUEST_THUNKS_SZ);   // import thunks + RETMAGIC stop markers
    add_exec(GUEST_LTHUNKS, GUEST_LTHUNKS + GUEST_LTHUNKS_SZ); // lifted-function entry thunks
    for (int i = 1; i < nexec; i++)                               // sort (insertion)
        for (int j = i; j > 0 && exec_rng[j].lo < exec_rng[j - 1].lo; j--) {
            __typeof__(exec_rng[0]) t = exec_rng[j]; exec_rng[j] = exec_rng[j - 1]; exec_rng[j - 1] = t;
        }
    // guest function overrides: entries named "!<guest symbol>" replace that function with a jmp to a host thunk
    int npatch = 0;
    for (int i = 0; i < nreg; i++) {
        if (reg[i].sym[0] != '!') continue;
        uint32_t a = sym_addr(reg[i].sym + 1);
        if (!a) { LOG("[patch] guest symbol %s not found\n", reg[i].sym + 1); continue; }
        uint32_t t = import_thunk(reg[i].sym);
        uint8_t *p = GP(a);
        p[0] = 0xE9;
        uint32_t rel = t - (a + 5);
        memcpy(p + 1, &rel, 4);
        npatch++;
    }
    LOG("[loader] %d guest functions overridden\n", npatch);
}

void emu_run_main(Cpu *c, int argc, uint32_t argv, uint32_t envp) {
    cur_cpu = c;
    for (uint32_t i = 0; i < g_modinit_n; i++) {
        uint32_t fn = rd32(g_modinit + 4 * i);
        uint32_t off;
        if (fn >= 0x02d64000u) { LOG("[loader] skipping foreign initializer %08x (__OINK loader stub)\n", fn); continue; }
        LOG("[loader] init %s\n", sym_name(fn, &off));
        guest_call(c, fn, 0, NULL);
    }
    uint32_t mainfn = sym_addr("_main");
    LOG("[loader] calling _main at %08x\n", mainfn);
    uint32_t a[3] = { (uint32_t)argc, argv, envp };
    uint32_t r = guest_call(c, mainfn, 3, a);
    LOG("[loader] main returned %d\n", r);
    exit(r);
}
