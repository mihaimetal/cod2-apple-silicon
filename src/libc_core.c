// cod2 native arm64 runner — libSystem core: memory, stdio, files, time, setjmp, pthreads, misc.
// Hand-written: these need guest<->host struct layout conversion (i386 Darwin ABI).
#include "emu.h"
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <pthread.h>
#include <pwd.h>
#include <regex.h>
#include <ctype.h>
#include <runetype.h>
#include <math.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <net/if.h>
#include <mach/mach_time.h>

#define ERR(r) do { if ((int)(r) < 0) set_gerrno(c, errno); } while (0)

// ---------------------------------------------------------------------------
// memory
// ---------------------------------------------------------------------------
HOOK(malloc, 0) { RET(gmalloc(A(0))); }
HOOK(calloc, 0) { RET(gcalloc(A(0), A(1))); }
HOOK(realloc, 0) { RET(grealloc(A(0), A(1))); }
HOOK(free, 0) { gfree(A(0)); }

// ---------------------------------------------------------------------------
// process / misc
// ---------------------------------------------------------------------------
HOOK(exit, 0) { LOG("[guest] exit(%d)\n", AS(0)); fflush(stdout); exit(AS(0)); }
HOOK(abort, 0) { emu_fatal(c, "guest abort()"); }
HOOK(atexit, 0) { RET(0); }   // nothing to do: the process ends via host exit
HOOKN(keymgr, "___keymgr_dwarf2_register_sections", 0) { }
HOOKN(error, "___error", 0) { RET(c->errno_addr); }
DATAN(errno_d, "_errno") { return cur_cpu ? cur_cpu->errno_addr : gdata_alloc(4, 4); }
DATAN(mach_init_routine, "_mach_init_routine") { return gdata_alloc(4, 4); }
DATAN(cthread_init_routine, "__cthread_init_routine") { return gdata_alloc(4, 4); }
HOOK(getpid, 0) { RET(getpid()); }
HOOK(getuid, 0) { RET(getuid()); }
HOOK(getenv, 0) {
    // guest environ is a copy of the host one; keep a guest-side cache per name
    const char *v = getenv(S(0));
    RET(v ? gstrdup(v) : 0);
}
HOOK(putenv, 0) { RET(putenv(strdup(S(0)))); }
HOOK(getcwd, 0) {
    char buf[1024];
    if (!getcwd(buf, sizeof buf)) { set_gerrno(c, errno); RET(0); }
    uint32_t out = A(0), n = A(1);
    if (!out) RET(gstrdup(buf));
    if (strlen(buf) + 1 > n) { set_gerrno(c, ERANGE); RET(0); }
    strcpy(P(0), buf);
    RET(out);
}
HOOK(gethostname, 0) { int r = gethostname(P(0), A(1)); ERR(r); RET(r); }
HOOK(getdomainname, 0) { if (A(1)) *(char *)P(0) = 0; RET(0); }
HOOK(getlogin, 0) {
    static uint32_t g;
    if (!g) { const char *l = getlogin(); g = gstrdup(l ? l : "player"); }
    RET(g);
}
HOOK(getpwuid, 0) {
    // i386 struct passwd: name, passwd, uid, gid, change, class, gecos, dir, shell, expire (40 bytes)
    static uint32_t pw;
    struct passwd *h = getpwuid(A(0));
    if (!h) RET(0);
    if (!pw) pw = gdata_alloc(40, 4);
    wr32(pw + 0, gstrdup(h->pw_name ? h->pw_name : ""));
    wr32(pw + 4, gstrdup("*"));
    wr32(pw + 8, h->pw_uid);
    wr32(pw + 12, h->pw_gid);
    wr32(pw + 16, 0);
    wr32(pw + 20, gstrdup(""));
    wr32(pw + 24, gstrdup(h->pw_gecos ? h->pw_gecos : ""));
    wr32(pw + 28, gstrdup(h->pw_dir ? h->pw_dir : "/"));
    wr32(pw + 32, gstrdup(h->pw_shell ? h->pw_shell : "/bin/sh"));
    wr32(pw + 36, 0);
    RET(pw);
}
HOOK(getpass, 0) { RET(gstrdup("")); }
HOOK(getrlimit, 0) {
    struct rlimit r;   // rlim_t is 64-bit on i386 Darwin too: same layout
    int e = getrlimit(AS(0), &r);
    ERR(e);
    if (!e) memcpy(P(1), &r, sizeof r);
    RET(e);
}
HOOK(setrlimit, 0) {
    struct rlimit r;
    memcpy(&r, P(1), sizeof r);
    int e = setrlimit(AS(0), &r);
    RET(0 * e);   // best effort; never fail the game over it
}
HOOK(sysctl, 0) {
    uint32_t namelen = A(1), oldp = A(2), oldlenp = A(3), newp = A(4), newlen = A(5);
    int mib[CTL_MAXNAME];
    for (uint32_t i = 0; i < namelen && i < CTL_MAXNAME; i++) mib[i] = (int)rd32(A(0) + 4 * i);
    // values the game asks for are plain integers; widen/narrow 64-bit ones as needed
    if (namelen == 2 && mib[0] == CTL_HW && (mib[1] == HW_MEMSIZE || mib[1] == HW_PHYSMEM || mib[1] == HW_USERMEM)) {
        uint64_t v = 0; size_t l = sizeof v;
        int m2[2] = { CTL_HW, HW_MEMSIZE };
        sysctl(m2, 2, &v, &l, NULL, 0);
        if (mib[1] != HW_MEMSIZE && v > 0x7FFFFFFF) v = 0x7FFFFFFF;  // 32-bit field saturates
        uint32_t want = oldlenp ? rd32(oldlenp) : 0;
        if (oldp && want >= 8 && mib[1] == HW_MEMSIZE) { wr64(oldp, v); wr32(oldlenp, 8); }
        else if (oldp && want >= 4) { wr32(oldp, (uint32_t)(v > 0xFFFFFFFFu ? 0xFFFFFFFFu : v)); wr32(oldlenp, 4); }
        RET(0);
    }
    if (namelen == 2 && mib[0] == CTL_HW && (mib[1] == HW_CPU_FREQ || mib[1] == HW_BUS_FREQ || mib[1] == HW_TB_FREQ)) {
        // Apple Silicon has no hw.cpufrequency; report something plausible
        uint32_t v = mib[1] == HW_CPU_FREQ ? 3200000000u : mib[1] == HW_BUS_FREQ ? 800000000u : 1000000000u;
        if (oldp && oldlenp && rd32(oldlenp) >= 4) { wr32(oldp, v); wr32(oldlenp, 4); }
        RET(0);
    }
    size_t l = oldlenp ? rd32(oldlenp) : 0;
    int e = sysctl(mib, namelen, oldp ? P(2) : NULL, oldlenp ? &l : NULL, newp ? P(4) : NULL, newlen);
    ERR(e);
    if (oldlenp) wr32(oldlenp, (uint32_t)l);
    if (g_trace) LOG("[sysctl] mib %d.%d -> %d\n", mib[0], namelen > 1 ? mib[1] : -1, e);
    RET(e);
}

// ---------------------------------------------------------------------------
// ctype (Darwin i386 _RuneLocale: runetype[256] at +52, maplower at +1076, mapupper at +2100)
// ---------------------------------------------------------------------------
DATAN(rune, "__DefaultRuneLocale") {
    uint32_t g = gdata_alloc(4096, 16);
    memcpy(GP(g), _DefaultRuneLocale.__magic, 8);
    memcpy(GP(g + 8), _DefaultRuneLocale.__encoding, 32);
    wr32(g + 48, (uint32_t)_DefaultRuneLocale.__invalid_rune);
    for (int i = 0; i < 256; i++) {
        wr32(g + 52 + 4 * i, _DefaultRuneLocale.__runetype[i]);
        wr32(g + 52 + 1024 + 4 * i, (uint32_t)_DefaultRuneLocale.__maplower[i]);
        wr32(g + 52 + 2048 + 4 * i, (uint32_t)_DefaultRuneLocale.__mapupper[i]);
    }
    return g;
}
HOOKN(maskrune, "___maskrune", 0) { RET(___runetype((__darwin_ct_rune_t)AS(0)) & A(1)); }
HOOKN(tolower_, "___tolower", 0) { RET(tolower(AS(0))); }
HOOKN(toupper_, "___toupper", 0) { RET(toupper(AS(0))); }
HOOK(strtol, 0) {
    char *end;
    long v = strtol(S(0), &end, AS(2));
    if (A(1)) wr32(A(1), A(0) + (uint32_t)(end - S(0)));
    if (v > INT32_MAX) v = INT32_MAX;
    if (v < INT32_MIN) v = INT32_MIN;
    RET((int32_t)v);
}
HOOK(atol, 0) { RET((int32_t)atol(S(0))); }
HOOK(strerror, 0) {
    static uint32_t buf;
    if (!buf) buf = gdata_alloc(256, 4);
    snprintf(GP(buf), 256, "%s", strerror(AS(0)));
    RET(buf);
}
HOOK(floor, IMP_FPRET) { RETF(floor(AD(0))); }
HOOK(logf, IMP_FPRET) { RETF(logf(AF(0))); }
HOOKN(isnanf, "___isnanf", 0) { RET(isnan(AF(0))); }

// heapsort with guest comparator (guest memory is sorted in place)
static void gswap(uint32_t a, uint32_t b, uint32_t sz) {
    uint8_t t[256];
    while (sz) {
        uint32_t k = sz < sizeof t ? sz : sizeof t;
        memcpy(t, GP(a), k); memcpy(GP(a), GP(b), k); memcpy(GP(b), t, k);
        a += k; b += k; sz -= k;
    }
}
static int gcmp(Cpu *c, uint32_t fn, uint32_t a, uint32_t b) {
    uint32_t args[2] = { a, b };
    return (int32_t)guest_call(c, fn, 2, args);
}
HOOK(qsort, 0) {
    uint32_t base = A(0), n = A(1), sz = A(2), fn = A(3);
    if (n < 2) return;
    if (n <= 12) {   // insertion sort
        for (uint32_t i = 1; i < n; i++)
            for (uint32_t j = i; j > 0 && gcmp(c, fn, base + (j - 1) * sz, base + j * sz) > 0; j--)
                gswap(base + (j - 1) * sz, base + j * sz, sz);
        return;
    }
    // heapsort
    #define EL(i) (base + (i) * sz)
    for (uint32_t start = n / 2; start-- > 0;) {
        uint32_t root = start;
        for (uint32_t child; (child = 2 * root + 1) < n; root = child) {
            if (child + 1 < n && gcmp(c, fn, EL(child), EL(child + 1)) < 0) child++;
            if (gcmp(c, fn, EL(root), EL(child)) >= 0) break;
            gswap(EL(root), EL(child), sz);
        }
    }
    for (uint32_t end = n - 1; end > 0; end--) {
        gswap(EL(0), EL(end), sz);
        uint32_t root = 0;
        for (uint32_t child; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && gcmp(c, fn, EL(child), EL(child + 1)) < 0) child++;
            if (gcmp(c, fn, EL(root), EL(child)) >= 0) break;
            gswap(EL(root), EL(child), sz);
        }
    }
    #undef EL
}

// ---------------------------------------------------------------------------
// formatted output into memory
// ---------------------------------------------------------------------------
static char *gfmt_alloc(const char *fmt, uint32_t ap, int *len) {
    char small[1];
    int n = gvformat(small, 1, fmt, ap);
    char *b = malloc((size_t)n + 1);
    gvformat(b, (size_t)n + 1, fmt, ap);
    *len = n;
    return b;
}
#define VARARGS(i) (c->esp + 4 + 4 * (i))
HOOK(sprintf, 0) { int n; char *b = gfmt_alloc(S(1), VARARGS(2), &n); memcpy(P(0), b, (size_t)n + 1); free(b); RET(n); }
HOOK(vsprintf, 0) { int n; char *b = gfmt_alloc(S(1), A(2), &n); memcpy(P(0), b, (size_t)n + 1); free(b); RET(n); }
HOOK(snprintf, 0) { RET(gvformat(A(1) ? P(0) : NULL, A(1), S(2), VARARGS(3))); }
HOOK(vsnprintf, 0) { RET(gvformat(A(1) ? P(0) : NULL, A(1), S(2), A(3))); }
HOOK(sscanf, 0) { RET(gvscan(S(0), S(1), VARARGS(2))); }

// ---------------------------------------------------------------------------
// stdio: guest FILE objects are 88-byte blocks; the first three are __sF (stdin/out/err)
// ---------------------------------------------------------------------------
#define GFILE_SZ 88
#define MAX_GFILES 256
static uint32_t gfile_pool;
static FILE *gfile_host[MAX_GFILES];
static void gfile_init(void) {
    if (gfile_pool) return;
    gfile_pool = gdata_alloc(GFILE_SZ * MAX_GFILES, 16);
    gfile_host[0] = stdin; gfile_host[1] = stdout; gfile_host[2] = stderr;
    for (int i = 0; i < 3; i++) wr16(gfile_pool + i * GFILE_SZ + 14, (uint16_t)i);   // _file
}
DATAN(sF, "___sF") { gfile_init(); return gfile_pool; }
static FILE *HF(Cpu *c, uint32_t g) {
    gfile_init();
    uint32_t i = (g - gfile_pool) / GFILE_SZ;
    if (g < gfile_pool || i >= MAX_GFILES || (g - gfile_pool) % GFILE_SZ || !gfile_host[i]) emu_fatal(c, "bad FILE* %08x", g);
    return gfile_host[i];
}
static uint32_t gfile_new(FILE *f) {
    gfile_init();
    for (int i = 3; i < MAX_GFILES; i++)
        if (!gfile_host[i]) {
            gfile_host[i] = f;
            uint32_t g = gfile_pool + i * GFILE_SZ;
            memset(GP(g), 0, GFILE_SZ);
            wr16(g + 14, (uint16_t)fileno(f));
            return g;
        }
    return 0;
}
HOOK(fopen, 0) {
    FILE *f = fopen(S(0), S(1));
    if (g_trace) LOG("[fopen] %s %s -> %p\n", S(0), S(1), (void *)f);
    if (!f) { set_gerrno(c, errno); RET(0); }
    uint32_t g = gfile_new(f);
    if (!g) { fclose(f); set_gerrno(c, EMFILE); }
    RET(g);
}
HOOK(fclose, 0) {
    FILE *f = HF(c, A(0));
    uint32_t i = (A(0) - gfile_pool) / GFILE_SZ;
    if (i >= 3) gfile_host[i] = NULL;
    RET(i >= 3 ? fclose(f) : fflush(f));
}
HOOK(fread, 0) { RET((uint32_t)fread(P(0), A(1), A(2), HF(c, A(3)))); }
HOOK(fwrite, 0) { RET((uint32_t)fwrite(P(0), A(1), A(2), HF(c, A(3)))); }
HOOK(fseek, 0) { RET(fseek(HF(c, A(0)), AS(1), AS(2))); }
HOOK(ftell, 0) { RET((uint32_t)ftell(HF(c, A(0)))); }
HOOK(rewind, 0) { rewind(HF(c, A(0))); }
HOOK(fflush, 0) { RET(A(0) ? fflush(HF(c, A(0))) : fflush(NULL)); }
HOOK(fileno, 0) { RET(fileno(HF(c, A(0)))); }
HOOK(fgets, 0) { RET(fgets(P(0), AS(1), HF(c, A(2))) ? A(0) : 0); }
HOOK(fputs, 0) { RET(fputs(S(0), HF(c, A(1)))); }
HOOK(fputc, 0) { RET(fputc(AS(0), HF(c, A(1)))); }
HOOK(puts, 0) { RET(puts(S(0))); }
HOOK(fprintf, 0) { int n; char *b = gfmt_alloc(S(1), VARARGS(2), &n); fwrite(b, 1, (size_t)n, HF(c, A(0))); free(b); RET(n); }
HOOK(vfprintf, 0) { int n; char *b = gfmt_alloc(S(1), A(2), &n); fwrite(b, 1, (size_t)n, HF(c, A(0))); free(b); RET(n); }
HOOK(printf, 0) { int n; char *b = gfmt_alloc(S(0), VARARGS(1), &n); fwrite(b, 1, (size_t)n, stdout); free(b); RET(n); }
HOOK(tmpnam, 0) {
    static uint32_t buf;
    static int k;
    if (!buf) buf = gdata_alloc(1024, 4);
    uint32_t out = A(0) ? A(0) : buf;
    snprintf(GP(out), 1024, "%s/cod2tmp.%d.%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid(), k++);
    RET(out);
}

// ---------------------------------------------------------------------------
// fds / files / directories
// ---------------------------------------------------------------------------
HOOK(read, 0) { ssize_t r = read(AS(0), P(1), A(2)); ERR(r); RET((int32_t)r); }
HOOK(write, 0) { ssize_t r = write(AS(0), P(1), A(2)); ERR(r); RET((int32_t)r); }
HOOK(close, 0) { int r = close(AS(0)); ERR(r); RET(r); }
HOOK(unlink, 0) { int r = unlink(S(0)); ERR(r); RET(r); }
HOOK(fcntl, 0) {
    int cmd = AS(1);
    if (cmd != F_GETFL && cmd != F_SETFL && cmd != F_GETFD && cmd != F_SETFD) emu_fatal(c, "fcntl cmd %d", cmd);
    int r = fcntl(AS(0), cmd, AS(2));
    ERR(r);
    RET(r);
}
HOOK(ioctl, 0) {
    unsigned long req = A(1);
    if (req == 0xc0086924) {            // SIOCGIFCONF with 32-bit struct ifconf {int len; u32 buf;}
        uint32_t g = A(2);
        int len = (int)rd32(g);
        uint32_t gbuf = rd32(g + 4);
        // ifreq bytes are identical (name[16] + variable-length sockaddr). Modern Macs have many
        // interfaces (IPv6, anpi*, bridges) that overflow the game's 512-byte buffer before the
        // real NIC is reached, so query with a big buffer and keep only what NET_OpenIP uses:
        // AF_INET entries and the AF_LINK entry of each interface that has an AF_INET address.
        static char hb[16384];
        struct ifconf ifc;               // packed struct: assign at runtime (a static initializer breaks ld)
        ifc.ifc_len = sizeof hb;
        ifc.ifc_buf = hb;
        int r = ioctl(AS(0), SIOCGIFCONF, &ifc);
        ERR(r);
        if (r < 0) RET(r);
        #define IFR_NEXT(p) ((p) + 32 + ((unsigned char)(p)[16] > 16 ? (unsigned char)(p)[16] - 16 : 0))
        int out = 0;
        char *dst = len > 0 ? GP(gbuf) : NULL;
        for (char *p = hb; p < hb + ifc.ifc_len; p = IFR_NEXT(p)) {
            int fam = (unsigned char)p[17], keep = fam == AF_INET;
            if (fam == AF_LINK)
                for (char *q = hb; q < hb + ifc.ifc_len && !keep; q = IFR_NEXT(q))
                    keep = (unsigned char)q[17] == AF_INET && !strncmp(p, q, 16);
            int sz = (int)(IFR_NEXT(p) - p);
            if (!keep || out + sz > len) continue;
            memcpy(dst + out, p, (size_t)sz);
            out += sz;
        }
        #undef IFR_NEXT
        wr32(g, (uint32_t)out);
        RET(r);
    }
    if (req == 0xc020690d) {            // OSIOCGIFADDR: same 32-byte ifreq; use the modern request
        int r = ioctl(AS(0), SIOCGIFADDR, P(2));
        ERR(r);
        RET(r);
    }
    if (req != FIONBIO && req != FIONREAD) emu_fatal(c, "ioctl %lx", req);
    int v = (int)rd32(A(2));
    int r = ioctl(AS(0), req, &v);
    ERR(r);
    wr32(A(2), (uint32_t)v);
    RET(r);
}
static void put_stat(uint32_t g, const struct stat *s) {
    memset(GP(g), 0, 96);
    wr32(g + 0, (uint32_t)s->st_dev);
    wr32(g + 4, (uint32_t)s->st_ino);
    wr16(g + 8, s->st_mode);
    wr16(g + 10, s->st_nlink);
    wr32(g + 12, s->st_uid);
    wr32(g + 16, s->st_gid);
    wr32(g + 20, (uint32_t)s->st_rdev);
    wr32(g + 24, (uint32_t)s->st_atimespec.tv_sec); wr32(g + 28, (uint32_t)s->st_atimespec.tv_nsec);
    wr32(g + 32, (uint32_t)s->st_mtimespec.tv_sec); wr32(g + 36, (uint32_t)s->st_mtimespec.tv_nsec);
    wr32(g + 40, (uint32_t)s->st_ctimespec.tv_sec); wr32(g + 44, (uint32_t)s->st_ctimespec.tv_nsec);
    wr64(g + 48, (uint64_t)s->st_size);
    wr64(g + 56, (uint64_t)s->st_blocks);
    wr32(g + 64, (uint32_t)s->st_blksize);
    wr32(g + 68, s->st_flags);
}
HOOK(stat, 0) {
    struct stat s;
    int r = stat(S(0), &s);
    if (r) set_gerrno(c, errno); else put_stat(A(1), &s);
    RET(r);
}
#define HT_DIR 0x44495200
HOOK(opendir, 0) {
    DIR *d = opendir(S(0));
    if (!d) { set_gerrno(c, errno); RET(0); }
    RET(handle_new(d, HT_DIR));
}
HOOK(readdir, 0) {
    // i386 struct dirent (32-bit inode): ino u32, reclen u16, type u8, namlen u8, name[256]
    static uint32_t ent;
    DIR *d = handle_get(A(0), HT_DIR);
    if (!d) RET(0);
    struct dirent *e = readdir(d);
    if (!e) RET(0);
    if (!ent) ent = gdata_alloc(264, 4);
    wr32(ent, (uint32_t)e->d_ino);
    wr16(ent + 4, 264);
    wr8(ent + 6, e->d_type);
    size_t n = e->d_namlen > 255 ? 255 : e->d_namlen;
    wr8(ent + 7, (uint8_t)n);
    memcpy(GP(ent + 8), e->d_name, n);
    wr8(ent + 8 + (uint32_t)n, 0);
    RET(ent);
}
HOOK(closedir, 0) {
    DIR *d = handle_get(A(0), HT_DIR);
    if (!d) RET(-1);
    handle_free(A(0));
    RET(closedir(d));
}

// ---------------------------------------------------------------------------
// time (time_t is 32-bit on i386)
// ---------------------------------------------------------------------------
HOOK(time, 0) {
    uint32_t t = (uint32_t)time(NULL);
    if (A(0)) wr32(A(0), t);
    RET(t);
}
HOOK(gettimeofday, 0) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (A(0)) { wr32(A(0), (uint32_t)tv.tv_sec); wr32(A(0) + 4, (uint32_t)tv.tv_usec); }
    if (A(1)) { wr32(A(1), 0); wr32(A(1) + 4, 0); }
    RET(0);
}
// i386 struct tm: 9 ints, long gmtoff, char *zone (44 bytes)
static uint32_t tm_buf;
static uint32_t put_tm(uint32_t g, const struct tm *t) {
    if (!g) { if (!tm_buf) tm_buf = gdata_alloc(44, 4); g = tm_buf; }
    const int *v = &t->tm_sec;
    for (int i = 0; i < 9; i++) wr32(g + 4 * i, (uint32_t)v[i]);
    wr32(g + 36, (uint32_t)t->tm_gmtoff);
    static uint32_t zone;
    if (!zone) zone = gstrdup(t->tm_zone ? t->tm_zone : "UTC");
    wr32(g + 40, zone);
    return g;
}
static void get_tm(uint32_t g, struct tm *t) {
    memset(t, 0, sizeof *t);
    int *v = &t->tm_sec;
    for (int i = 0; i < 9; i++) v[i] = (int)rd32(g + 4 * i);
    t->tm_gmtoff = (int32_t)rd32(g + 36);
}
HOOK(localtime, 0) { time_t t = (int32_t)rd32(A(0)); struct tm r; localtime_r(&t, &r); RET(put_tm(0, &r)); }
HOOK(gmtime, 0) { time_t t = (int32_t)rd32(A(0)); struct tm r; gmtime_r(&t, &r); RET(put_tm(0, &r)); }
HOOK(mktime, 0) {
    struct tm t; get_tm(A(0), &t);
    time_t r = mktime(&t);
    put_tm(A(0), &t);
    RET((uint32_t)r);
}
static uint32_t asc_buf;
static uint32_t put_asc(const char *s) {
    if (!asc_buf) asc_buf = gdata_alloc(64, 4);
    snprintf(GP(asc_buf), 64, "%s", s ? s : "");
    return asc_buf;
}
HOOK(asctime, 0) { struct tm t; get_tm(A(0), &t); char b[64]; RET(put_asc(asctime_r(&t, b))); }
HOOK(ctime, 0) { time_t t = (int32_t)rd32(A(0)); char b[64]; RET(put_asc(ctime_r(&t, b))); }
HOOK(strftime, 0) {
    struct tm t; get_tm(A(3), &t);
    RET((uint32_t)strftime(P(0), A(1), S(2), &t));
}

// Mac time services. AbsoluteTime is in nanoseconds (as on Intel Macs).
static uint64_t now_ns(void) {
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    return mach_absolute_time() * tb.numer / tb.denom;
}
HOOK(UpTime, 0) { RET64(now_ns()); }
HOOK(TickCount, 0) { RET((uint32_t)(now_ns() * 60 / 1000000000ull)); }
HOOK(Microseconds, 0) { wr64(A(0), now_ns() / 1000); }   // UnsignedWide is {lo, hi} on Intel
HOOK(AddDurationToAbsolute, 0) {
    int32_t d = AS(0);   // >0 milliseconds, <0 microseconds
    uint64_t t = arg64(c, 1);
    RET64(t + (d >= 0 ? (uint64_t)d * 1000000ull : (uint64_t)(-(int64_t)d) * 1000ull));
}
HOOK(MPDelayUntil, 0) {
    uint64_t until = rd64(A(0)), n = now_ns();
    if (until > n) usleep((useconds_t)((until - n) / 1000));
    RET(0);
}
HOOK(OTAtomicAdd32, 0) { RET(__atomic_add_fetch((int32_t *)P(1), AS(0), __ATOMIC_SEQ_CST)); }
HOOK(OTCompareAndSwap32, 0) {
    int32_t expect = AS(0);
    RET(__atomic_compare_exchange_n((int32_t *)P(2), &expect, AS(1), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
}

// ---------------------------------------------------------------------------
// setjmp / longjmp. jmp_buf: ebx esi edi ebp esp eip depth
// ---------------------------------------------------------------------------
static uint32_t rreg(Cpu *c, int r) { uint32_t v = 0; uc_reg_read(cpu_uc(c), r, &v); return v; }
HOOK(setjmp, 0) {
    uint32_t b = A(0);
    wr32(b + 0, rreg(c, UC_X86_REG_EBX));
    wr32(b + 4, rreg(c, UC_X86_REG_ESI));
    wr32(b + 8, rreg(c, UC_X86_REG_EDI));
    wr32(b + 12, rreg(c, UC_X86_REG_EBP));
    wr32(b + 16, c->esp + 4);         // esp after the thunk returns
    wr32(b + 20, rd32(c->esp));       // return address
    wr32(b + 24, (uint32_t)c->depth);
    RET(0);
}
HOOK(longjmp, 0) {
    uint32_t b = A(0), v = A(1) ? A(1) : 1;
    if (rd32(b + 24) & 0x80000000u) recomp_longjmp(c, b, v);   // set by lifted code (src/recomp.c)
    if (rd32(b + 24) != (uint32_t)c->depth) emu_fatal(c, "longjmp across host frames (depth %u -> %d)", rd32(b + 24), c->depth);
    uint32_t regs[6] = { rd32(b), rd32(b + 4), rd32(b + 8), rd32(b + 12), rd32(b + 16), rd32(b + 20) };
    uc_reg_write(cpu_uc(c), UC_X86_REG_EBX, &regs[0]);
    uc_reg_write(cpu_uc(c), UC_X86_REG_ESI, &regs[1]);
    uc_reg_write(cpu_uc(c), UC_X86_REG_EDI, &regs[2]);
    uc_reg_write(cpu_uc(c), UC_X86_REG_EBP, &regs[3]);
    uc_reg_write(cpu_uc(c), UC_X86_REG_ESP, &regs[4]);
    uc_reg_write(cpu_uc(c), UC_X86_REG_EAX, &v);
    uc_reg_write(cpu_uc(c), UC_X86_REG_EIP, &regs[5]);
    c->regs_dirty = 1;
}

// ---------------------------------------------------------------------------
// pthreads
// ---------------------------------------------------------------------------
#define HT_MUTEX 0x4d545800
#define MUTEX_MAGIC 0x48545843u   // our "initialized" signature in word 0
static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t *gmutex(uint32_t g, int type) {
    if (rd32(g) == MUTEX_MAGIC) return handle_get(rd32(g + 4), HT_MUTEX);
    pthread_mutex_lock(&init_lock);
    if (rd32(g) != MUTEX_MAGIC) {   // static initializer or never initialised
        pthread_mutex_t *m = malloc(sizeof *m);
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, type);
        pthread_mutex_init(m, &a);
        pthread_mutexattr_destroy(&a);
        wr32(g + 4, handle_new(m, HT_MUTEX));
        __atomic_store_n((uint32_t *)GP(g), MUTEX_MAGIC, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&init_lock);
    return handle_get(rd32(g + 4), HT_MUTEX);
}
HOOK(pthread_mutexattr_init, 0) { wr32(A(0), 0x4d545841); wr32(A(0) + 4, PTHREAD_MUTEX_DEFAULT); RET(0); }
HOOK(pthread_mutexattr_destroy, 0) { RET(0); }
HOOK(pthread_mutexattr_settype, 0) { wr32(A(0) + 4, A(1)); RET(0); }
HOOK(pthread_mutex_init, 0) {
    wr32(A(0), 0);
    gmutex(A(0), A(1) ? (int)rd32(A(1) + 4) : PTHREAD_MUTEX_DEFAULT);
    RET(0);
}
HOOK(pthread_mutex_destroy, 0) {
    if (rd32(A(0)) == MUTEX_MAGIC) {
        pthread_mutex_t *m = handle_get(rd32(A(0) + 4), HT_MUTEX);
        handle_free(rd32(A(0) + 4));
        if (m) { pthread_mutex_destroy(m); free(m); }
        wr32(A(0), 0);
    }
    RET(0);
}
HOOK(pthread_mutex_lock, 0) { RET(pthread_mutex_lock(gmutex(A(0), PTHREAD_MUTEX_DEFAULT))); }
HOOK(pthread_mutex_unlock, 0) { RET(pthread_mutex_unlock(gmutex(A(0), PTHREAD_MUTEX_DEFAULT))); }

typedef struct { uint32_t fn, arg, stack_lo, stack_hi; uint32_t self; } GThread;
#define HT_THREAD 0x54485200
static uint32_t main_thread_handle;
static __thread uint32_t self_handle;
static void *thread_main(void *p) {
    GThread *t = p;
    Cpu *c = cpu_new(t->stack_lo, t->stack_hi);
    cur_cpu = c;
    self_handle = t->self;
    uint32_t a[1] = { t->arg };
    guest_call(c, t->fn, 1, a);
    return NULL;
}
HOOK(pthread_create, 0) {
    GThread *t = calloc(1, sizeof *t);
    t->fn = A(2); t->arg = A(3);
    const uint32_t ssz = 4u << 20;
    t->stack_lo = gmalloc(ssz);
    t->stack_hi = (t->stack_lo + ssz) & ~15u;
    t->self = handle_new(t, HT_THREAD);
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int r = pthread_create(&th, &at, thread_main, t);
    pthread_attr_destroy(&at);
    if (A(0)) wr32(A(0), t->self);
    LOG("[thread] created guest thread fn=%s\n", sym_name(t->fn, NULL));
    RET(r);
}
// a host-created thread (e.g. the CoreAudio render thread) that is about to run guest code
void guest_thread_attach(void) {
    if (!self_handle) self_handle = handle_new(NULL, HT_THREAD);
}
HOOK(pthread_self, 0) {
    if (!self_handle) self_handle = main_thread_handle = handle_new(NULL, HT_THREAD);
    RET(self_handle);
}
HOOK(pthread_main_np, 0) { RET(pthread_main_np()); }

// ---------------------------------------------------------------------------
// regex (only used by the bundled libwww). i386 regex_t: magic, nsub, endp, guts(16 bytes)
// ---------------------------------------------------------------------------
#define HT_REGEX 0x52455800
HOOK(regcomp, 0) {
    regex_t *r = calloc(1, sizeof *r);
    int e = regcomp(r, S(1), AS(2));
    if (e) { free(r); RET(e); }
    wr32(A(0), 0xf265); wr32(A(0) + 4, (uint32_t)r->re_nsub); wr32(A(0) + 8, 0);
    wr32(A(0) + 12, handle_new(r, HT_REGEX));
    RET(0);
}
HOOK(regexec, 0) {
    regex_t *r = handle_get(rd32(A(0) + 12), HT_REGEX);
    if (!r) RET(REG_BADPAT);
    RET(regexec(r, S(1), A(2), A(2) ? P(3) : NULL, AS(4)));   // regmatch_t: two 64-bit off_t, same layout
}
HOOK(regfree, 0) {
    regex_t *r = handle_get(rd32(A(0) + 12), HT_REGEX);
    if (r) { regfree(r); free(r); handle_free(rd32(A(0) + 12)); }
}
HOOK(regerror, 0) {
    char b[256];
    size_t n = regerror(AS(0), NULL, b, sizeof b);
    if (A(3)) snprintf(P(2), A(3), "%s", b);
    RET((uint32_t)n);
}

// ---------------------------------------------------------------------------
// dynamic loading: guest dlsym resolves against our import registry
// ---------------------------------------------------------------------------
#define HT_DL 0x444c0000
HOOK(dlopen, 0) {
    if (A(0) && strstr(S(0), "/pb/")) RET(0);   // PunkBuster modules: native code, unusable -> PB off
    LOG("[dlopen] %s\n", A(0) ? S(0) : "(null)");
    RET(handle_new(NULL, HT_DL));
}
HOOK(dlclose, 0) { RET(0); }
HOOK(dlsym, 0) {
    char name[256];
    snprintf(name, sizeof name, "_%s", S(1));
    uint32_t t = import_thunk(name);
    LOG("[dlsym] %s -> %08x\n", name, t);
    RET(t);
}
