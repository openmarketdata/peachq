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

#ifndef RAY_IPC_H
#define RAY_IPC_H

#include <rayforce.h>
#include "core/poll.h"
#include "core/sock.h"
#include "store/serde.h"

/* ===== Compression =====
 *
 * WIRE-DEAD since Phase C: the kdb wire never compresses in either
 * direction (compression is deferred — Phase F; a compressed inbound
 * frame is refused).  Exported API, kept for out-of-tree readers of
 * Phase-B-era frames. */

#define RAY_IPC_COMPRESS_THRESHOLD 2000

/* Sentinel threshold: no payload length can exceed it, so a link carrying
 * it never compresses.  Compression is a sender-side, per-frame decision
 * signalled by RAY_IPC_FLAG_COMPRESSED, so a link may skip it unilaterally
 * without any negotiation — a peer on any build still reads the frame. */
#define RAY_IPC_COMPRESS_NEVER ((size_t)-1)

/* "Not specified": the link decides from peer locality
 * (ray_ipc_link_threshold).  Never stored on a connection — resolved to a
 * concrete threshold when the connection is established. */
#define RAY_IPC_COMPRESS_AUTO  ((size_t)-2)

/* ===== Dead-peer detection (#589) =====
 *
 * Outbound connections get kernel keepalive by default, so a peer that
 * vanishes without closing (suspended host, NAT/firewall that silently
 * drops the flow) is torn down and `.ipc.on.close` fires, instead of the
 * connection hanging forever.  See ray_sock_set_keepalive for how the
 * budget maps onto the socket options.
 *
 *   RAY_IPC_KEEPALIVE_AUTO  keepalive at RAY_IPC_KEEPALIVE_DEFAULT_MS, no
 *                           unacknowledged-data bound
 *   RAY_IPC_KEEPALIVE_OFF   no keepalive
 *   n > 0                   keepalive at budget n ms, plus the
 *                           unacknowledged-data bound (TCP_USER_TIMEOUT) —
 *                           the caller asked for n, so a peer that stops
 *                           reading for n ms counts as dead too. */
#define RAY_IPC_KEEPALIVE_DEFAULT_MS 60000
#define RAY_IPC_KEEPALIVE_AUTO       0
#define RAY_IPC_KEEPALIVE_OFF        (-1)

/* Compression policy for one link: loopback and UNIX-domain peers never
 * compress (no bandwidth to buy with the CPU), everything else keeps the
 * compiled-in default.  An unknown peer keeps the default. */
size_t ray_ipc_link_threshold(ray_sock_t fd);

size_t ray_ipc_compress(const uint8_t* src, size_t len,
                        uint8_t* dst, size_t dst_cap);
/* As ray_ipc_compress, with an explicit threshold instead of the default. */
size_t ray_ipc_compress_at(const uint8_t* src, size_t len,
                           uint8_t* dst, size_t dst_cap, size_t threshold);
size_t ray_ipc_decompress(const uint8_t* src, size_t clen,
                          uint8_t* dst, size_t dst_len);

/* ===== Message types ===== */

#define RAY_IPC_MSG_ASYNC  0
#define RAY_IPC_MSG_SYNC   1
#define RAY_IPC_MSG_RESP   2
/* An upgrade record (below): the payload is the record's bytes, not a
 * serialized value, and is never evaluated or journaled. */
#define RAY_IPC_MSG_UPGRADE 3
/* A journal note: written by the server after a journaled restricted
 * request whose trusted calls ran lifted, never sent on the wire.  Its
 * payload is an I64 vector of those lambdas' identities, in call order;
 * replay pairs it with the frame right before it (ray_lift_log_t). */
#define RAY_IPC_MSG_JNOTE   4

/* ===== Transports =====
 *
 * A connection opens on TCP as it always has.  The second byte of the
 * client's greeting, zero until now, carries its capabilities; a server
 * that understands them answers with the capabilities both share in the
 * high bits of its own second byte (the low bit stays the auth flag), and
 * only when the client advertised any, so an older client never sees a
 * byte it would refuse.  With RAY_IPC_CAP_XPORT agreed, the client may
 * then ask, in an UPGRADE frame, to move the connection: to shared-memory
 * rings when both are on one host (core/shm.c), to remote memory across
 * hosts with RDMA (core/rdma.c).  The server answers with an UPGRADE
 * frame of its own: an offer, its record, or a refusal, after which the
 * connection either moves or stays on TCP.  Both sides keep speaking the
 * same frames; only the bytes' road changes.  The socket stays open to
 * tell of the peer's going.
 *
 * The policy says what this process offers and asks for: AUTO (shared
 * memory on one host, RDMA across hosts, else TCP), TCP (never upgrade),
 * SHM or RDMA (that one, else refuse / fail the open). */
#define RAY_IPC_CAP_XPORT 0x10
/* The client takes errors with the server's frames (#1789): a reply that
 * is an error then carries a trace record (store/serde.h), which `try`
 * hands a handler as `remote` and the REPL prints.  Every client asks for
 * it; a server that does not know the bit leaves it out of its answer, and
 * then sends errors as before. */
#define RAY_IPC_CAP_ETRACE 0x20
#define RAY_IPC_CAP_MASK  0xF0

#define RAY_IPC_XPORT_AUTO 0
#define RAY_IPC_XPORT_TCP  1
#define RAY_IPC_XPORT_SHM  2
#define RAY_IPC_XPORT_RDMA 3

int         ray_ipc_xport_policy_get(void);
bool        ray_ipc_xport_policy_set(int policy);
/* "auto" / "tcp" / "shm" / "rdma" for a policy; "tcp" / "shm" / "rdma"
 * for a transport kind (RAY_XPORT_*).  NULL for anything else. */
const char* ray_ipc_xport_policy_name(int policy);
const char* ray_ipc_xport_kind_name(int kind);
/* Parses "auto" / "tcp" / "shm" / "rdma"; -1 for anything else. */
int         ray_ipc_xport_policy_parse(const char* s, size_t n);

#define RAY_IPC_FLAG_COMPRESSED 0x01
#define RAY_IPC_FLAG_RESTRICTED 0x02
/* NB: both flags name bits of ray_ipc_header_t's flags byte, which no
 * live path writes or reads — the kdb socket wire (Phase C) has no
 * flags byte at all (its 8-byte header carries endian/msgtype/
 * compressed only), and the write-ahead journal that persisted the
 * 16-byte header as its frame envelope is gone. */
#define RAY_IPC_MAX_CONNS 256

/* ===== Connection hooks (.z.p*) ===== */

/* Current connection handle, readable from Rayfall via the `.ipc.handle`
 * builtin while a `.z.p*` hook is on the stack.  Set/restored by the
 * server around every hook invocation; defaults to -1 outside any hook.
 * Thread-local — IPC dispatch is single-threaded today, but the storage
 * class keeps the value scoped to the dispatch thread should that ever
 * change. */
int64_t ray_ipc_current_handle(void);
ray_poll_t* ray_ipc_active_poll(void);
ray_poll_t* ray_ipc_context_poll(void);
bool ray_ipc_auto_journal_eval(void);
/* Enter (true) or leave (false) the auto-journaled evaluation scope: while it
 * is set `.log.write` is refused, because the frame being evaluated is already
 * in the journal and a nested synthetic record would make a replay diverge
 * from the live run.  Returns the previous value; a caller that evaluates a
 * request it has just journaled itself (a transport other than the native
 * IPC listener) saves it, sets true, evaluates, and restores the saved value,
 * exactly as eval_payload does for a native SYNC frame.  Thread-local. */
bool ray_ipc_set_auto_journal_eval(bool enabled);

/* Mark the arguments of a request list `(f arg ...)` with
 * RAY_EVAL_LITERAL_FALLBACK, recursively: an argument list whose head does
 * not resolve, or resolves to a value that is not callable, evaluates to
 * itself.  A live request is evaluated so, and journal replay marks a
 * journaled request the same way, so it rebuilds the same state (#1006). */
void ray_ipc_mark_request_args(ray_t* msg);
#define RAY_IPC_HAS_SET_AUTO_JOURNAL_EVAL 1
#ifdef DEBUG
void ray_ipc_set_auto_journal_eval_for_test(bool enabled);
#endif

/* The SOCKET fd behind the current connection, whatever protocol phase it is
 * in (`.z.e` asks about the transport, not the IPC handle namespace, so this
 * deliberately skips the send-target filter ray_ipc_fd_of_handle applies).
 * -1 when no connection is on the stack. */
int64_t ray_ipc_current_fd(void);

/* ===== Poll-based IPC (new API) ===== */

/* Register IPC listener on poll. Returns selector id or -1. */
int64_t ray_ipc_listen(ray_poll_t* poll, uint16_t port);
/* The same on one IPv4 address (network order, ray_sock_resolve4), SO_REUSEPORT on request. */
int64_t ray_ipc_listen_at(ray_poll_t* poll, uint32_t ip, uint16_t port, bool reuseport);

/* The kdb `-u`/`-U` password file (user:password per line; plain or md5/sha1 hex).  Process-wide.  0, or -1 + errno. */
int ray_ipc_auth_file_load(const char* path);
bool ray_ipc_auth_file_loaded(void);

/* ===== Legacy server API (wraps poll internally for tests) ===== */

typedef struct ray_ipc_conn {
    ray_sock_t        fd;
    uint8_t*          rx_buf;
    size_t            rx_len;
    size_t            rx_need;
    uint8_t           phase;
    /* current kdb frame (8-byte header already parsed) */
    uint8_t           msgtype;
    uint8_t           swap;       /* frame is big-endian */
    uint8_t           zip;        /* frame is compressed */
    uint32_t          plen;       /* payload length (excl. header) */
    /* handshake creds accumulator ("user:pass" + cap byte, NUL-terminated
     * on the wire; stored without the NUL) */
    uint8_t           hs[512];
    uint16_t          hs_len;
} ray_ipc_conn_t;

typedef struct ray_ipc_server {
    ray_sock_t        listen_fd;
    int               poll_fd;
    ray_ipc_conn_t    conns[RAY_IPC_MAX_CONNS];
    uint32_t          n_conns;
    bool              running;
    char              auth_secret[256]; /* password from -u/-U */
    bool              restricted;       /* -u mode */
} ray_ipc_server_t;

ray_err_t ray_ipc_server_init(ray_ipc_server_t* srv, uint16_t port);
void      ray_ipc_server_destroy(ray_ipc_server_t* srv);
int       ray_ipc_poll(ray_ipc_server_t* srv, int timeout_ms);

/* ===== Connection-handle API =====
 *
 * One handle namespace: a handle is the poll selector id of an IPC
 * connection, inbound or outbound.  ray_ipc_connect registers the new
 * connection in the active poll (the poll dispatching the current
 * hook/eval, else the runtime's main poll) and returns its selector
 * id; send/close resolve handles the same way, so server-side hooks
 * can write back through the handles they receive.  Sync sends pump
 * the connection's rx machinery while waiting, dispatching any
 * interleaved async/sync frames from the peer. */

/* timeout_ms > 0 bounds the TCP connect and the handshake I/O; <= 0 uses
 * the default budget.  Returns the handle (>= 0) or a negative code:
 * -1 refused/error (errno says why), -3 auth rejected (kdb servers reject by
 * closing the connection without a capability byte), -5 connect or handshake
 * timed out, -6 the host does not resolve.
 * (The old -2 "auth required" and -4 "wire version mismatch" codes died
 * with the native protocol: the kdb handshake always carries creds and
 * has no version byte.) */
int64_t   ray_ipc_connect(const char* host, uint16_t port,
                           const char* user, const char* password,
                           int timeout_ms);
/* ray_ipc_connect on a "host:port[:user[:password]]" descriptor; -7 when it is malformed. */
int64_t   ray_ipc_connect_desc(const char* s, size_t n, int timeout_ms);
/* Runs on the connected socket before the kdb handshake (TLS lives above the base): 0 to go on, else -8 — also
 * the code when the overlay it attached fails, rather than closes, during the handshake. */
typedef int (*ray_ipc_upgrade_fn)(ray_sock_t fd, const char* host, void* ctx);
int64_t   ray_ipc_connect_desc_over(const char* s, size_t n, int timeout_ms, ray_ipc_upgrade_fn up, void* ctx);
void      ray_ipc_close(int64_t handle);
/* The same close, initiated by this side's q `hclose`: `.z.pc` does not fire. */
void      ray_ipc_close_local(int64_t handle);

/* Maps a connection (socket fd, open stamp) to the int its q hooks receive;
 * installed by the q runtime (NULL = the fd itself). */
typedef int64_t (*ray_ipc_hook_fd_fn)(int64_t fd, int64_t stamp);
void      ray_ipc_set_hook_fd_fn(ray_ipc_hook_fd_fn fn);

/* Told the socket fd of every IPC connection this process closes, after the socket is closed; installed by the q
 * runtime (NULL = nobody). */
typedef void (*ray_ipc_closed_fn)(int64_t fd);
void      ray_ipc_set_closed_fn(ray_ipc_closed_fn fn);

/* The kdb handshake as the CLIENT on a socket already connected (blocking, under the socket's own timeouts), then an
 * OUTBOUND connection in the active poll.  Consumes fd whatever happens; the handle, or ray_ipc_connect's -1 / -3 / -5. */
int64_t   ray_ipc_adopt_client(ray_sock_t fd, const char* user, const char* password);

/* Serve a connected socket as an INBOUND connection with no listener (a worker's link to the process that made it):
 * it starts at the kdb handshake, asks no credentials, and when it closes the active poll's run loop returns 0.
 * Returns the handle, or -1 (fd left open). */
int64_t   ray_ipc_serve_link(ray_sock_t fd);

/* Register an already-open, handshake-complete outbound WebSocket socket as a
 * poll WS handle (phase RAY_IPC_PHASE_WS, ipc_read_ws pump, cd->ws = ws_conn;
 * the HTTP Upgrade was done by the caller).  `ws_conn` is an opaque
 * q_ws_conn_t*.  Returns the selector id (>= 0) or -1; on -1 the caller frees
 * ws_conn + closes fd, on success the connection owns them (kb/websockets.md
 * client). */
int64_t   ray_ws_client_register(ray_sock_t fd, void* ws_conn);

ray_t*    ray_ipc_send(int64_t handle, ray_t* msg);
ray_t*    ray_ipc_recv_async(int64_t handle);
ray_err_t ray_ipc_send_async(int64_t handle, ray_t* msg);
/* One async frame to every handle in `handles` (q `-25!`, basics/internal.md):
 * serialized once, written per connection.  Every handle is validated and the
 * frame built before the first write, so RAY_ERR_TYPE (a handle is not a live
 * kdb-IPC connection, or is a WS handle) and the serializer's error for an
 * unwireable msg mean nothing was sent; RAY_ERR_IO is a socket failure, after
 * which earlier handles in the list may already hold the frame. */
ray_err_t ray_ipc_send_async_many(const int64_t* handles, int64_t n, ray_t* msg);
/* `-30!` deferred response (basics/internal.md).  ray_ipc_defer_response: the
 * SYNC request executing on the current connection gets no reply from the
 * dispatcher; RAY_ERR_DOMAIN when none is executing.  ray_ipc_send_deferred:
 * send that owed reply by handle — `msg` may be an error object, which the
 * client raises; RAY_ERR_DOMAIN when the handle is not a live connection or
 * is not expecting a response. */
ray_err_t ray_ipc_defer_response(void);
ray_err_t ray_ipc_send_deferred(int64_t handle, ray_t* msg);

/* Remote-REPL helper.  The kdb wire has no output-capture flag: the
 * server prints display output on ITS console (kdb behaviour), so
 * captured_str is now always "".  The 2-element [captured_str, result]
 * response SHAPE is preserved for the `-h` client loop in main.c. */
ray_t*    ray_ipc_send_verbose(int64_t handle, ray_t* msg);

/* ===== q-layer handle<->fd accessors =====
 *
 * The rayfall handle namespace above is the poll SELECTOR ID; those ids
 * are dense array indices starting at 0 and are NOT the underlying socket
 * fd.  kdb, by contrast, presents a connection handle AS its OS socket fd
 * (0/1/2 reserved for console/stdout/stderr, so connections land at 3+ and
 * never collide with the std streams — qdocs basics/handles.md).  The q
 * wrapper therefore shows the socket fd and translates it back to the
 * selector id the .ipc.* primitives expect.  These accessors surface that
 * mapping WITHOUT changing what ray_ipc_connect/.ipc.open return (rayfall
 * behaviour is unchanged; only the q layer presents the fd).  Both resolve
 * in the active poll, exactly like the .ipc.* primitives.  Return -1 when
 * the handle/fd is not a live handshake-complete IPC connection. */
int64_t   ray_ipc_fd_of_handle(int64_t handle);
int64_t   ray_ipc_handle_of_fd(int64_t fd);

/* One live handshake-complete IPC socket (either direction) for the q
 * connection collector (qlang/io/q_conn.c). */
typedef struct {
    int64_t fd;
    bool    inbound;   /* accepted by a listener */
    bool    ws;        /* WebSocket-upgraded */
    int64_t open_ns;   /* GMT ns since 2000.01.01 at open; 0 = unknown */
    int64_t user_sym;  /* interned handshake userid; -1 = none captured */
    int32_t peer_addr; /* peer IPv4, host order (the .z.a law); 0 = unknown */
    bool    is_unix;   /* peer is an AF_UNIX endpoint */
} ray_ipc_conn_info_t;

/* Fill up to `cap` entries; returns the live-connection count (may exceed
 * cap).  out==NULL/cap==0 is a count query. */
int64_t   ray_ipc_conn_list(ray_ipc_conn_info_t* out, int64_t cap);

/* The open stamp (open_ns) of the live connection on socket fd `fd`, or -1:
 * a handle number outlives its socket, so (fd, stamp) is what identifies ONE
 * connection.  `drain` reads whatever the socket already holds first — a
 * peer that has gone is then reported gone (its `.z.pc` fires here), not on
 * the next write. */
int64_t   ray_ipc_conn_stamp(int64_t fd, bool drain);

/* Identity of ONE connection by rayfall handle (selector id — what
 * ray_ipc_current_handle returns), for the connection-context .z.u/.z.a.
 * Resolves during the handshake too, so `.z.u` is right inside `.z.pw`.
 * false = handle is not a live IPC connection in the active poll. */
typedef struct {
    int64_t user_sym;  /* as ray_ipc_conn_info_t */
    int32_t peer_addr;
    bool    is_unix;
    bool    inbound;
} ray_ipc_conn_ident_t;
bool      ray_ipc_conn_identity(int64_t handle, ray_ipc_conn_ident_t* out);

#endif /* RAY_IPC_H */
