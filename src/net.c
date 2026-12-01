// BSD socket bridges whose structures differ between the i386 guest and the arm64 host.
// The plain pass-through ones (socket, bind, sendto, recvfrom, ...) live in net_simple.c.
#include "emu.h"
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/event.h>

#define ERR(r) do { if ((int)(r) < 0) set_gerrno(c, errno); } while (0)

// guest struct timeval = { int32 tv_sec; int32 tv_usec; }
static void tv_in(uint32_t g, struct timeval *t) { t->tv_sec = (int32_t)rd32(g); t->tv_usec = (int32_t)rd32(g + 4); }
static void tv_out(uint32_t g, const struct timeval *t) { wr32(g, (uint32_t)t->tv_sec); wr32(g + 4, (uint32_t)t->tv_usec); }

static int is_tv_opt(int level, int opt) { return level == SOL_SOCKET && (opt == SO_RCVTIMEO || opt == SO_SNDTIMEO); }

HOOK(select, 0) {
    struct timeval tv, *ptv = NULL;
    uint32_t gtv = A(4);
    if (gtv) { tv_in(gtv, &tv); ptv = &tv; }
    int r = select(AS(0), (fd_set *)P(1), (fd_set *)P(2), (fd_set *)P(3), ptv);
    ERR(r);
    if (gtv) tv_out(gtv, &tv);
    RET(r);
}

HOOK(setsockopt, 0) {
    int level = AS(1), opt = AS(2);
    int r;
    if (is_tv_opt(level, opt) && A(3)) {
        struct timeval tv; tv_in(A(3), &tv);
        r = setsockopt(AS(0), level, opt, &tv, sizeof tv);
    } else {
        r = setsockopt(AS(0), level, opt, P(3), (socklen_t)A(4));
    }
    ERR(r);
    RET(r);
}

HOOK(getsockopt, 0) {
    int level = AS(1), opt = AS(2);
    int r;
    if (is_tv_opt(level, opt) && A(3)) {
        struct timeval tv; socklen_t l = sizeof tv;
        r = getsockopt(AS(0), level, opt, &tv, &l);
        if (r == 0) { tv_out(A(3), &tv); if (A(4)) wr32(A(4), 8); }
    } else {
        r = getsockopt(AS(0), level, opt, P(3), (socklen_t *)P(4));
    }
    ERR(r);
    RET(r);
}

// guest struct hostent (20 bytes): { u32 h_name; u32 h_aliases; i32 h_addrtype; i32 h_length; u32 h_addr_list; }
// Built in one permanent guest buffer, like the static result of the real gethostbyname.
#define HE_BUF 2048
#define HE_MAXADDR 16
HOOK(gethostbyname, 0) {
    static uint32_t buf;
    if (!buf) buf = gdata_alloc(HE_BUF, 16);
    struct hostent *he = gethostbyname(S(0));
    if (!he) {
        // the guest reads h_errno through its own import (none in MP); errno is the best we can do
        RET(0);
    }
    int alen = he->h_length > 16 ? 16 : he->h_length;
    int n = 0;
    while (he->h_addr_list && he->h_addr_list[n] && n < HE_MAXADDR) n++;

    uint32_t list = buf + 20;                        // (n+1) guest pointers
    uint32_t alias = list + 4 * (n + 1);             // single NULL entry
    uint32_t addrs = alias + 4;                      // n * alen bytes
    uint32_t name = addrs + (uint32_t)(n * alen);    // name string
    uint32_t room = buf + HE_BUF - name;
    size_t nl = he->h_name ? strlen(he->h_name) : 0;
    if (nl >= room) nl = room - 1;

    for (int i = 0; i < n; i++) {
        memcpy(GP(addrs + i * alen), he->h_addr_list[i], (size_t)alen);
        wr32(list + 4 * i, addrs + i * alen);
    }
    wr32(list + 4 * n, 0);
    wr32(alias, 0);
    if (nl) memcpy(GP(name), he->h_name, nl);
    *(char *)GP(name + nl) = 0;

    wr32(buf + 0, name);
    wr32(buf + 4, alias);
    wr32(buf + 8, (uint32_t)he->h_addrtype);
    wr32(buf + 12, (uint32_t)alen);
    wr32(buf + 16, list);
    RET(buf);
}

// ---- Frame-cap wait without busy-spinning (COD2_NETSLEEP=0 disables) ----
// Com_Frame waits for com_maxfps with: do { NET_Sleep(0); t = Com_EventLoop(); } while (t - com_lastFrameTime < minMsec);
// i.e. ~3000 select/recvfrom polls per frame, one core at 100%. Here NET_Sleep(0) blocks in select() on the game socket
// until 1 ms before the exact moment that loop would exit; an arriving packet wakes it immediately, and the last ms
// is still polled as before, so frame start times and packet handling are unchanged.
// Sys_Milliseconds = (Microseconds()+500)/1000 - sys_timeBase  (timeGetTime rounds), Microseconds = mach time / 1000.
#include <mach/mach_time.h>
#define G_com_lastFrameTime 0x375800u
#define G_com_maxfps        0x10cceecu   // dvar_t*; integer value at +8
#define G_ip_socket         0x10c7d00u
#define G_sys_timeBase      0x1228d84u
#define G_maxfps_gate       0x1acccfdu   // non-lazy ptr to a dvar_t*; Com_Frame uses minMsec=1 unless its +8 is 0
static uint64_t host_us(void) {
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    return mach_absolute_time() * tb.numer / tb.denom / 1000;
}
GHOOK(net_sleep, "__Z9NET_Sleepi", 0) {
    static int on = -1;
    if (on < 0) on = !getenv("COD2_NETSLEEP") || atoi(getenv("COD2_NETSLEEP"));
    int fd = (int32_t)rd32(G_ip_socket);
    int64_t wait_us = (int64_t)AS(0) * 1000;
    if (AS(0) == 0 && on) {
        uint32_t mf = rd32(G_com_maxfps), gate = rd32(G_maxfps_gate);
        int maxfps = mf ? (int32_t)rd32(mf + 8) : 0;
        int gated = gate && rd32(gate) && rd32(rd32(gate) + 8);
        if (maxfps > 0 && !gated) {
            int min_ms = 1000 / maxfps; if (min_ms < 1) min_ms = 1;
            int64_t T = (int64_t)(int32_t)rd32(G_sys_timeBase) + (int32_t)rd32(G_com_lastFrameTime) + min_ms;
            wait_us = T * 1000 - 500 - (int64_t)host_us() - 2000;   // exit moment minus 2 ms safety margin
            if (wait_us > min_ms * 1000) wait_us = min_ms * 1000;  // sanity (clock/last-frame mismatch)
            if (wait_us < 200) wait_us = 0;
        }
    }
    if (fd <= 0) { if (wait_us > 0) usleep((useconds_t)wait_us); RET(0); }
    uint64_t t0 = host_us();
    if (wait_us <= 0) {                                  // original NET_Sleep(0): poll
        fd_set rs; FD_ZERO(&rs); FD_SET(fd, &rs);
        struct timeval tv = {0, 0};
        select(fd + 1, &rs, NULL, NULL, &tv);
        RET(0);
    }
    // kqueue: socket readable OR a NOTE_CRITICAL timer (select()'s timeout gets ~0.7 ms of coalescing slack)
    static int kq = -1, kq_fd = -1;
    if (kq < 0) kq = kqueue();
    struct kevent64_s ev[2], out[2]; int nev = 0;
    if (kq_fd != fd) { EV_SET64(&ev[nev++], fd, EVFILT_READ, EV_ADD, 0, 0, 0, 0, 0); kq_fd = fd; }
    EV_SET64(&ev[nev++], 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_USECONDS | NOTE_CRITICAL | NOTE_LEEWAY, wait_us, 0, 0, 50);
    kevent64(kq, ev, nev, out, 2, 0, NULL);
    struct kevent64_s del; EV_SET64(&del, 1, EVFILT_TIMER, EV_DELETE, 0, 0, 0, 0, 0); kevent64(kq, &del, 1, NULL, 0, 0, NULL);
    if (wait_us > 0 && getenv("COD2_FPSLOG")) {        // oversleep stats: must stay well under the 1 ms margin
        static int64_t worst, n, h[4]; int64_t late = (int64_t)(host_us() - t0) - wait_us;
        if (late > worst) worst = late;
        h[late < 100 ? 0 : late < 300 ? 1 : late < 600 ? 2 : 3]++;
        if (++n % 1000 == 0) {
            fprintf(stderr, "netsleep: oversleep <100us %lld, <300 %lld, <600 %lld, >=600 %lld; worst %lld us\n",
                    (long long)h[0], (long long)h[1], (long long)h[2], (long long)h[3], (long long)worst);
            worst = 0; memset(h, 0, sizeof h);
        }
    }
    RET(0);
}
