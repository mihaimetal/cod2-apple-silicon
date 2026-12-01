// cod2 native arm64 runner — File Manager subset, MacFolders overrides, Gestalt, process manager.
// The game locates its data through FSRef/FSSpec/dirID APIs. Rather than emulate HFS catalogs,
// the MacFolders helpers in the game are replaced with host versions that use plain paths, and
// FSRef/FSSpec values carry an interned host path.
#include "emu.h"
#include "macglue.h"
#include <pthread.h>
#include <unistd.h>
#include <libgen.h>
#include <fts.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

enum { kNoErr = 0, kFnfErr = -43, kNsvErr = -35, kParamErr = -50, kUndefSel = -5551 };
#define noErr kNoErr
#define fnfErr kFnfErr
#define nsvErr kNsvErr
#define paramErr kParamErr
#define gestaltUndefSelectorErr kUndefSel

// ---------------------------------------------------------------------------
// interned paths
// ---------------------------------------------------------------------------
#define HT_PATH 0x50415400
#define REF_MAGIC 0x50415448u   // 'PATH'
static pthread_mutex_t path_lock = PTHREAD_MUTEX_INITIALIZER;
static CFMutableDictionaryRef path_ids;   // CFString path -> handle
static uint32_t path_intern(const char *path) {
    char clean[PATH_MAX];
    snprintf(clean, sizeof clean, "%s", path);
    size_t n = strlen(clean);
    while (n > 1 && clean[n - 1] == '/') clean[--n] = 0;
    CFStringRef k = CFStringCreateWithCString(NULL, clean, kCFStringEncodingUTF8);
    pthread_mutex_lock(&path_lock);
    if (!path_ids) path_ids = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, NULL);
    uint32_t h = (uint32_t)(uintptr_t)CFDictionaryGetValue(path_ids, k);
    if (!h) {
        h = handle_new(strdup(clean), HT_PATH);
        CFDictionarySetValue(path_ids, k, (void *)(uintptr_t)h);
    }
    pthread_mutex_unlock(&path_lock);
    CFRelease(k);
    return h;
}
static const char *path_of(uint32_t h) { return handle_get(h, HT_PATH); }

void fsref_set(uint32_t ref, const char *path) {
    memset(GP(ref), 0, 80);
    wr32(ref, REF_MAGIC);
    wr32(ref + 4, path_intern(path));
}
const char *fsref_path(uint32_t ref) {
    if (!ref || rd32(ref) != REF_MAGIC) return NULL;
    return path_of(rd32(ref + 4));
}
// FSSpec: vRefNum i16 @0, parID i32 @2, name Str63 @6. We store vRefNum = 0x7ffe and the full path handle in parID.
void fsspec_set(uint32_t spec, const char *path) {
    memset(GP(spec), 0, 70);
    wr16(spec, 0x7ffe);
    wr32(spec + 2, path_intern(path));
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t n = strlen(b) > 63 ? 63 : strlen(b);
    wr8(spec + 6, (uint8_t)n);
    memcpy(GP(spec + 7), b, n);
}
const char *fsspec_path(uint32_t spec) {
    if (!spec || rd16(spec) != 0x7ffe) return NULL;
    return path_of(rd32(spec + 2));
}

static void path_join(char *out, size_t n, const char *dir, const char *name) {
    while (*name == '/' || *name == '\\') name++;
    snprintf(out, n, "%s/%s", dir, name);
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
}
static int exists(const char *p) { struct stat s; return stat(p, &s) == 0; }
static const char *app_folder(void) {
    static char d[PATH_MAX];
    if (!d[0]) { snprintf(d, sizeof d, "%s", g_app_path); char *s = strrchr(d, '/'); if (s) *s = 0; }
    return d;
}

// ---------------------------------------------------------------------------
// MacFolders overrides (game helpers)
// ---------------------------------------------------------------------------
static int copy_out(uint32_t out, int n, const char *s) {
    if ((int)strlen(s) + 1 > n) return paramErr;
    strcpy(GP(out), s);
    return noErr;
}
GHOOK(mf_data_path, "__ZN10MacFolders17GetDataFolderPathEPci", 0) { RET(copy_out(A(0), AS(1), g_data_path)); }
GHOOK(mf_data_item_path, "__ZN10MacFolders21GetDataFolderItemPathEPKcPci", 0) {
    char p[PATH_MAX]; path_join(p, sizeof p, g_data_path, S(0));
    RET(copy_out(A(1), AS(2), p));
}
GHOOK(mf_app_item_path, "__ZN10MacFolders28GetApplicationFolderItemPathEPKcPci", 0) {
    char p[PATH_MAX]; path_join(p, sizeof p, app_folder(), S(0));
    RET(copy_out(A(1), AS(2), p));
}
GHOOK(mf_data_item_ref, "__ZN10MacFolders20GetDataFolderItemRefEPKcR5FSRef", 0) {
    char p[PATH_MAX]; path_join(p, sizeof p, g_data_path, S(0));
    if (!exists(p)) RET(fnfErr);
    fsref_set(A(1), p);
    RET(noErr);
}
GHOOK(mf_app_item_ref, "__ZN10MacFolders27GetApplicationFolderItemRefEPKcR5FSRef", 0) {
    char p[PATH_MAX]; path_join(p, sizeof p, app_folder(), S(0));
    if (!exists(p)) RET(fnfErr);
    fsref_set(A(1), p);
    RET(noErr);
}
GHOOK(mf_app_ref, "__ZN10MacFolders17GetApplicationRefER5FSRef", 0) { fsref_set(A(0), g_app_path); RET(noErr); }
GHOOK(mf_data_id, "__ZN10MacFolders15GetDataFolderIDEv", 0) { RET(exists(g_data_path) ? path_intern(g_data_path) : 0); }
GHOOK(mf_exe_id, "__ZN10MacFolders21GetExecutableFolderIDEv", 0) { RET(path_intern(app_folder())); }
GHOOK(mf_vrefnum, "__ZN10MacFolders21GetApplicationVRefNumEv", 0) { RET((uint16_t)-100); }
GHOOK(mfiles_rmdir, "__ZN8MacFiles16RemoveDirectoryAEPKc", 0) {
    char *paths[2] = { (char *)S(0), NULL };
    FTS *f = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
    if (!f) RET(0);
    int ok = 1;
    for (FTSENT *e; (e = fts_read(f));) {
        if (e->fts_info == FTS_DP) ok &= rmdir(e->fts_path) == 0;
        else if (e->fts_info == FTS_F || e->fts_info == FTS_SL || e->fts_info == FTS_SLNONE) ok &= unlink(e->fts_path) == 0;
    }
    fts_close(f);
    RET(ok);
}
// Win32-style directory search helper; nothing on the MP path should need it (Sys_ListFiles uses opendir)
GHOOK(find_first, "_FindFirstFileA", 0) {
    LOG("[files] FindFirstFileA(%s) not supported\n", S(0));
    RET(0xFFFFFFFFu);
}

// ---------------------------------------------------------------------------
// File Manager
// ---------------------------------------------------------------------------
HOOK(FSPathMakeRef, 0) {
    struct stat s;
    if (stat(S(0), &s)) RET(fnfErr);
    fsref_set(A(1), S(0));
    if (A(2)) wr8(A(2), S_ISDIR(s.st_mode));
    RET(noErr);
}
HOOK(FSRefMakePath, 0) {
    const char *p = fsref_path(A(0));
    if (!p) RET(paramErr);
    if (strlen(p) + 1 > A(2)) RET(-2110);   // pathTooLongErr
    strcpy(P(1), p);
    RET(noErr);
}
HOOK(FSGetCatalogInfo, 0) {
    // FSGetCatalogInfo(ref, whichInfo, catalogInfo*, outName HFSUniStr255*, fsSpec*, parentRef*)
    const char *p = fsref_path(A(0));
    if (!p) RET(paramErr);
    struct stat s;
    if (stat(p, &s)) RET(fnfErr);
    char parent[PATH_MAX];
    snprintf(parent, sizeof parent, "%s", p);
    char *sl = strrchr(parent, '/');
    if (sl && sl != parent) *sl = 0; else strcpy(parent, "/");
    if (A(2)) {   // FSCatalogInfo, 144 bytes, mac68k alignment
        uint32_t ci = A(2);
        memset(GP(ci), 0, 144);
        wr16(ci + 0, S_ISDIR(s.st_mode) ? 0x10 : 0);
        wr16(ci + 2, (uint16_t)-100);
        wr32(ci + 4, path_intern(parent));
        wr32(ci + 8, path_intern(p));
        wr64(ci + 104, (uint64_t)s.st_size);
        wr64(ci + 112, (uint64_t)s.st_blocks * 512);
        wr32(ci + 136, 0);
    }
    if (A(3)) {   // HFSUniStr255
        const char *b = strrchr(p, '/'); b = b ? b + 1 : p;
        CFStringRef n = CFStringCreateWithCString(NULL, b, kCFStringEncodingUTF8);
        CFIndex len = n ? CFStringGetLength(n) : 0;
        if (len > 255) len = 255;
        wr16(A(3), (uint16_t)len);
        if (n) { CFStringGetCharacters(n, CFRangeMake(0, len), (UniChar *)GP(A(3) + 2)); CFRelease(n); }
    }
    if (A(4)) fsspec_set(A(4), p);
    if (A(5)) fsref_set(A(5), parent);
    RET(noErr);
}
HOOK(FSpMakeFSRef, 0) {
    const char *p = fsspec_path(A(0));
    if (!p) RET(paramErr);
    if (!exists(p)) RET(fnfErr);
    fsref_set(A(1), p);
    RET(noErr);
}
HOOK(FSDeleteObject, 0) {
    const char *p = fsref_path(A(0));
    if (!p) RET(paramErr);
    RET(remove(p) ? -47 : noErr);   // fBsyErr-ish on failure
}
HOOK(FSGetVolumeInfo, 0) { RET(nsvErr); }   // only used for the "running from disc" check

// ---------------------------------------------------------------------------
// process manager
// ---------------------------------------------------------------------------
HOOK(GetCurrentProcess, 0) { wr32(A(0), 0); wr32(A(0) + 4, 2); RET(noErr); }   // kCurrentProcess
HOOK(GetProcessBundleLocation, 0) { fsref_set(A(1), g_app_path); RET(noErr); }
HOOK(GetNextProcess, 0) { RET(-600); }   // procNotFound: no other processes visible
HOOK(SetFrontProcess, 0) { RET(noErr); }
HOOK(GetProcessInformation, 0) { RET(-600); }

// ---------------------------------------------------------------------------
// Gestalt
// ---------------------------------------------------------------------------
#define FC(a, b, c_, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c_) << 8 | (uint32_t)(d))
HOOK(Gestalt, 0) {
    uint32_t sel = A(0), out = A(1);
    int32_t v;
    uint64_t mem = 0; size_t l = sizeof mem;
    switch (sel) {
    case FC('s','y','s','v'): v = 0x1049; break;       // report 10.4.9 (BCD), what the game was built for
    case FC('s','y','s','1'): v = 10; break;
    case FC('s','y','s','2'): v = 4; break;
    case FC('s','y','s','3'): v = 9; break;
    case FC('s','y','s','a'): v = 10; break;           // gestaltIntel
    case FC('c','p','u','t'): v = 0; break;
    case FC('q','t','i','m'): v = 0x07600000; break;   // QuickTime 7.6
    case FC('r','a','m',' '): case FC('p','r','a','m'): case FC('l','r','a','m'):
        sysctlbyname("hw.memsize", &mem, &l, NULL, 0);
        v = mem > 0x7FFFFFFF ? 0x7FFFFFFF : (int32_t)mem; break;
    case FC('p','c','l','k'): case FC('p','c','l','2'): v = 2000000000; break;
    case FC('m','c','l','k'): v = 800; break;
    case FC('b','c','l','k'): v = 200000000; break;
    case FC('n','c','p','u'): v = 4; break;
    case FC('a','p','p','r'): v = 1; break;
    default:
        LOG("[gestalt] unknown selector '%c%c%c%c'\n", sel >> 24, sel >> 16 & 255, sel >> 8 & 255, sel & 255);
        RET((uint16_t)gestaltUndefSelectorErr);
    }
    if (out) wr32(out, (uint32_t)v);
    RET(noErr);
}
