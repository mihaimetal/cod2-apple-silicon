// Plain BSD socket bridges (structures identical in guest and host). Drafted by Inkling-2-Mini, reviewed.
#include "emu.h"
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define ERR(r) do { if ((int)(r) < 0) set_gerrno(c, errno); } while (0)

HOOK(socket, 0) { int r = socket(AS(0), AS(1), AS(2)); ERR(r); RET(r); }
HOOK(bind, 0) { int r = bind(AS(0), (const struct sockaddr *)P(1), AS(2)); ERR(r); RET(r); }
HOOK(connect, 0) { int r = connect(AS(0), (const struct sockaddr *)P(1), AS(2)); ERR(r); RET(r); }
HOOK(listen, 0) { int r = listen(AS(0), AS(1)); ERR(r); RET(r); }
HOOK(accept, 0) { int r = accept(AS(0), (struct sockaddr *)P(1), (socklen_t *)P(2)); ERR(r); RET(r); }
HOOK(getsockname, 0) { int r = getsockname(AS(0), (struct sockaddr *)P(1), (socklen_t *)P(2)); ERR(r); RET(r); }
HOOK(send, 0) { ssize_t r = send(AS(0), P(1), A(2), AS(3)); ERR(r); RET((int32_t)r); }
HOOK(sendto, 0) { ssize_t r = sendto(AS(0), P(1), A(2), AS(3), P(4), AS(5)); ERR(r); RET((int32_t)r); }
HOOK(recv, 0) { ssize_t r = recv(AS(0), P(1), A(2), AS(3)); ERR(r); RET((int32_t)r); }
HOOK(recvfrom, 0) { ssize_t r = recvfrom(AS(0), P(1), A(2), AS(3), P(4), (socklen_t *)P(5)); ERR(r); RET((int32_t)r); }
HOOK(inet_addr, 0) { RET(inet_addr(S(0))); }
