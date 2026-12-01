// libc bridges (simple). Drafted by Inkling-2-Mini, reviewed.
#include "emu.h"
#include <math.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>

HOOK(access, 0) { RET((uint32_t)access(S(0), (int)A(1))); }
HOOK(acos, IMP_FPRET) { RETF(acos(AD(0))); }
HOOK(acosf, IMP_FPRET) { RETF(acosf(AF(0))); }
HOOK(asin, IMP_FPRET) { RETF(asin(AD(0))); }
HOOK(asinf, IMP_FPRET) { RETF(asinf(AF(0))); }
HOOK(atan2, IMP_FPRET) { RETF(atan2(AD(0), AD(2))); }
HOOK(atanf, IMP_FPRET) { RETF(atanf(AF(0))); }
HOOK(atof, IMP_FPRET) { RETF(atof(S(0))); }
HOOK(atoi, 0) { RET((uint32_t)atoi(S(0))); }
HOOK(ceilf, IMP_FPRET) { RETF(ceilf(AF(0))); }
HOOK(chdir, 0) { RET((uint32_t)chdir(S(0))); }
HOOK(cos, IMP_FPRET) { RETF(cos(AD(0))); }
HOOK(cosf, IMP_FPRET) { RETF(cosf(AF(0))); }
HOOK(exp, IMP_FPRET) { RETF(exp(AD(0))); }
HOOK(expf, IMP_FPRET) { RETF(expf(AF(0))); }
HOOK(floorf, IMP_FPRET) { RETF(floorf(AF(0))); }
HOOK(isatty, 0) { RET((uint32_t)isatty((int)A(0))); }
HOOK(isprint, 0) { RET((uint32_t)isprint((int)A(0))); }
HOOK(isspace, 0) { RET((uint32_t)isspace((int)A(0))); }
HOOK(log, IMP_FPRET) { RETF(log(AD(0))); }
HOOK(log10f, IMP_FPRET) { RETF(log10f(AF(0))); }
HOOK(lround, 0) { RET((uint32_t)lround(AD(0))); }
HOOK(memcpy, 0) { RET(H2G(memcpy(P(0), P(1), A(2)))); }
HOOK(memmove, 0) { RET(H2G(memmove(P(0), P(1), A(2)))); }
HOOK(memset, 0) { RET(H2G(memset(P(0), (int)A(1), A(2)))); }
HOOK(mkdir, 0) { RET((uint32_t)mkdir(S(0), (mode_t)A(1))); }
HOOK(pow, IMP_FPRET) { RETF(pow(AD(0), AD(2))); }
HOOK(rand, 0) { RET((uint32_t)rand()); }
HOOK(remove, 0) { RET((uint32_t)remove(S(0))); }
HOOK(rename, 0) { RET((uint32_t)rename(S(0), S(1))); }
HOOK(sin, IMP_FPRET) { RETF(sin(AD(0))); }
HOOK(sinf, IMP_FPRET) { RETF(sinf(AF(0))); }
HOOK(srand, 0) { srand((unsigned)A(0)); }
HOOK(strcasecmp, 0) { RET((uint32_t)strcasecmp(S(0), S(1))); }
HOOK(strcat, 0) { RET(H2G(strcat(P(0), S(1)))); }
HOOK(strchr, 0) { RET(H2G(strchr(S(0), (int)A(1)))); }
HOOK(strcmp, 0) { RET((uint32_t)strcmp(S(0), S(1))); }
HOOK(strcpy, 0) { RET(H2G(strcpy(P(0), S(1)))); }
HOOK(strdup, 0) { RET(gstrdup(S(0))); }
HOOK(strncasecmp, 0) { RET((uint32_t)strncasecmp(S(0), S(1), A(2))); }
HOOK(strncat, 0) { RET(H2G(strncat(P(0), S(1), A(2)))); }
HOOK(strncmp, 0) { RET((uint32_t)strncmp(S(0), S(1), A(2))); }
HOOK(strncpy, 0) { RET(H2G(strncpy(P(0), S(1), A(2)))); }
HOOK(strrchr, 0) { RET(H2G(strrchr(S(0), (int)A(1)))); }
HOOK(strstr, 0) { RET(H2G(strstr(S(0), S(1)))); }
HOOK(strtok, 0) { RET(H2G(strtok(P(0), S(1)))); }
HOOK(tan, IMP_FPRET) { RETF(tan(AD(0))); }
HOOK(tanf, IMP_FPRET) { RETF(tanf(AF(0))); }
HOOK(usleep, 0) { RET((uint32_t)usleep((useconds_t)A(0))); }
