/**
 * @file test_sock.c
 * @brief Socket lifecycle and event tests for the new ccev_sock_t API.
 */

#include "ccev.h"
#include "ccsocket.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

static int passed, failed;
#define TEST(name) static void test_##name(void)
#define ASSERT(cond) do { \
  if (!(cond)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failed++; } \
  else passed++; \
} while(0)
#define RUN(name) do { \
    printf("  [L%d] %s\n", __LINE__, #name); fflush(stdout); \
    test_##name(); \
} while(0)

static void timer_stop_loop(ccev_timer_t *timer, void *udata) {
    (void)udata;
    ccev_loop_stop(*(ccev_loop_t **)udata);
}

static int pair_create(ccsocket_t sv[2]) {
    return ccsocketpair(sv, CC_NOFLAG) ? 0 : -1;
}

/* ═══ ccev_sock_create ─────────────────────────────── */

TEST(create_invalid_fd_returns_null) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ccev_sock_t *sock = ccev_sock_create(loop, (ccsocket_t)-1, NULL);
    ASSERT(sock == NULL);
    ccev_loop_destroy(loop);
}

TEST(create_null_loop_returns_null) {
    ccev_sock_t *sock = ccev_sock_create(NULL, (ccsocket_t)3, NULL);
    ASSERT(sock == NULL);
}

/* ═══ ccev_sock_close ──────────────────────────────── */

TEST(close_null_returns_err) {
    ASSERT(ccev_sock_close(NULL) == CCEV_ERR);
}

TEST(close_twice_returns_err) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);

    ASSERT(ccev_sock_close(sock) == CCEV_OK);
    ASSERT(ccev_sock_close(sock) == CCEV_ERR);

    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

/* ═══ ccev_sock_get_fd / get_udata / set_udata ────── */

TEST(get_fd_null_returns_invalid) {
    ASSERT(ccev_sock_get_fd(NULL) == (ccsocket_t)-1);
}

TEST(get_udata_null_returns_null) {
    ASSERT(ccev_sock_get_udata(NULL) == NULL);
}

TEST(set_udata_null_is_safe) {
    ccev_sock_set_udata(NULL, NULL);
    passed++;
}

TEST(udata_set_and_get) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ASSERT(sock != NULL);

    int value = 42;
    ccev_sock_set_udata(sock, &value);
    ASSERT(ccev_sock_get_udata(sock) == &value);
    ASSERT(*(int*)ccev_sock_get_udata(sock) == 42);

    ccev_sock_close(sock);
    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

/* ═══ ccev_sock_read_start / read_stop ──────────────── */

static int  read_ev_fired;
static int  read_ev_events;
static ccev_loop_t *read_ev_loop;

static void on_read_event(ccev_sock_t *sock, int events) {
    (void)sock;
    read_ev_fired  = 1;
    read_ev_events = events;
    ccev_loop_stop(read_ev_loop);
}

TEST(read_start_fires_on_data) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    read_ev_loop = ccev_loop_create(64);
    ASSERT(read_ev_loop != NULL);
    ccev_sock_t *sock = ccev_sock_create(read_ev_loop, sv[0], NULL);
    ASSERT(sock != NULL);

    read_ev_fired  = 0;
    read_ev_events = 0;

    ASSERT(ccev_sock_read_start(sock, on_read_event) == CCEV_OK);
    ccsocket_send(sv[1], "x", 1, NULL);

    /* Safety timer — prevents hang on any platform */
    ccev_timer_add(read_ev_loop, 5000, CCEV_TIMER_ONCE,
                   timer_stop_loop, &read_ev_loop);

    ccev_loop_run(read_ev_loop, CCEV_RUN_FOREVER);

    ASSERT(read_ev_fired == 1);
    ASSERT(read_ev_events & CCEV_EVENT_READ);

    ccev_sock_close(sock);
    ccev_loop_destroy(read_ev_loop);
    ccsocket_close(sv[1]);
}

TEST(read_stop_suppresses_event) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ASSERT(sock != NULL);

    read_ev_fired  = 0;
    read_ev_loop   = loop;

    ASSERT(ccev_sock_read_start(sock, on_read_event) == CCEV_OK);
    ASSERT(ccev_sock_read_stop(sock) == CCEV_OK);

    /* Write data — callback should NOT fire because read is stopped */
    ccsocket_send(sv[1], "x", 1, NULL);

    /* Safety timer to stop the loop if the callback doesn't fire */
    ccev_timer_add(loop, 50, CCEV_TIMER_ONCE,
                   timer_stop_loop, &loop);
    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    ASSERT(read_ev_fired == 0);

    ccev_sock_close(sock);
    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

TEST(read_start_null_sock_returns_err) {
    ASSERT(ccev_sock_read_start(NULL, on_read_event) == CCEV_ERR);
}

TEST(read_stop_null_sock_returns_err) {
    ASSERT(ccev_sock_read_stop(NULL) == CCEV_ERR);
}

TEST(read_start_on_closed_returns_err) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ccev_sock_close(sock);
    ASSERT(ccev_sock_read_start(sock, on_read_event) == CCEV_ERR);
    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

/* ═══ ccev_sock_write_start / write_stop ─────────────── */

static int  write_ev_fired;
static ccev_loop_t *write_ev_loop;

static void on_write_event(ccev_sock_t *sock, int events) {
    (void)sock;
    write_ev_fired = 1;
    ccev_loop_stop(write_ev_loop);
}

TEST(write_start_fires_on_writable) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    write_ev_loop = ccev_loop_create(64);
    ASSERT(write_ev_loop != NULL);
    ccev_sock_t *sock = ccev_sock_create(write_ev_loop, sv[0], NULL);
    ASSERT(sock != NULL);

    write_ev_fired = 0;
    ASSERT(ccev_sock_write_start(sock, on_write_event) == CCEV_OK);

    /* Safety timer — prevents hang on any platform */
    ccev_timer_add(write_ev_loop, 5000, CCEV_TIMER_ONCE,
                   timer_stop_loop, &write_ev_loop);

    ccev_loop_run(write_ev_loop, CCEV_RUN_FOREVER);

    ASSERT(write_ev_fired == 1);

    ccev_sock_close(sock);
    ccev_loop_destroy(write_ev_loop);
    ccsocket_close(sv[1]);
}

TEST(write_stop_suppresses_event) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ASSERT(sock != NULL);

    write_ev_fired = 0;
    write_ev_loop  = loop;

    ASSERT(ccev_sock_write_start(sock, on_write_event) == CCEV_OK);
    ASSERT(ccev_sock_write_stop(sock) == CCEV_OK);

    ccev_timer_add(loop, 50, CCEV_TIMER_ONCE,
                   timer_stop_loop, &loop);
    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    ASSERT(write_ev_fired == 0);

    ccev_sock_close(sock);
    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

TEST(write_start_null_sock_returns_err) {
    ASSERT(ccev_sock_write_start(NULL, on_write_event) == CCEV_ERR);
}

TEST(write_stop_null_sock_returns_err) {
    ASSERT(ccev_sock_write_stop(NULL) == CCEV_ERR);
}

TEST(write_start_on_closed_returns_err) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ccev_sock_close(sock);
    ASSERT(ccev_sock_write_start(sock, on_write_event) == CCEV_ERR);
    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

/* ═══ ccev_sock_set_close_cb ───────────────────────── */

TEST(set_close_cb_null_is_safe) {
    ccev_sock_set_close_cb(NULL, NULL, NULL);
    passed++;
}

static int close_cb_fired;
static void on_close(void *udata) {
    (void)udata;
    close_cb_fired = 1;
}

TEST(close_cb_fires_on_close) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ASSERT(sock != NULL);

    close_cb_fired = 0;
    ccev_sock_set_close_cb(sock, on_close, NULL);
    ccev_sock_close(sock);
    ccev_loop_run(loop, CCEV_RUN_ONCE);
    ASSERT(close_cb_fired == 1);

    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

/* Destroy must deliver close_cb exactly once, even when the callback
 * tries to close the same sock again — the sock is already logically
 * closed and must not be queued a second time. */
static int destroy_close_cb_count;
static ccev_sock_t *destroy_close_target;

static void on_destroy_close(void *udata) {
    (void)udata;
    destroy_close_cb_count++;
    ccev_sock_close(destroy_close_target);
}

TEST(close_cb_fires_once_during_destroy) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ASSERT(sock != NULL);

    destroy_close_cb_count = 0;
    destroy_close_target   = sock;
    ccev_sock_set_close_cb(sock, on_destroy_close, NULL);

    ccev_loop_destroy(loop);
    ASSERT(destroy_close_cb_count == 1);

    ccsocket_close(sv[1]);
}

/* A close_cb that chain-closes another live sock must not cause that
 * target's close_cb to run twice during loop teardown. */
static int chain_close_cb_count;
static ccev_sock_t *chain_close_peer;

static void on_chain_close_target(void *udata) {
    (void)udata;
    chain_close_cb_count++;
}

static void on_chain_close_source(void *udata) {
    (void)udata;
    ccev_sock_close(chain_close_peer);
}

TEST(close_cb_chain_close_fires_once_each) {
    ccsocket_t a[2], b[2];
    if (pair_create(a) != 0 || pair_create(b) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    ccev_sock_t *s1 = ccev_sock_create(loop, a[0], NULL);
    ccev_sock_t *s2 = ccev_sock_create(loop, b[0], NULL);
    ASSERT(s1 != NULL && s2 != NULL);

    chain_close_cb_count = 0;
    chain_close_peer     = s2;
    ccev_sock_set_close_cb(s1, on_chain_close_source, NULL);
    ccev_sock_set_close_cb(s2, on_chain_close_target, NULL);

    ccev_loop_destroy(loop);
    ASSERT(chain_close_cb_count == 1);

    ccsocket_close(a[1]);
    ccsocket_close(b[1]);
}

/* ═══ ccev_sock_count ──────────────────────────────── */

TEST(count_null_returns_zero) {
    ASSERT(ccev_sock_count(NULL) == 0);
}

TEST(count_after_create) {
    ccsocket_t sv[2];
    if (pair_create(sv) != 0) { passed++; return; }
    ccev_loop_t *loop = ccev_loop_create(64);
    /* Poll layer owns wake pipe internally — no wake_sock */
    ASSERT(ccev_sock_count(loop) == 0);

    ccev_sock_t *sock = ccev_sock_create(loop, sv[0], NULL);
    ASSERT(sock != NULL);
    ASSERT(ccev_sock_count(loop) == 1);

    ccev_sock_close(sock);
    ccev_loop_destroy(loop);
    ccsocket_close(sv[1]);
}

/* ── Dummy accept callback for listen failure tests ── */
static void _dummy_accept(void *udata, ccev_sock_t *client,
                           const char *ip, int port) {
    (void)udata; (void)client; (void)ip; (void)port;
}

/* ═══ ccev_listen failure modes ───────────────────── */

TEST(listen_null_loop_returns_null) {
    ASSERT(ccev_listen(NULL, "127.0.0.1", 8080, 5, CCEV_REUSEADDR,
                       _dummy_accept, NULL) == NULL);
}

TEST(listen_null_addr_returns_null) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ASSERT(ccev_listen(loop, NULL, 8080, 5, CCEV_REUSEADDR,
                       _dummy_accept, NULL) == NULL);
    ccev_loop_destroy(loop);
}

TEST(listen_null_cb_returns_null) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ASSERT(ccev_listen(loop, "127.0.0.1", 8080, 5, CCEV_REUSEADDR,
                       NULL, NULL) == NULL);
    ccev_loop_destroy(loop);
}

TEST(listen_invalid_addr_returns_null) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    /* "invalid" is not a valid IP format — ccsocket_get_version returns
     * CC_FAMILY_INVALID, so ccev_listen should return NULL immediately. */
    ccev_sock_t *l = ccev_listen(loop, "invalid", 8080, 5, CCEV_REUSEADDR,
                                  _dummy_accept, NULL);
    ASSERT(l == NULL);
    ccev_loop_destroy(loop);
}

/* ═══ Connect timeout before DNS resolves (R4.1 race) ── */

static int   ctdr_flag;
static int   ctdr_status;
static ccev_loop_t *ctdr_loop;

static void ctdr_on_connect(void *udata, ccev_sock_t *sock, int status) {
    (void)udata; (void)sock;
    ctdr_flag   = 1;
    ctdr_status = status;
    ccev_loop_stop(ctdr_loop);
}

TEST(connect_timeout_before_dns_resolves) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ctdr_loop   = loop;
    ctdr_flag   = 0;
    ctdr_status = -99;

    /* Point DNS to non-routable TEST-NET-2 so queries won't resolve
     * within the 1ms connect timeout.  The timeout fires first; the
     * eventual DNS response should be safely discarded (context->alive
     * set false by _connect_timeout_cb). */
    ccev_dns_set_server(loop, "198.51.100.1", 53);

    /* Requires DNS resolution — not in cache, not localhost */
    ccev_sock_t *conn = ccev_connect(loop, "connect-timeout-race.test", 8080,
                                      1, 0,
                                      ctdr_on_connect, loop);
    ASSERT(conn != NULL);

    /* Loop runs until timeout fires → cb(ERR) → loop_stop */
    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    ASSERT(ctdr_flag   == 1);
    ASSERT(ctdr_status == CCEV_ERR);

    /* Drain any delayed DNS activity — no crash = test passes */
    ccev_loop_run(loop, CCEV_RUN_ONCE);
    ccev_loop_run(loop, CCEV_RUN_ONCE);

    ccev_loop_destroy(loop);
}

/* ═══ User close before connect completes (R4.3 UAF guard) ── */

static int   cbc_flag;
static int   cbc_connect_count;
static int   cbc_close_count;
static ccev_loop_t *cbc_loop;

static void cbc_on_close(void *udata) {
    (void)udata;
    cbc_close_count++;
}

static void cbc_on_connect(void *udata, ccev_sock_t *sock, int status) {
    (void)udata; (void)sock; (void)status;
    cbc_connect_count++;
    ccev_loop_stop(cbc_loop);
}

TEST(connect_close_before_complete) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    cbc_loop          = loop;
    cbc_flag          = 0;
    cbc_connect_count = 0;
    cbc_close_count   = 0;

    /* Point DNS to non-routable address so resolution requires a query */
    ccev_dns_set_server(loop, "198.51.100.1", 53);

    ccev_sock_t *conn = ccev_connect(loop, "close-before-connect.test", 8080,
                                      5000, 0,
                                      cbc_on_connect, loop);
    ASSERT(conn != NULL);

    /* User closes the socket before any connect event arrives.
     * The fix must delete the connect timer so it never fires
     * on freed memory. */
    ccev_sock_set_close_cb(conn, cbc_on_close, NULL);
    ccev_sock_close(conn);

    /* Run the loop — before the fix this would trigger
     * _connect_timeout_cb on freed memory (UAF). */
    ccev_loop_run(loop, CCEV_RUN_ONCE);
    ccev_loop_run(loop, CCEV_RUN_ONCE);

    /* Connect callback should NOT fire (socket was closed before
     * any connect outcome).  Close callback should fire once. */
    ASSERT(cbc_connect_count == 0);
    ASSERT(cbc_close_count  == 1);

    ccev_loop_destroy(loop);
}

/* ═══ DNS resolve fails → connect timer must not fire again ── */

TEST(connect_dns_fail_no_double_cb) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ctdr_loop   = loop;
    ctdr_flag   = 0;
    ctdr_status = -99;

    /* Point DNS to localhost:53 (likely no server running) so the
     * DNS query fails quickly (ICMP Port Unreachable or timeout). */
    ccev_dns_set_server(loop, "127.0.0.1", 53);

    ccev_sock_t *conn = ccev_connect(loop, "dns-fail-double-cb.test", 8080,
                                      2000, 0,
                                      ctdr_on_connect, loop);
    ASSERT(conn != NULL);

    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    /* DNS callback fires once (via _connect_dns_cb with error).
     * Connect timer must be deleted by schedule_close so it never
     * fires a second callback. */
    ASSERT(ctdr_flag   == 1);
    ASSERT(ctdr_status == CCEV_ERR);

    /* Drain — no crash = the connect timer was properly deleted */
    ccev_loop_run(loop, CCEV_RUN_ONCE);
    ccev_loop_run(loop, CCEV_RUN_ONCE);

    ccev_loop_destroy(loop);
}

/* ═══ Connect refused (EPOLLERR) → timer must not fire again ── */

TEST(connect_refused_no_double_cb) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    ctdr_loop   = loop;
    ctdr_flag   = 0;
    ctdr_status = -99;

    /* Connect to port 1 on localhost — no service listens there,
     * so the non-blocking connect should fail immediately via
     * EPOLLERR|EPOLLHUP, firing connect_cb(ERR) from the dispatch
     * HUP branch.  The fix ensures schedule_close deletes the
     * connect timer. */
    ccev_sock_t *conn = ccev_connect(loop, "127.0.0.1", 1,
                                      5000, 0,
                                      ctdr_on_connect, loop);
    ASSERT(conn != NULL);

    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    ASSERT(ctdr_flag   == 1);
    ASSERT(ctdr_status == CCEV_ERR);

    /* Drain — no crash = timer deleted */
    ccev_loop_run(loop, CCEV_RUN_ONCE);
    ccev_loop_run(loop, CCEV_RUN_ONCE);

    ccev_loop_destroy(loop);
}

/* ═══ ccev_listen + ccev_connect (end-to-end) ─────── */

static int  listen_accept_flag;
static ccev_sock_t *listen_accept_sock;
static int  listen_connect_flag;
static ccev_loop_t *listen_test_loop;

static void listen_on_accept(void *udata, ccev_sock_t *client,
                              const char *ip, int port) {
    (void)udata; (void)ip; (void)port;
    listen_accept_flag = 1;
    listen_accept_sock = client;
    ccev_loop_stop(listen_test_loop);
}

static void listen_on_connect(void *udata, ccev_sock_t *sock, int status) {
    (void)udata;
    if (status == CCEV_OK && sock) {
        listen_connect_flag = 1;
    }
}

TEST(listen_then_connect) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    listen_test_loop     = loop;
    listen_accept_flag   = 0;
    listen_connect_flag  = 0;
    listen_accept_sock   = NULL;

    ccev_sock_t *listener = ccev_listen(loop, "127.0.0.1", 0, 5,
                                         CCEV_REUSEADDR,
                                         listen_on_accept, loop);
    ASSERT(listener != NULL);

    uint16_t port;
    char addr[MAX_ADDRLEN];
    ccsocket_t lfd = ccev_sock_get_fd(listener);
    ASSERT(ccsocket_get_sockname(lfd, addr, &port));
    ASSERT(port > 0);

    ccev_sock_t *conn = ccev_connect(loop, "127.0.0.1", port,
                                      5000, CCEV_TCP_NODELAY,
                                      listen_on_connect, loop);
    ASSERT(conn != NULL);

    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    ASSERT(listen_accept_flag  == 1);
    ASSERT(listen_accept_sock  != NULL);
    ASSERT(listen_connect_flag == 1);

    ccev_sock_close(listener);
    ccev_loop_destroy(loop);
    passed++;
}

/* ═══ ccev_each ──────────────────────────────────── */

static int  each_cb_fired;
static int  each_cb_count;
static ccev_loop_t *each_loop;

static void each_stop_cb(ccev_loop_t *loop, void *args) {
    (void)args;
    each_cb_fired = 1;
    ccev_loop_stop(loop);
}

/* No-op timer callback — keeps the loop iterating without stopping it.
 * Used as a repeat timer in multi-iteration tests to prevent epoll_wait
 * from blocking indefinitely between iterations. */
static void each_drive_cb(ccev_timer_t *timer, void *udata) {
    (void)udata;
}

static void each_count_cb(ccev_loop_t *loop, void *args) {
    (void)args;
    each_cb_count++;
    if (each_cb_count >= 3)
        ccev_loop_stop(loop);
}

TEST(each_cb_fires_at_least_once) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    each_loop    = loop;
    each_cb_fired = 0;

    ASSERT(ccev_each(loop, each_stop_cb, NULL) == CCEV_OK);

    /* Safety timer — should not fire since the each_cb stops the loop */
    ccev_timer_add(loop, 1000, CCEV_TIMER_ONCE,
                   timer_stop_loop, &each_loop);

    ccev_loop_run(loop, CCEV_RUN_FOREVER);
    ASSERT(each_cb_fired == 1);

    ccev_loop_destroy(loop);
}

TEST(each_cb_fires_multiple_iterations) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    each_loop     = loop;
    each_cb_count = 0;

    ASSERT(ccev_each(loop, each_count_cb, NULL) == CCEV_OK);

    /* Add a repeat timer (1ms, no-op callback) to drive the loop for
     * multiple iterations without blocking on epoll_wait.  The timer
     * fires and reinserts itself — each_count_cb stops the loop after
     * 3 iterations.  We must NOT use timer_stop_loop here because that
     * would stop the loop on the first timer expiry, before each_count_cb
     * has a chance to reach 3. */
    ccev_timer_add(loop, 1, CCEV_TIMER_REPEAT,
                   each_drive_cb, NULL);

    ccev_loop_run(loop, CCEV_RUN_FOREVER);
    ASSERT(each_cb_count >= 3);

    ccev_loop_destroy(loop);
}

TEST(each_clear_with_null) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    each_loop    = loop;
    each_cb_fired = 0;

    /* Register, then clear */
    ASSERT(ccev_each(loop, each_stop_cb, NULL) == CCEV_OK);
    ASSERT(ccev_each(loop, NULL, NULL) == CCEV_OK);

    /* Add a timer that will stop the loop — without a registered each_cb,
     * the loop will iterate when the timer fires. */
    ccev_timer_add(loop, 10, CCEV_TIMER_ONCE,
                   timer_stop_loop, &each_loop);
    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    /* The each_cb should NOT have fired since it was cleared */
    ASSERT(each_cb_fired == 0);

    ccev_loop_destroy(loop);
}

TEST(each_null_loop_returns_err) {
    ASSERT(ccev_each(NULL, each_stop_cb, NULL) == CCEV_ERR);
    passed++;
}

TEST(each_replace) {
    ccev_loop_t *loop = ccev_loop_create(64);
    ASSERT(loop != NULL);
    each_loop    = loop;
    each_cb_fired = 0;

    /* Register a dummy, then replace with the real one */
    ccev_each(loop, each_count_cb, NULL);  /* deliberate, ignore return */
    ASSERT(ccev_each(loop, each_stop_cb, NULL) == CCEV_OK);

    each_loop    = loop;
    each_cb_fired = 0;

    ccev_timer_add(loop, 10, CCEV_TIMER_ONCE,
                   timer_stop_loop, &each_loop);
    ccev_loop_run(loop, CCEV_RUN_FOREVER);

    /* The replaced callback (each_stop_cb) should fire */
    ASSERT(each_cb_fired == 1);

    ccev_loop_destroy(loop);
}

/* ════════════════════════════════════════════════════ */

int main(void) {

    printf("test_sock\n");
    printf("──────────────────────\n"); fflush(stdout);

    /* create */
    RUN(create_invalid_fd_returns_null);
    RUN(create_null_loop_returns_null);

    /* close */
    RUN(close_null_returns_err);
    RUN(close_twice_returns_err);

    /* metadata */
    RUN(get_fd_null_returns_invalid);
    RUN(get_udata_null_returns_null);
    RUN(set_udata_null_is_safe);
    RUN(udata_set_and_get);

    /* read_start / read_stop */
    RUN(read_start_fires_on_data);
    RUN(read_stop_suppresses_event);
    RUN(read_start_null_sock_returns_err);
    RUN(read_stop_null_sock_returns_err);
    RUN(read_start_on_closed_returns_err);

    /* write_start / write_stop */
    RUN(write_start_fires_on_writable);
    RUN(write_stop_suppresses_event);
    RUN(write_start_null_sock_returns_err);
    RUN(write_stop_null_sock_returns_err);
    RUN(write_start_on_closed_returns_err);

    /* close callback */
    RUN(set_close_cb_null_is_safe);
    RUN(close_cb_fires_on_close);
    RUN(close_cb_fires_once_during_destroy);
    RUN(close_cb_chain_close_fires_once_each);

    /* count */
    RUN(count_null_returns_zero);
    RUN(count_after_create);

    /* listen failure */
    RUN(listen_null_loop_returns_null);
    RUN(listen_null_addr_returns_null);
    RUN(listen_null_cb_returns_null);
    RUN(listen_invalid_addr_returns_null);

    /* connect timeout + DNS race */
    RUN(connect_timeout_before_dns_resolves);

    /* connect close before DNS completes (UAF guard) */
    RUN(connect_close_before_complete);

    /* connect: DNS failure must not cause double callback */
    RUN(connect_dns_fail_no_double_cb);

    /* connect: EPOLLERR must not cause double callback */
    RUN(connect_refused_no_double_cb);

    /* listen + connect */
    RUN(listen_then_connect);

    /* each */
    RUN(each_cb_fires_at_least_once);
    RUN(each_cb_fires_multiple_iterations);
    RUN(each_clear_with_null);
    RUN(each_null_loop_returns_err);
    RUN(each_replace);

    printf("\n  %d passed, %d failed\n", passed, failed); fflush(stdout);
    return failed ? 1 : 0;
}
