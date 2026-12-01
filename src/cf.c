// cod2 native arm64 runner — CoreFoundation bridge.
// Guest CF objects are opaque handles that map to real host CF objects. The map keeps one retain
// on every host object it has seen, so a host pointer always maps to the same handle (identity is
// preserved and handles never dangle; the few objects the game creates are leaked by design).
// Constant strings (CFSTR) live in the game's __cfstring section: {isa, flags, cstr, len}.
#include "emu.h"
#include "macglue.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <pthread.h>
#include <unistd.h>

#define HT_CF 0x43460000
static CFMutableDictionaryRef host2h;   // host ptr -> handle
static CFMutableDictionaryRef const2h;  // guest __cfstring address -> host CFString
static pthread_mutex_t cf_lock = PTHREAD_MUTEX_INITIALIZER;

static void cf_init(void) {
    if (host2h) return;
    host2h = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
    const2h = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
}

uint32_t cf_put(CFTypeRef o, int owned) {
    if (!o) return 0;
    pthread_mutex_lock(&cf_lock);
    cf_init();
    uint32_t h = (uint32_t)(uintptr_t)CFDictionaryGetValue(host2h, o);
    if (!h) {
        h = handle_new((void *)o, HT_CF);
        CFDictionarySetValue(host2h, o, (void *)(uintptr_t)h);
        if (!owned) CFRetain(o);   // the map owns one reference
    } else if (owned) {
        CFRelease(o);              // map already holds one; drop the extra the caller handed us
    }
    pthread_mutex_unlock(&cf_lock);
    return h;
}

static uint32_t cfstr_class;
CFTypeRef cf_get(uint32_t g) {
    if (!g) return NULL;
    void *p = handle_get(g, HT_CF);
    if (p) return p;
    if (!cfstr_class) cfstr_class = data_addr("___CFConstantStringClassReference");
    if (g >= GUEST_HANDLES && g < GUEST_HANDLES + GUEST_HANDLES_SZ) return NULL;
    if (rd32(g) == cfstr_class) {
        pthread_mutex_lock(&cf_lock);
        cf_init();
        CFStringRef s = CFDictionaryGetValue(const2h, (void *)(uintptr_t)g);
        if (!s) {
            const char *cs = GPn(rd32(g + 8));
            uint32_t len = rd32(g + 12);
            s = CFStringCreateWithBytes(NULL, (const UInt8 *)cs, len, kCFStringEncodingMacRoman, false);
            CFDictionarySetValue(const2h, (void *)(uintptr_t)g, s);
        }
        pthread_mutex_unlock(&cf_lock);
        return s;
    }
    LOG("[cf] unknown CF object %08x (word0 %08x)\n", g, rd32(g));
    return NULL;
}
static int cf_is_const(uint32_t g) { return g && !handle_get(g, HT_CF); }

char *cf_cstr(CFStringRef s) {   // malloc'd UTF-8 copy
    if (!s) return strdup("");
    CFIndex n = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
    char *b = malloc((size_t)n);
    if (!CFStringGetCString(s, b, n, kCFStringEncodingUTF8)) b[0] = 0;
    return b;
}

// ---------------------------------------------------------------------------
// the application bundle (the original .app, for Info.plist / localized strings)
// ---------------------------------------------------------------------------
CFBundleRef app_bundle(void) {
    static CFBundleRef b;
    if (!b) {
        CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)g_app_path, (CFIndex)strlen(g_app_path), true);
        b = CFBundleCreate(NULL, u);
        CFRelease(u);
        if (!b) LOG("[cf] cannot open bundle %s\n", g_app_path);
    }
    return b;
}
static CFStringRef app_id(void) {
    CFStringRef id = app_bundle() ? CFBundleGetIdentifier(app_bundle()) : NULL;
    return id ? id : CFSTR("com.aspyr.callofduty2mp");
}

DATAN(cfstr_isa, "___CFConstantStringClassReference") { return gdata_alloc(64, 16); }
DATAN(pref_curapp, "_kCFPreferencesCurrentApplication") {
    uint32_t g = gdata_alloc(4, 4);
    wr32(g, cf_put(app_id(), 0));
    return g;
}

// ---------------------------------------------------------------------------
// generic
// ---------------------------------------------------------------------------
HOOK(CFRelease, IMP_QUIET) { if (!cf_is_const(A(0)) && cf_get(A(0))) CFRelease(cf_get(A(0))); }
HOOK(CFRetain, IMP_QUIET) { if (!cf_is_const(A(0)) && cf_get(A(0))) CFRetain(cf_get(A(0))); RET(A(0)); }
HOOK(CFGetTypeID, 0) { CFTypeRef o = cf_get(A(0)); RET(o ? CFGetTypeID(o) : 0); }
HOOK(CFStringGetTypeID, 0) { RET(CFStringGetTypeID()); }
HOOK(CFNumberGetTypeID, 0) { RET(CFNumberGetTypeID()); }
HOOK(CFBooleanGetTypeID, 0) { RET(CFBooleanGetTypeID()); }
HOOK(CFDataGetTypeID, 0) { RET(CFDataGetTypeID()); }

// ---------------------------------------------------------------------------
// strings
// ---------------------------------------------------------------------------
HOOK(CFStringCreateWithCString, 0) {
    RET(cf_put(CFStringCreateWithCString(NULL, S(1), A(2)), 1));
}
HOOK(CFStringCreateWithCharacters, 0) {
    RET(cf_put(CFStringCreateWithCharacters(NULL, (const UniChar *)P(1), AS(2)), 1));
}
HOOK(CFStringGetCString, 0) {
    CFStringRef s = cf_get(A(0));
    RET(s && CFStringGetCString(s, P(1), AS(2), A(3)));
}
HOOK(CFStringGetPascalString, 0) {
    CFStringRef s = cf_get(A(0));
    RET(s && CFStringGetPascalString(s, P(1), AS(2), A(3)));
}
HOOK(CFStringGetLength, 0) { CFStringRef s = cf_get(A(0)); RET(s ? CFStringGetLength(s) : 0); }
HOOK(StringToNum, 0) {
    const uint8_t *p = P(0);
    char b[256];
    memcpy(b, p + 1, p[0]);
    b[p[0]] = 0;
    wr32(A(1), (uint32_t)strtol(b, NULL, 10));
}

// CFStringCreateWithFormat(alloc, options, format, ...): %@ plus ordinary printf conversions
static CFStringRef cf_format(CFStringRef fmt, uint32_t ap) {
    char *f = cf_cstr(fmt);
    size_t cap = 256, n = 0;
    char *out = malloc(cap);
    #define PUT(s, l) do { size_t _l = (l); while (n + _l + 1 > cap) out = realloc(out, cap *= 2); memcpy(out + n, (s), _l); n += _l; } while (0)
    for (const char *p = f; *p;) {
        if (*p != '%') { PUT(p, 1); p++; continue; }
        const char *st = p++;
        while (*p && strchr("-+ #0123456789.*hlqLjzt", *p)) p++;
        if (!*p) break;
        char conv = *p++;
        if (conv == '%') { PUT("%", 1); continue; }
        if (conv == '@') {
            CFTypeRef o = cf_get(rd32(ap)); ap += 4;
            CFStringRef d = o ? (CFGetTypeID(o) == CFStringGetTypeID() ? CFRetain(o) : CFCopyDescription(o)) : CFSTR("(null)");
            char *s = cf_cstr(d);
            PUT(s, strlen(s));
            free(s);
            if (o) CFRelease(d);
            continue;
        }
        char spec[32];
        size_t sl = (size_t)(p - st) < sizeof spec - 1 ? (size_t)(p - st) : sizeof spec - 1;
        memcpy(spec, st, sl); spec[sl] = 0;
        char tmp[512];
        int k = gvformat(tmp, sizeof tmp, spec, ap);
        PUT(tmp, k < (int)sizeof tmp ? (size_t)k : sizeof tmp - 1);
        int wide = strchr("eEfFgGaA", conv) || strstr(spec, "ll") || strstr(spec, "q");
        ap += wide ? 8 : 4;
    }
    out[n] = 0;
    CFStringRef r = CFStringCreateWithCString(NULL, out, kCFStringEncodingUTF8);
    free(out);
    free(f);
    return r;
}
HOOK(CFStringCreateWithFormat, 0) { RET(cf_put(cf_format(cf_get(A(2)), c->esp + 16), 1)); }

// ---------------------------------------------------------------------------
// numbers, data, collections
// ---------------------------------------------------------------------------
HOOK(CFNumberGetValue, 0) {
    CFNumberRef n = cf_get(A(0));
    uint32_t t = A(1), out = A(2);
    if (!n) RET(0);
    switch (t) {
    case kCFNumberSInt8Type: case kCFNumberCharType: { int8_t v; Boolean r = CFNumberGetValue(n, kCFNumberSInt8Type, &v); wr8(out, (uint8_t)v); RET(r); }
    case kCFNumberSInt16Type: case kCFNumberShortType: { int16_t v; Boolean r = CFNumberGetValue(n, kCFNumberSInt16Type, &v); wr16(out, (uint16_t)v); RET(r); }
    case kCFNumberSInt64Type: case kCFNumberLongLongType: { int64_t v; Boolean r = CFNumberGetValue(n, kCFNumberSInt64Type, &v); wr64(out, (uint64_t)v); RET(r); }
    case kCFNumberFloat32Type: case kCFNumberFloatType: case kCFNumberCGFloatType: { float v; Boolean r = CFNumberGetValue(n, kCFNumberFloat32Type, &v); memcpy(GP(out), &v, 4); RET(r); }
    case kCFNumberFloat64Type: case kCFNumberDoubleType: { double v; Boolean r = CFNumberGetValue(n, kCFNumberFloat64Type, &v); memcpy(GP(out), &v, 8); RET(r); }
    default: { int32_t v; Boolean r = CFNumberGetValue(n, kCFNumberSInt32Type, &v); wr32(out, (uint32_t)v); RET(r); }   // int/long/CFIndex: 32-bit on i386
    }
}
HOOK(CFNumberCreate, 0) {
    uint32_t t = A(1);
    CFNumberRef n;
    switch (t) {
    case kCFNumberSInt8Type: case kCFNumberCharType: { int8_t v = (int8_t)rd8(A(2)); n = CFNumberCreate(NULL, kCFNumberSInt8Type, &v); break; }
    case kCFNumberSInt16Type: case kCFNumberShortType: { int16_t v = (int16_t)rd16(A(2)); n = CFNumberCreate(NULL, kCFNumberSInt16Type, &v); break; }
    case kCFNumberSInt64Type: case kCFNumberLongLongType: { int64_t v = (int64_t)rd64(A(2)); n = CFNumberCreate(NULL, kCFNumberSInt64Type, &v); break; }
    case kCFNumberFloat32Type: case kCFNumberFloatType: case kCFNumberCGFloatType: n = CFNumberCreate(NULL, kCFNumberFloat32Type, P(2)); break;
    case kCFNumberFloat64Type: case kCFNumberDoubleType: n = CFNumberCreate(NULL, kCFNumberFloat64Type, P(2)); break;
    default: { int32_t v = (int32_t)rd32(A(2)); n = CFNumberCreate(NULL, kCFNumberSInt32Type, &v); break; }
    }
    RET(cf_put(n, 1));
}
// CFData bytes must be visible to the guest: keep one guest copy per data object
static CFMutableDictionaryRef data_copies;
HOOK(CFDataGetBytePtr, 0) {
    CFDataRef d = cf_get(A(0));
    if (!d) RET(0);
    pthread_mutex_lock(&cf_lock);
    if (!data_copies) data_copies = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
    uint32_t g = (uint32_t)(uintptr_t)CFDictionaryGetValue(data_copies, d);
    if (!g) {
        CFIndex n = CFDataGetLength(d);
        g = gmalloc((uint32_t)n + 1);
        memcpy(GP(g), CFDataGetBytePtr(d), (size_t)n);
        CFDictionarySetValue(data_copies, d, (void *)(uintptr_t)g);
    }
    pthread_mutex_unlock(&cf_lock);
    RET(g);
}
HOOK(CFDataGetLength, 0) { CFDataRef d = cf_get(A(0)); RET(d ? CFDataGetLength(d) : 0); }
HOOK(CFDictionaryGetValue, 0) {
    CFDictionaryRef d = cf_get(A(0));
    CFTypeRef k = cf_get(A(1));
    RET(d && k ? cf_put(CFDictionaryGetValue(d, k), 0) : 0);
}
HOOK(CFArrayGetCount, 0) { CFArrayRef a = cf_get(A(0)); RET(a ? CFArrayGetCount(a) : 0); }
HOOK(CFArrayGetValueAtIndex, 0) {
    CFArrayRef a = cf_get(A(0));
    RET(a ? cf_put(CFArrayGetValueAtIndex(a, AS(1)), 0) : 0);
}

// ---------------------------------------------------------------------------
// preferences (stored under the original bundle id in ~/Library/Preferences)
// ---------------------------------------------------------------------------
static CFStringRef pref_app(uint32_t g) {
    CFStringRef s = cf_get(g);
    return s ? s : app_id();
}
HOOK(CFPreferencesCopyAppValue, 0) {
    CFTypeRef k = cf_get(A(0));
    RET(k ? cf_put(CFPreferencesCopyAppValue(k, pref_app(A(1))), 1) : 0);
}
HOOK(CFPreferencesSetAppValue, 0) {
    CFTypeRef k = cf_get(A(0));
    if (k) CFPreferencesSetAppValue(k, cf_get(A(1)), pref_app(A(2)));
}
HOOK(CFPreferencesAppSynchronize, 0) { RET(CFPreferencesAppSynchronize(pref_app(A(0)))); }

// ---------------------------------------------------------------------------
// bundles and URLs
// ---------------------------------------------------------------------------
HOOK(CFBundleGetMainBundle, 0) { RET(cf_put(app_bundle(), 0)); }
HOOK(CFBundleCopyLocalizedString, 0) {
    CFBundleRef b = (CFBundleRef)cf_get(A(0));
    CFStringRef key = cf_get(A(1)), val = cf_get(A(2)), tab = cf_get(A(3));
    CFStringRef r = b && key ? CFBundleCopyLocalizedString(b, key, val, tab) : (key ? CFRetain(key) : NULL);
    RET(cf_put(r, 1));
}
HOOK(CFBundleCopyExecutableURL, 0) {
    CFBundleRef b = (CFBundleRef)cf_get(A(0));
    RET(b ? cf_put(CFBundleCopyExecutableURL(b), 1) : 0);
}
HOOK(CFBundleCopyResourceURL, 0) {
    CFBundleRef b = (CFBundleRef)cf_get(A(0));
    RET(b ? cf_put(CFBundleCopyResourceURL(b, cf_get(A(1)), cf_get(A(2)), cf_get(A(3))), 1) : 0);
}
HOOK(CFURLGetFSRef, 0) {
    CFURLRef u = cf_get(A(0));
    char path[PATH_MAX];
    if (!u || !CFURLGetFileSystemRepresentation(u, true, (UInt8 *)path, sizeof path)) RET(0);
    if (access(path, F_OK)) RET(0);
    fsref_set(A(1), path);
    RET(1);
}
HOOK(CFURLCreateFromFSRef, 0) {
    const char *p = fsref_path(A(1));
    if (!p) RET(0);
    RET(cf_put(CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)p, (CFIndex)strlen(p), false), 1));
}
HOOK(CFURLCreateWithBytes, 0) {
    CFURLRef base = cf_get(A(4));
    RET(cf_put(CFURLCreateWithBytes(NULL, (const UInt8 *)P(1), AS(2), A(3), base), 1));
}
HOOK(LSOpenCFURLRef, 0) {
    CFURLRef u = cf_get(A(0));
    if (A(1)) wr32(A(1), 0);
    char *s = u ? cf_cstr(CFURLGetString(u)) : strdup("");
    LOG("[ls] open URL %s (not opened)\n", s);
    free(s);
    RET(0);
}
