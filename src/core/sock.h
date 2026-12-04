/*
 *   Copyright (c) 2025-2026 Anton Kundenko <singaraiona@gmail.com>
 *   All rights reserved.

 *   Permission is hereby granted, free of charge, to any person obtaining a copy
 *   of this software and associated documentation files (the "Software"), to deal
 *   in the Software without restriction, including without limitation the rights
 *   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *   copies of the Software, and to permit persons to whom the Software is
 *   furnished to do so, subject to the following conditions:

 *   The above copyright notice and this permission notice shall be included in all
 *   copies or substantial portions of the Software.

 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *   SOFTWARE.
 */

#ifndef RAY_SOCK_H
#define RAY_SOCK_H

#include "core/platform.h"

/* ===== Socket Abstraction ===== */

#ifdef RAY_OS_WINDOWS
  typedef intptr_t ray_sock_t;
  #define RAY_INVALID_SOCK ((ray_sock_t)-1)
#else
  typedef int ray_sock_t;
  #define RAY_INVALID_SOCK (-1)
#endif

ray_sock_t ray_sock_listen(uint16_t port);
/* ip is IPv4 in network order (ray_sock_resolve4).  reuseport sets SO_REUSEPORT; Windows has none and binds exclusively. */
ray_sock_t ray_sock_listen_at(uint32_t ip, uint16_t port, bool reuseport);
/* host's first IPv4 address, network order; NULL or "" is every interface.  0, or -1 + errno. */
int        ray_sock_resolve4(const char* host, uint32_t* ip);
/* The tcp port a /etc/services name stands for; 0 when unknown. */
uint16_t   ray_sock_service_port(const char* name);
ray_sock_t ray_sock_accept(ray_sock_t srv);
/* Two connected stream sockets, neither inherited by a child process; 0, or -1 + errno. */
int        ray_sock_pair(ray_sock_t sv[2]);
/* As ray_sock_pair, but AF_UNIX on every platform, so no TCP port ever exists; on Windows it needs 10 1803+ and is
 * -1 + errno where the OS has no AF_UNIX. */
int        ray_sock_pair_unix(ray_sock_t sv[2]);
/* A second descriptor for the socket s, not inherited by a child process; RAY_INVALID_SOCK + errno on failure. */
ray_sock_t ray_sock_dup(ray_sock_t s);
/* No more sends on s: its peer reads end of stream once what was sent has arrived.  s stays open for reading. */
void       ray_sock_shutdown_send(ray_sock_t s);
/* Connect to host:port.  timeout_ms > 0 bounds the connect: the socket
 * connects non-blocking and waits at most timeout_ms for completion (a
 * blocking connect() ignores SO_*TIMEO and would otherwise hang for the
 * OS default), then the same value is applied as SO_RCVTIMEO/SO_SNDTIMEO
 * for the subsequent handshake I/O.  timeout_ms <= 0 = blocking connect,
 * no I/O timeout.  On a connect timeout, errno is set to ETIMEDOUT and
 * RAY_INVALID_SOCK is returned; a host that does not resolve sets ENXIO. */
ray_sock_t ray_sock_connect(const char* host, uint16_t port, int timeout_ms);
int64_t    ray_sock_send(ray_sock_t s, const void* buf, size_t len);
/* As ray_sock_send, but gives up once the monotonic clock
 * (ray_time_now_ms) reaches deadline_ms, returning -1 with errno
 * ETIMEDOUT.  The frame may then be partly written, so the caller must
 * treat the stream as unusable.  deadline_ms < 0 = no deadline. */
int64_t    ray_sock_send_until(ray_sock_t s, const void* buf, size_t len,
                               int64_t deadline_ms);
int64_t    ray_sock_recv(ray_sock_t s, void* buf, size_t len);
/* ray_sock_send / ray_sock_recv without the overlay: the plain socket, callable from any thread. */
int64_t    ray_sock_send_plain(ray_sock_t s, const void* buf, size_t len);
int64_t    ray_sock_recv_plain(ray_sock_t s, void* buf, size_t len);

/* Overlay transport: send/recv replacements a socket may carry, so every
 * consumer of ray_sock_send/ray_sock_recv inherits TLS from one seam.  The
 * implementation lives in the q layer (qlang/net/q_tls.c) — this file keeps no
 * crypto and no link-time OpenSSL dependency.  MAIN-THREAD ONLY, as kdb also
 * restricts TLS (kb/ssl.md). */
typedef struct ray_sock_io_s {
    void*   ctx;
    int64_t (*send)(void* ctx, const void* buf, size_t len);
    int64_t (*recv)(void* ctx, void* buf, size_t len);
    void    (*close)(void* ctx);       /* frees ctx; must NOT close the fd */
    size_t  (*pending)(void* ctx);     /* decrypted bytes poll() cannot see */
    /* The caller's send deadline, in ms, or <= 0 for unbounded — set through
     * ray_sock_set_timeout so ONE call bounds the raw socket and the overlay
     * alike.  Without it an overlay send would wait forever where the plain
     * path it replaced was bounded, which is a bounded-send policy silently
     * deleted by attaching TLS. */
    int     timeout_ms;
} ray_sock_io_t;

int    ray_sock_io_attach(ray_sock_t s, const ray_sock_io_t* io);  /* 0 / -1 full */
bool   ray_sock_io_active(ray_sock_t s);
size_t ray_sock_io_pending(ray_sock_t s);
void   ray_sock_io_detach(ray_sock_t s);
/* The attached overlay's ctx, or NULL.  Only q_tls.c attaches overlays, so it
 * alone may interpret this (per-handle `.z.e` / `-26!handle` read it back). */
void*  ray_sock_io_ctx(ray_sock_t s);
int    ray_sock_io_timeout(ray_sock_t s);   /* the bound above; 0 = unbounded */
/* True when s's connected peer is a loopback/local endpoint (127.0.0.0/8,
 * ::1, ::ffff:127.x, or AF_UNIX).  kdb never compresses outbound messages on
 * a local link (basics/ipc.md); a getpeername failure returns true so the
 * caller stays on the safe side (no compression) when the peer is unknown. */
bool       ray_sock_is_loopback(ray_sock_t s);
/* Block until s is readable (or hung up).  timeout_ms < 0 = no timeout.
 * Returns 1 readable, 0 timed out, -1 error. */
int        ray_sock_wait_readable(ray_sock_t s, int timeout_ms);
int        ray_sock_wait_writable(ray_sock_t s, int timeout_ms);   /* same contract */
/* Read without consuming (MSG_PEEK): bytes peeked, 0 peer closed, -1 error.
 * The accept-side TLS mode sniff needs the first byte left in the kernel for
 * OpenSSL (or for the plain protocol) to read again. */
int64_t    ray_sock_peek(ray_sock_t s, void* buf, size_t len);
/* Bound send/recv on s to ms: SO_SNDTIMEO/SO_RCVTIMEO for the raw socket AND
 * the attached overlay's own waits (see ray_sock_io_t.timeout_ms), so one call
 * expresses one policy whether or not the socket carries TLS.  ms <= 0 clears
 * the bound.  Callers with a deadline are expected to clear it afterwards. */
void       ray_sock_set_timeout(ray_sock_t s, int ms);
void       ray_sock_close(ray_sock_t s);
ray_err_t  ray_sock_set_nonblocking(ray_sock_t s);
/* Dead-peer detection for an established TCP connection (#589).
 * budget_ms > 0 turns on kernel keepalive tuned so that a silent peer is
 * declared dead about budget_ms after the last thing it sent: the first
 * probe goes out at budget_ms/2 of idle, then three more at budget_ms/6
 * (whole seconds, at least 1 each — the kernel's granularity).  Keepalive
 * only probes while nothing is in flight, so a live peer that is merely
 * slow to read or to answer is never affected.
 *
 * user_timeout additionally bounds how long sent data may stay
 * unacknowledged (TCP_USER_TIMEOUT on Linux, the nearest equivalent
 * elsewhere).  That also catches a peer that vanishes with our data in
 * flight, but it fires on a live peer that stops reading for budget_ms
 * too (a zero receive window), so it is opt-in only.
 *
 * budget_ms <= 0 turns keepalive off.  Best-effort: an option the
 * platform lacks is skipped.  Returns 0, or -1 if keepalive itself could
 * not be enabled. */
int        ray_sock_set_keepalive(ray_sock_t s, int budget_ms, bool user_timeout);
ray_err_t  ray_sock_set_blocking(ray_sock_t s);

/* ===== Link locality =====
 * True when the peer is on this machine: AF_UNIX, IPv4 127/8, IPv6 ::1,
 * or a v4-mapped loopback.  `sa` points at a `struct sockaddr`; it is
 * taken as void* so this header stays free of <sys/socket.h>.  A short
 * or NULL address reads as non-local rather than being trusted.
 *
 * ray_sock_peer_is_local resolves the peer with getpeername and answers
 * false when there is none (unconnected socket, bad fd) — an unknown
 * link must fall back to the conservative default, never to "local". */
bool ray_sock_addr_is_local(const void* sa, size_t salen);
bool ray_sock_peer_is_local(ray_sock_t s);

#endif /* RAY_SOCK_H */
