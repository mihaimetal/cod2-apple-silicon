// cod2 native arm64 runner — C++ runtime (libstdc++ / libsupc++ from gcc 4.0, i386 ABI)
// Hand-written. Semantics follow gcc 4.0 libstdc++ exactly where the game's inlined code
// depends on them (COW std::string, _Rb_tree, _List_node_base).
#include "emu.h"

// ---------------------------------------------------------------------------
// new / delete / guards / misc
// ---------------------------------------------------------------------------
HOOKN(Znwm, "__Znwm", 0) { RET(gmalloc(A(0))); }
HOOKN(Znam, "__Znam", 0) { RET(gmalloc(A(0))); }
HOOKN(ZdlPv, "__ZdlPv", 0) { gfree(A(0)); }
HOOKN(ZdaPv, "__ZdaPv", 0) { gfree(A(0)); }

// static-init guards: byte 0 of the 64-bit guard is "initialized"
HOOKN(cxa_guard_acquire, "___cxa_guard_acquire", 0) { RET(rd8(A(0)) == 0); }
HOOKN(cxa_guard_release, "___cxa_guard_release", 0) { wr8(A(0), 1); }
HOOKN(cxa_guard_abort, "___cxa_guard_abort", 0) { }

HOOKN(cxa_pure_virtual, "___cxa_pure_virtual", 0) { emu_fatal(c, "pure virtual function called"); }

HOOKN(exchange_and_add, "__ZN9__gnu_cxx18__exchange_and_addEPVii", 0) {
    RET(__atomic_fetch_add((int32_t *)P(0), AS(1), __ATOMIC_SEQ_CST));
}

HOOKN(udivdi3, "___udivdi3", 0) {
    uint64_t a = arg64(c, 0), b = arg64(c, 2);
    if (!b) emu_fatal(c, "__udivdi3 divide by zero");
    RET64(a / b);
}

// ---------------------------------------------------------------------------
// exceptions: not supported yet — any throw is fatal with a useful message
// ---------------------------------------------------------------------------
HOOKN(cxa_allocate_exception, "___cxa_allocate_exception", 0) { RET(gcalloc(1, A(0) + 64) + 64); }
HOOKN(cxa_throw, "___cxa_throw", 0) {
    uint32_t ti = A(1), name = ti ? rd32(ti + 4) : 0;
    emu_fatal(c, "C++ exception thrown: %s", name ? (const char *)GP(name) : "?");
}
HOOKN(cxa_rethrow, "___cxa_rethrow", 0) { emu_fatal(c, "C++ rethrow"); }
HOOKN(cxa_begin_catch, "___cxa_begin_catch", 0) { emu_fatal(c, "__cxa_begin_catch"); }
HOOKN(cxa_end_catch, "___cxa_end_catch", 0) { emu_fatal(c, "__cxa_end_catch"); }
HOOKN(Unwind_Resume, "__Unwind_Resume", 0) { emu_fatal(c, "_Unwind_Resume"); }
HOOKN(gxx_personality_v0, "___gxx_personality_v0", 0) { emu_fatal(c, "__gxx_personality_v0 called"); }
HOOKN(throw_bad_alloc, "__ZSt17__throw_bad_allocv", 0) { emu_fatal(c, "std::bad_alloc"); }
HOOKN(throw_length_error, "__ZSt20__throw_length_errorPKc", 0) { emu_fatal(c, "std::length_error: %s", S(0)); }
HOOKN(throw_out_of_range, "__ZSt20__throw_out_of_rangePKc", 0) { emu_fatal(c, "std::out_of_range: %s", S(0)); }

// ---------------------------------------------------------------------------
// RTTI data. type_info vtables are only compared by address (dynamic_cast /
// catch are not supported), so they are plain zeroed tables.
// ---------------------------------------------------------------------------
static uint32_t mk_vtable(void) { return gdata_alloc(64, 16); }
DATAN(tv_class, "__ZTVN10__cxxabiv117__class_type_infoE") { return mk_vtable(); }
DATAN(tv_si, "__ZTVN10__cxxabiv120__si_class_type_infoE") { return mk_vtable(); }
DATAN(tv_vmi, "__ZTVN10__cxxabiv121__vmi_class_type_infoE") { return mk_vtable(); }
static uint32_t mk_ti(const char *name) {
    uint32_t t = gdata_alloc(8, 4);
    wr32(t, data_addr("__ZTVN10__cxxabiv117__class_type_infoE") + 8);
    wr32(t + 4, gstrdup(name));
    return t;
}
// ---------------------------------------------------------------------------
// __dynamic_cast(src, src_ti, dst_ti, src2dst_hint)
// Walk the whole object's class hierarchy, collect subobjects, then do the
// Itanium rules: downcast (dst contains src via public path) else cross-cast
// (src public in whole, unique public dst in whole).
// ---------------------------------------------------------------------------
enum { TI_CLASS, TI_SI, TI_VMI, TI_OTHER };
static int ti_kind(uint32_t ti) {
    uint32_t vp = rd32(ti);
    if (vp == data_addr("__ZTVN10__cxxabiv117__class_type_infoE") + 8) return TI_CLASS;
    if (vp == data_addr("__ZTVN10__cxxabiv120__si_class_type_infoE") + 8) return TI_SI;
    if (vp == data_addr("__ZTVN10__cxxabiv121__vmi_class_type_infoE") + 8) return TI_VMI;
    return TI_OTHER;
}
static int ti_eq(uint32_t a, uint32_t b) {
    if (a == b) return 1;
    const char *na = GPn(rd32(a + 4)), *nb = GPn(rd32(b + 4));
    if (!na || !nb) return 0;
    if (*na == '*') na++;
    if (*nb == '*') nb++;
    return strcmp(na, nb) == 0;
}
typedef struct { uint32_t ti, addr; int parent, pub; } DcNode;
#define DC_MAX 256
static int dc_walk(DcNode *n, int *cnt, uint32_t ti, uint32_t addr, int parent, int pub) {
    if (*cnt >= DC_MAX) return -1;
    int me = (*cnt)++;
    n[me] = (DcNode){ti, addr, parent, pub};
    switch (ti_kind(ti)) {
    case TI_SI:
        dc_walk(n, cnt, rd32(ti + 8), addr, me, pub);
        break;
    case TI_VMI: {
        uint32_t nb = rd32(ti + 12);
        for (uint32_t i = 0; i < nb; i++) {
            uint32_t bti = rd32(ti + 16 + 8 * i);
            int32_t of = (int32_t)rd32(ti + 20 + 8 * i);
            int32_t off = of >> 8;
            uint32_t baddr = (of & 1) ? addr + rd32(rd32(addr) + off) : addr + off;
            dc_walk(n, cnt, bti, baddr, me, pub && (of & 2));
        }
        break;
    }
    default: break;
    }
    return me;
}
static int dc_is_ancestor(DcNode *n, int anc, int node) {
    for (; node >= 0; node = n[node].parent) if (node == anc) return 1;
    return 0;
}
HOOKN(dynamic_cast, "___dynamic_cast", 0) {
    uint32_t src = A(0), src_ti = A(1), dst_ti = A(2);
    if (!src) RET(0);
    uint32_t vptr = rd32(src);
    uint32_t whole = src + (int32_t)rd32(vptr - 8);
    uint32_t whole_ti = rd32(vptr - 4);
    static DcNode n[DC_MAX];
    int cnt = 0;
    dc_walk(n, &cnt, whole_ti, whole, -1, 1);
    // locate src subobject(s); "public" from whole requires all links public
    int src_node = -1, src_pub = 0;
    for (int i = 0; i < cnt; i++)
        if (n[i].addr == src && ti_eq(n[i].ti, src_ti)) {
            int p = 1;
            for (int k = i; k >= 0; k = n[k].parent) if (!n[k].pub) p = 0;
            if (src_node < 0 || (p && !src_pub)) { src_node = i; src_pub = p; }
        }
    if (src_node < 0) RET(0);
    // downcast: dst subobject that contains src via a public path
    uint32_t found = 0; int nfound = 0;
    for (int i = 0; i < cnt; i++) {
        if (!ti_eq(n[i].ti, dst_ti) || !dc_is_ancestor(n, i, src_node)) continue;
        int p = 1;
        for (int k = src_node; k != i; k = n[k].parent) if (!n[k].pub) p = 0;
        if (!p) continue;
        if (nfound == 0 || n[i].addr != found) { found = n[i].addr; nfound++; }
    }
    if (nfound == 1) RET(found);
    if (nfound > 1) RET(0);
    // cross-cast
    if (!src_pub) RET(0);
    for (int i = 0; i < cnt; i++) {
        if (!ti_eq(n[i].ti, dst_ti)) continue;
        int p = 1;
        for (int k = i; k >= 0; k = n[k].parent) if (!n[k].pub) p = 0;
        if (!p) continue;
        if (nfound == 0 || n[i].addr != found) { found = n[i].addr; nfound++; }
    }
    RET(nfound == 1 ? found : 0);
}

DATAN(ti_exception, "__ZTISt9exception") { return mk_ti("St9exception"); }
DATAN(ti_long, "__ZTIl") { return mk_ti("l"); }

// ---------------------------------------------------------------------------
// std::list node base: { next, prev }
// ---------------------------------------------------------------------------
HOOKN(list_hook, "__ZNSt15_List_node_base4hookEPS_", 0) {
    uint32_t self = A(0), pos = A(1), prev = rd32(pos + 4);
    wr32(self, pos);
    wr32(self + 4, prev);
    wr32(prev, self);
    wr32(pos + 4, self);
}
HOOKN(list_unhook2, "__ZNSt15_List_node_base6unhookEv", 0) {
    uint32_t self = A(0), next = rd32(self), prev = rd32(self + 4);
    wr32(prev, next);
    wr32(next + 4, prev);
}

// ---------------------------------------------------------------------------
// red-black tree (port of libstdc++ tree.cc). node: { color(0 red,1 black), parent, left, right }
// header: parent = root, left = leftmost, right = rightmost
// ---------------------------------------------------------------------------
enum { RED = 0, BLACK = 1 };
#define COL(x) rd32(x)
#define PAR(x) rd32((x) + 4)
#define LEFT(x) rd32((x) + 8)
#define RIGHT(x) rd32((x) + 12)
#define SCOL(x, v) wr32(x, v)
#define SPAR(x, v) wr32((x) + 4, v)
#define SLEFT(x, v) wr32((x) + 8, v)
#define SRIGHT(x, v) wr32((x) + 12, v)

static uint32_t rb_increment(uint32_t x) {
    if (RIGHT(x)) {
        x = RIGHT(x);
        while (LEFT(x)) x = LEFT(x);
    } else {
        uint32_t y = PAR(x);
        while (x == RIGHT(y)) { x = y; y = PAR(y); }
        if (RIGHT(x) != y) x = y;
    }
    return x;
}
static uint32_t rb_decrement(uint32_t x) {
    if (COL(x) == RED && PAR(PAR(x)) == x) x = RIGHT(x);
    else if (LEFT(x)) {
        uint32_t y = LEFT(x);
        while (RIGHT(y)) y = RIGHT(y);
        x = y;
    } else {
        uint32_t y = PAR(x);
        while (x == LEFT(y)) { x = y; y = PAR(y); }
        x = y;
    }
    return x;
}
// rootp = guest address of the root slot (header + 4)
static void rb_rotate_left(uint32_t x, uint32_t rootp) {
    uint32_t y = RIGHT(x);
    SRIGHT(x, LEFT(y));
    if (LEFT(y)) SPAR(LEFT(y), x);
    SPAR(y, PAR(x));
    if (x == rd32(rootp)) wr32(rootp, y);
    else if (x == LEFT(PAR(x))) SLEFT(PAR(x), y);
    else SRIGHT(PAR(x), y);
    SLEFT(y, x);
    SPAR(x, y);
}
static void rb_rotate_right(uint32_t x, uint32_t rootp) {
    uint32_t y = LEFT(x);
    SLEFT(x, RIGHT(y));
    if (RIGHT(y)) SPAR(RIGHT(y), x);
    SPAR(y, PAR(x));
    if (x == rd32(rootp)) wr32(rootp, y);
    else if (x == RIGHT(PAR(x))) SRIGHT(PAR(x), y);
    else SLEFT(PAR(x), y);
    SRIGHT(y, x);
    SPAR(x, y);
}
static void rb_insert_and_rebalance(int insert_left, uint32_t x, uint32_t p, uint32_t header) {
    uint32_t rootp = header + 4;
    SPAR(x, p); SLEFT(x, 0); SRIGHT(x, 0); SCOL(x, RED);
    if (insert_left) {
        SLEFT(p, x);
        if (p == header) { SPAR(header, x); SRIGHT(header, x); }
        else if (p == LEFT(header)) SLEFT(header, x);
    } else {
        SRIGHT(p, x);
        if (p == RIGHT(header)) SRIGHT(header, x);
    }
    while (x != rd32(rootp) && COL(PAR(x)) == RED) {
        uint32_t xpp = PAR(PAR(x));
        if (PAR(x) == LEFT(xpp)) {
            uint32_t y = RIGHT(xpp);
            if (y && COL(y) == RED) {
                SCOL(PAR(x), BLACK); SCOL(y, BLACK); SCOL(xpp, RED);
                x = xpp;
            } else {
                if (x == RIGHT(PAR(x))) { x = PAR(x); rb_rotate_left(x, rootp); }
                SCOL(PAR(x), BLACK); SCOL(xpp, RED);
                rb_rotate_right(xpp, rootp);
            }
        } else {
            uint32_t y = LEFT(xpp);
            if (y && COL(y) == RED) {
                SCOL(PAR(x), BLACK); SCOL(y, BLACK); SCOL(xpp, RED);
                x = xpp;
            } else {
                if (x == LEFT(PAR(x))) { x = PAR(x); rb_rotate_right(x, rootp); }
                SCOL(PAR(x), BLACK); SCOL(xpp, RED);
                rb_rotate_left(xpp, rootp);
            }
        }
    }
    SCOL(rd32(rootp), BLACK);
}
static uint32_t rb_minimum(uint32_t x) { while (LEFT(x)) x = LEFT(x); return x; }
static uint32_t rb_maximum(uint32_t x) { while (RIGHT(x)) x = RIGHT(x); return x; }
static uint32_t rb_rebalance_for_erase(uint32_t z, uint32_t header) {
    uint32_t rootp = header + 4, leftp = header + 8, rightp = header + 12;
    uint32_t y = z, x = 0, x_parent = 0;
    if (!LEFT(y)) x = RIGHT(y);
    else if (!RIGHT(y)) x = LEFT(y);
    else {
        y = RIGHT(y);
        while (LEFT(y)) y = LEFT(y);
        x = RIGHT(y);
    }
    if (y != z) {
        SPAR(LEFT(z), y);
        SLEFT(y, LEFT(z));
        if (y != RIGHT(z)) {
            x_parent = PAR(y);
            if (x) SPAR(x, PAR(y));
            SLEFT(PAR(y), x);
            SRIGHT(y, RIGHT(z));
            SPAR(RIGHT(z), y);
        } else x_parent = y;
        if (rd32(rootp) == z) wr32(rootp, y);
        else if (LEFT(PAR(z)) == z) SLEFT(PAR(z), y);
        else SRIGHT(PAR(z), y);
        SPAR(y, PAR(z));
        uint32_t t = COL(y); SCOL(y, COL(z)); SCOL(z, t);
        y = z;
    } else {
        x_parent = PAR(y);
        if (x) SPAR(x, PAR(y));
        if (rd32(rootp) == z) wr32(rootp, x);
        else if (LEFT(PAR(z)) == z) SLEFT(PAR(z), x);
        else SRIGHT(PAR(z), x);
        if (rd32(leftp) == z) wr32(leftp, RIGHT(z) == 0 ? PAR(z) : rb_minimum(x));
        if (rd32(rightp) == z) wr32(rightp, LEFT(z) == 0 ? PAR(z) : rb_maximum(x));
    }
    if (COL(y) != RED) {
        while (x != rd32(rootp) && (x == 0 || COL(x) == BLACK)) {
            if (x == LEFT(x_parent)) {
                uint32_t w = RIGHT(x_parent);
                if (COL(w) == RED) {
                    SCOL(w, BLACK); SCOL(x_parent, RED);
                    rb_rotate_left(x_parent, rootp);
                    w = RIGHT(x_parent);
                }
                if ((LEFT(w) == 0 || COL(LEFT(w)) == BLACK) && (RIGHT(w) == 0 || COL(RIGHT(w)) == BLACK)) {
                    SCOL(w, RED);
                    x = x_parent;
                    x_parent = PAR(x_parent);
                } else {
                    if (RIGHT(w) == 0 || COL(RIGHT(w)) == BLACK) {
                        SCOL(LEFT(w), BLACK); SCOL(w, RED);
                        rb_rotate_right(w, rootp);
                        w = RIGHT(x_parent);
                    }
                    SCOL(w, COL(x_parent)); SCOL(x_parent, BLACK);
                    if (RIGHT(w)) SCOL(RIGHT(w), BLACK);
                    rb_rotate_left(x_parent, rootp);
                    break;
                }
            } else {
                uint32_t w = LEFT(x_parent);
                if (COL(w) == RED) {
                    SCOL(w, BLACK); SCOL(x_parent, RED);
                    rb_rotate_right(x_parent, rootp);
                    w = LEFT(x_parent);
                }
                if ((RIGHT(w) == 0 || COL(RIGHT(w)) == BLACK) && (LEFT(w) == 0 || COL(LEFT(w)) == BLACK)) {
                    SCOL(w, RED);
                    x = x_parent;
                    x_parent = PAR(x_parent);
                } else {
                    if (LEFT(w) == 0 || COL(LEFT(w)) == BLACK) {
                        SCOL(RIGHT(w), BLACK); SCOL(w, RED);
                        rb_rotate_left(w, rootp);
                        w = LEFT(x_parent);
                    }
                    SCOL(w, COL(x_parent)); SCOL(x_parent, BLACK);
                    if (LEFT(w)) SCOL(LEFT(w), BLACK);
                    rb_rotate_right(x_parent, rootp);
                    break;
                }
            }
        }
        if (x) SCOL(x, BLACK);
    }
    return y;
}
HOOKN(rb_inc, "__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base", 0) { RET(rb_increment(A(0))); }
HOOKN(rb_dec, "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base", 0) { RET(rb_decrement(A(0))); }
HOOKN(rb_ins, "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_", 0) {
    rb_insert_and_rebalance(A(0) & 0xff, A(1), A(2), A(3));   // bool arg: low byte only
}
HOOKN(rb_erase, "__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_", 0) {
    RET(rb_rebalance_for_erase(A(0), A(1)));
}

// ---------------------------------------------------------------------------
// COW std::string (gcc 4.0). object: { char *p }. _Rep { length, capacity, refcount } sits
// 12 bytes before the characters. refcount: <0 leaked, 0 sole owner, >0 shared.
// ---------------------------------------------------------------------------
#define NPOS 0xFFFFFFFFu
#define MAX_SIZE ((NPOS - 12 - 1) / 4)
static uint32_t empty_rep;   // guest address of _S_empty_rep_storage
DATAN(s_empty_rep, "__ZNSs4_Rep20_S_empty_rep_storageE") { return empty_rep = gdata_alloc(16, 16); }
DATAN(s_terminal, "__ZNSs4_Rep11_S_terminalE") { return gdata_alloc(4, 4); }
static uint32_t erep(void) {
    if (!empty_rep) data_addr("__ZNSs4_Rep20_S_empty_rep_storageE");
    return empty_rep;
}

#define R_LEN(r) rd32(r)
#define R_CAP(r) rd32((r) + 4)
#define R_REF(r) ((int32_t)rd32((r) + 8))
#define R_DATA(r) ((r) + 12)
static inline uint32_t s_data(uint32_t s) { return rd32(s); }
static inline uint32_t s_rep(uint32_t s) { return rd32(s) - 12; }
static inline uint32_t s_size(uint32_t s) { return R_LEN(s_rep(s)); }
static inline int rep_shared(uint32_t r) { return R_REF(r) > 0; }
static inline int rep_leaked(uint32_t r) { return R_REF(r) < 0; }

static void rep_set_length_sharable(uint32_t r, uint32_t n) {
    if (r == erep()) return;   // never write into the shared empty rep
    wr32(r + 8, 0);
    wr32(r, n);
    wr8(R_DATA(r) + n, 0);
}
static uint32_t rep_create(Cpu *c, uint32_t cap, uint32_t old_cap) {
    if (cap > MAX_SIZE) emu_fatal(c, "basic_string::_S_create");
    const uint32_t pagesize = 4096, malloc_header = 16;
    if (cap > old_cap && cap < 2 * old_cap) cap = 2 * old_cap;
    uint32_t size = cap + 1 + 12;
    if (size + malloc_header > pagesize && cap > old_cap) {
        uint32_t extra = pagesize - (size + malloc_header) % pagesize;
        cap += extra;
        if (cap > MAX_SIZE) cap = MAX_SIZE;
        size = cap + 1 + 12;
    }
    uint32_t r = gmalloc(size);
    wr32(r + 4, cap);
    wr32(r + 8, 0);
    return r;
}
static void rep_dispose(uint32_t r) {
    if (r == erep()) return;
    if (__atomic_fetch_add((int32_t *)GP(r + 8), -1, __ATOMIC_SEQ_CST) <= 0) gfree(r);
}
static uint32_t rep_clone(Cpu *c, uint32_t r, uint32_t res) {
    uint32_t len = R_LEN(r);
    uint32_t n = rep_create(c, len + res, R_CAP(r));
    if (len) memcpy(GP(R_DATA(n)), GP(R_DATA(r)), len);
    rep_set_length_sharable(n, len);
    return R_DATA(n);
}
static uint32_t rep_grab(Cpu *c, uint32_t r) {
    if (rep_leaked(r)) return rep_clone(c, r, 0);
    if (r != erep()) __atomic_fetch_add((int32_t *)GP(r + 8), 1, __ATOMIC_SEQ_CST);
    return R_DATA(r);
}
// build a fresh rep holding n bytes copied from host memory
static uint32_t s_construct(Cpu *c, const void *src, uint32_t n) {
    if (!n) return R_DATA(erep());
    uint32_t r = rep_create(c, n, 0);
    memcpy(GP(R_DATA(r)), src, n);
    rep_set_length_sharable(r, n);
    return R_DATA(r);
}
static void s_mutate(Cpu *c, uint32_t s, uint32_t pos, uint32_t len1, uint32_t len2) {
    uint32_t rep = s_rep(s);
    uint32_t old_size = R_LEN(rep), new_size = old_size + len2 - len1, how_much = old_size - pos - len1;
    if (new_size > R_CAP(rep) || rep_shared(rep)) {
        uint32_t r = rep_create(c, new_size, R_CAP(rep));
        if (pos) memcpy(GP(R_DATA(r)), GP(s_data(s)), pos);
        if (how_much) memcpy(GP(R_DATA(r) + pos + len2), GP(s_data(s) + pos + len1), how_much);
        rep_dispose(rep);
        wr32(s, R_DATA(r));
    } else if (how_much && len1 != len2) {
        memmove(GP(s_data(s) + pos + len2), GP(s_data(s) + pos + len1), how_much);
    }
    rep_set_length_sharable(s_rep(s), new_size);
}
static void s_reserve(Cpu *c, uint32_t s, uint32_t res) {
    uint32_t rep = s_rep(s);
    if (res != R_CAP(rep) || rep_shared(rep)) {
        if (res < R_LEN(rep)) res = R_LEN(rep);
        uint32_t t = rep_clone(c, rep, res - R_LEN(rep));
        rep_dispose(rep);
        wr32(s, t);
    }
}
// replace [pos, pos+n1) with n2 bytes from host buffer src (src must not alias the string)
static void s_replace_safe(Cpu *c, uint32_t s, uint32_t pos, uint32_t n1, const void *src, uint32_t n2) {
    s_mutate(c, s, pos, n1, n2);
    if (n2) memcpy(GP(s_data(s) + pos), src, n2);
}
// copy guest bytes into a host temp (handles aliasing with the string itself)
static void *tmpcopy(uint32_t g, uint32_t n) {
    void *t = malloc(n ? n : 1);
    memcpy(t, GP(g), n);
    return t;
}

HOOKN(s_rep_destroy, "__ZNSs4_Rep10_M_destroyERKSaIcE", 0) { gfree(A(0)); }
HOOKN(s_leak_hard, "__ZNSs12_M_leak_hardEv", 0) {
    uint32_t s = A(0), rep = s_rep(s);
    if (rep == erep()) return;
    if (rep_shared(rep)) s_mutate(c, s, 0, 0, 0);
    wr32(s_rep(s) + 8, (uint32_t)-1);
}
HOOKN(s_mutate_h, "__ZNSs9_M_mutateEmmm", 0) { s_mutate(c, A(0), A(1), A(2), A(3)); }
HOOKN(s_reserve_h, "__ZNSs7reserveEm", 0) { s_reserve(c, A(0), A(1)); }
HOOKN(s_dtor, "__ZNSsD1Ev", 0) { rep_dispose(s_rep(A(0))); }
HOOKN(s_copy_ctor, "__ZNSsC1ERKSs", 0) { wr32(A(0), rep_grab(c, s_rep(A(1)))); }
HOOKN(s_substr_ctor, "__ZNSsC1ERKSsmm", 0) {
    uint32_t s = A(0), str = A(1), pos = A(2), n = A(3), size = s_size(str);
    if (pos > size) emu_fatal(c, "basic_string::basic_string out_of_range");
    if (n > size - pos) n = size - pos;
    wr32(s, s_construct(c, GP(s_data(str) + pos), n));
}
HOOKN(s_cstr_ctor, "__ZNSsC1EPKcRKSaIcE", 0) {
    if (!A(1)) emu_fatal(c, "basic_string::_S_construct NULL not valid");
    wr32(A(0), s_construct(c, S(1), (uint32_t)strlen(S(1))));
}
HOOKN(s_assign_str, "__ZNSs6assignERKSs", 0) {
    uint32_t s = A(0), str = A(1);
    if (s_rep(s) != s_rep(str)) {
        uint32_t t = rep_grab(c, s_rep(str));
        rep_dispose(s_rep(s));
        wr32(s, t);
    }
    RET(s);
}
static int s_disjunct(uint32_t s, uint32_t p) {
    uint32_t d = s_data(s);
    return p < d || p > d + s_size(s);
}
HOOKN(s_assign_cstr, "__ZNSs6assignEPKcm", 0) {
    uint32_t s = A(0), p = A(1), n = A(2);
    if (n > MAX_SIZE) emu_fatal(c, "basic_string::assign");
    if (s_disjunct(s, p) || rep_shared(s_rep(s))) {
        void *t = tmpcopy(p, n);
        s_replace_safe(c, s, 0, s_size(s), t, n);
        free(t);
    } else {
        memmove(GP(s_data(s)), GP(p), n);
        rep_set_length_sharable(s_rep(s), n);
    }
    RET(s);
}
static void s_append(Cpu *c, uint32_t s, uint32_t p, uint32_t n) {
    if (!n) return;
    uint32_t len = n + s_size(s);
    if (len > MAX_SIZE) emu_fatal(c, "basic_string::append");
    void *t = tmpcopy(p, n);   // source may live inside s (and move on reserve)
    if (len > R_CAP(s_rep(s)) || rep_shared(s_rep(s))) s_reserve(c, s, len);
    memcpy(GP(s_data(s) + s_size(s)), t, n);
    free(t);
    rep_set_length_sharable(s_rep(s), len);
}
HOOKN(s_append_str, "__ZNSs6appendERKSs", 0) { s_append(c, A(0), s_data(A(1)), s_size(A(1))); RET(A(0)); }
HOOKN(s_append_cstr, "__ZNSs6appendEPKcm", 0) { s_append(c, A(0), A(1), A(2)); RET(A(0)); }
HOOKN(s_replace, "__ZNSs7replaceEmmPKcm", 0) {
    uint32_t s = A(0), pos = A(1), n1 = A(2), p = A(3), n2 = A(4), size = s_size(s);
    if (pos > size) emu_fatal(c, "basic_string::replace out_of_range");
    if (n1 > size - pos) n1 = size - pos;
    if (size - n1 > MAX_SIZE - n2) emu_fatal(c, "basic_string::replace length");
    void *t = tmpcopy(p, n2);
    s_replace_safe(c, s, pos, n1, t, n2);
    free(t);
    RET(s);
}
HOOKN(s_compare_cstr, "__ZNKSs7compareEPKc", 0) {
    uint32_t s = A(0), size = s_size(s);
    const char *o = S(1);
    uint32_t osize = (uint32_t)strlen(o), len = size < osize ? size : osize;
    int r = memcmp(GP(s_data(s)), o, len);
    if (!r) r = (int)(size - osize);
    RET((uint32_t)r);
}
HOOKN(s_find, "__ZNKSs4findEPKcmm", 0) {
    uint32_t s = A(0), pos = A(2), n = A(3), size = s_size(s);
    const uint8_t *d = GP(s_data(s)), *needle = GP(A(1));
    if (n == 0) RET(pos <= size ? pos : NPOS);
    if (n <= size)
        for (; pos <= size - n; pos++)
            if (d[pos] == needle[0] && !memcmp(d + pos, needle, n)) RET(pos);
    RET(NPOS);
}
