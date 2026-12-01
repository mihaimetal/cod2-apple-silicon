// printf/scanf for guest varargs (i386 cdecl: ints 4 bytes, long 4, long long 8, double 8)
#include "emu.h"
#include <ctype.h>
#include <stdarg.h>
#include <math.h>

// Formats into out (size n, always NUL-terminated if n>0); returns the would-be length like vsnprintf.
int gvformat(char *out, size_t n, const char *fmt, uint32_t ap) {
    size_t len = 0;
#define PUTS(s, k) do { size_t _k = (k); if (len < n) { size_t _c = len + _k < n ? _k : n - 1 - len; if (len + _k >= n && n) _c = n - 1 - len; memcpy(out + len, (s), _c); } len += _k; } while (0)
    char spec[64], tmp[512];
    const char *p = fmt;
    while (*p) {
        if (*p != '%') {
            const char *q = strchr(p, '%');
            size_t k = q ? (size_t)(q - p) : strlen(p);
            PUTS(p, k);
            p += k;
            continue;
        }
        // parse %[flags][width][.prec][len]conv
        const char *start = p++;
        int si = 0;
        spec[si++] = '%';
        while (*p && strchr("-+ #0'", *p)) spec[si++] = *p++;
        int width = -1, prec = -1;
        if (*p == '*') { width = (int)rd32(ap); ap += 4; p++; si += snprintf(spec + si, sizeof spec - si, "%d", width); }
        else while (isdigit((unsigned char)*p)) spec[si++] = *p++;
        if (*p == '.') {
            spec[si++] = *p++;
            if (*p == '*') { prec = (int)rd32(ap); ap += 4; p++; si += snprintf(spec + si, sizeof spec - si, "%d", prec); }
            else while (isdigit((unsigned char)*p)) spec[si++] = *p++;
        }
        int lng = 0;  // 0 int, 1 long(=int on i386), 2 long long, 3 long double
        int half = 0;
        for (;;) {
            if (*p == 'l') { lng++; p++; }
            else if (*p == 'h') { half++; p++; }
            else if (*p == 'q' || *p == 'j') { lng = 2; p++; }
            else if (*p == 'L') { lng = 3; p++; }
            else if (*p == 'z' || *p == 't') { p++; }
            else break;
        }
        char conv = *p ? *p++ : 0;
        if (si > 40) si = 40;
        int r = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c': {
            if (lng >= 2) {
                spec[si++] = 'l'; spec[si++] = 'l'; spec[si++] = conv; spec[si] = 0;
                long long v = (long long)rd64(ap); ap += 8;
                r = snprintf(tmp, sizeof tmp, spec, v);
            } else {
                spec[si++] = conv; spec[si] = 0;
                uint32_t v = rd32(ap); ap += 4;
                if (half == 1) v = (conv == 'd' || conv == 'i') ? (uint32_t)(int32_t)(int16_t)v : (uint16_t)v;
                if (half >= 2) v = (conv == 'd' || conv == 'i') ? (uint32_t)(int32_t)(int8_t)v : (uint8_t)v;
                r = snprintf(tmp, sizeof tmp, spec, (conv == 'd' || conv == 'i') ? (int)(int32_t)v : (unsigned)v);
            }
            PUTS(tmp, r < (int)sizeof tmp ? r : (int)sizeof tmp - 1);
            break;
        }
        case 'p': {
            uint32_t v = rd32(ap); ap += 4;
            r = snprintf(tmp, sizeof tmp, "0x%x", v);
            PUTS(tmp, r);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            double v;
            if (lng == 3) { // 80-bit long double on i386 is 12 bytes; convert the x87 extended value
                uint64_t mant = rd64(ap); uint16_t se = rd16(ap + 8);
                ap += 12;
                int e = (se & 0x7fff) - 16383 - 63;
                v = ldexp((double)mant, e);
                if (se & 0x8000) v = -v;
            } else { v = rdd(ap); ap += 8; }
            spec[si++] = conv; spec[si] = 0;
            r = snprintf(tmp, sizeof tmp, spec, v);
            PUTS(tmp, r < (int)sizeof tmp ? r : (int)sizeof tmp - 1);
            break;
        }
        case 's': {
            uint32_t v = rd32(ap); ap += 4;
            const char *s = v ? (const char *)GP(v) : "(null)";
            spec[si++] = 's'; spec[si] = 0;
            if (si == 2) { PUTS(s, strlen(s)); break; }   // plain %s: no size limit
            int need = snprintf(NULL, 0, spec, s);
            char *big = malloc(need + 1);
            snprintf(big, need + 1, spec, s);
            PUTS(big, need);
            free(big);
            break;
        }
        case 'n': {
            uint32_t v = rd32(ap); ap += 4;
            if (v) wr32(v, (uint32_t)len);
            break;
        }
        case '%': PUTS("%", 1); break;
        default:
            PUTS(start, p - start);
            break;
        }
    }
    if (n) out[len < n ? len : n - 1] = 0;
#undef PUTS
    return (int)len;
}

// sscanf with guest pointer arguments. Supports %d %i %u %x %o %f %e %g %s %c %[ %n, '*' suppression, width, h/l/ll.
int gvscan(const char *in, const char *fmt, uint32_t ap) {
    const char *s = in;
    int assigned = 0;
    const char *p = fmt;
    while (*p) {
        if (isspace((unsigned char)*p)) { while (isspace((unsigned char)*s)) s++; p++; continue; }
        if (*p != '%') { if (*s != *p) break; s++; p++; continue; }
        p++;
        if (*p == '%') { if (*s != '%') break; s++; p++; continue; }
        int suppress = 0, width = 0, lng = 0, half = 0;
        if (*p == '*') { suppress = 1; p++; }
        while (isdigit((unsigned char)*p)) width = width * 10 + (*p++ - '0');
        for (;;) {
            if (*p == 'l') { lng++; p++; } else if (*p == 'h') { half++; p++; }
            else if (*p == 'L' || *p == 'q') { lng = 2; p++; } else break;
        }
        char conv = *p++;
        // build a host format for one conversion followed by %n
        char hf[300]; int hi = 0;
        hf[hi++] = '%';
        if (width) hi += snprintf(hf + hi, sizeof hf - hi, "%d", width);
        if (conv == '[') {
            hf[hi++] = '[';
            if (*p == '^') hf[hi++] = *p++;
            if (*p == ']') hf[hi++] = *p++;
            while (*p && *p != ']' && hi < 280) hf[hi++] = *p++;
            if (*p == ']') p++;
            hf[hi++] = ']';
        } else hf[hi++] = conv;
        hf[hi++] = '%'; hf[hi++] = 'n'; hf[hi] = 0;
        if (conv != 'c' && conv != '[' && conv != 'n') while (isspace((unsigned char)*s)) s++;
        if (conv == 'n') { if (!suppress) { wr32(rd32(ap), (uint32_t)(s - in)); ap += 4; } continue; }
        if (!*s) return assigned ? assigned : -1;
        int used = 0, ok = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
            long long v = 0;
            char hf2[300];
            // read as long long for range, then narrow
            snprintf(hf2, sizeof hf2, "%%%s%s%c%%n", width ? "" : "", "ll", conv);
            if (width) snprintf(hf2, sizeof hf2, "%%%dll%c%%n", width, conv);
            ok = sscanf(s, hf2, &v, &used) == 1;
            if (ok && !suppress) {
                uint32_t dst = rd32(ap); ap += 4;
                if (lng >= 2) wr64(dst, (uint64_t)v);
                else if (half == 1) wr16(dst, (uint16_t)v);
                else if (half >= 2) wr8(dst, (uint8_t)v);
                else wr32(dst, (uint32_t)v);
            }
            break;
        }
        case 'f': case 'e': case 'g': case 'E': case 'G': case 'a': {
            double v = 0;
            char hf2[32];
            if (width) snprintf(hf2, sizeof hf2, "%%%dlf%%n", width); else strcpy(hf2, "%lf%n");
            ok = sscanf(s, hf2, &v, &used) == 1;
            if (ok && !suppress) {
                uint32_t dst = rd32(ap); ap += 4;
                if (lng) wrd(dst, v); else wrf(dst, (float)v);
            }
            break;
        }
        case 's': case '[': case 'c': {
            size_t cap = strlen(s) + 2;
            char *buf = malloc(cap);
            if (conv == 'c' && !width) { buf[0] = *s; used = 1; ok = 1; }
            else ok = sscanf(s, hf, buf, &used) == 1;
            if (ok && !suppress) {
                uint32_t dst = rd32(ap); ap += 4;
                if (conv == 'c') memcpy(GP(dst), buf, used);
                else memcpy(GP(dst), buf, strlen(buf) + 1);
            }
            free(buf);
            break;
        }
        default:
            return assigned;
        }
        if (!ok) break;
        if (!suppress) assigned++;
        s += used;
    }
    return assigned;
}
