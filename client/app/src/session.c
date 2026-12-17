/* session.c — one synchronisation session over a TCP connection (06 §5.3).
 *
 * Frames are four bytes of big-endian length and one message; a message is
 * {"vc":{…},"events":[…],"more":…}. The caller opens with its vector clock
 * and no events. From there both sides run the same step: apply what
 * arrived, pick the page the peer's clock says it lacks, and answer —
 *
 *   - the peer said "more": answer, if only to let it send its next page;
 *   - an empty message is answered once with our clock alone (the caller's
 *     hello needs it before it can send anything); answered already, the
 *     session ends (we close, the peer reads the end of the stream);
 *   - the peer is done and we have nothing: say so with an empty message
 *     and end;
 *   - we sent a page: wait for the peer's answer, and go round again.
 *
 * Every round moves events one way or ends the session, so the loop is
 * bounded by what the two hold; SYNC_ROUNDS_MAX is the belt over that.
 * The connection is plain TCP: TLS and the signed handshake come with
 * pairing in spike 3 (12 §13.3).
 */

#include "session.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_sync.h"
#include "platform.h"
#include "store.h"

#define SYNC_ROUNDS_MAX 8192u
#define SYNC_IO_TIMEOUT_MS 15000
#define SYNC_CONNECT_MS 3000

static bool send_all(int fd, const char *p, size_t n)
{
    while(n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if(w < 0) {
            if(errno == EINTR) continue;
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

/* Returns what was read before the end of the stream. */
static size_t recv_all(int fd, char *p, size_t n)
{
    size_t got = 0;
    while(got < n) {
        ssize_t r = recv(fd, p + got, n - got, 0);
        if(r < 0) {
            if(errno == EINTR) continue;
            break;
        }
        if(r == 0) break;
        got += (size_t)r;
    }
    return got;
}

static bool send_frame(int fd, const char *data, size_t len)
{
    if(len > HC_SYNC_MAX_BYTES) return false;
    uint8_t head[4] = {
        (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len
    };
    return send_all(fd, (const char *)head, sizeof(head)) && send_all(fd, data, len);
}

/* 0: a frame into out. 1: the stream ended between frames. -1: an error
 * or a frame beyond the bound. */
static int recv_frame(int fd, hc_buf *out)
{
    uint8_t head[4];
    size_t got = recv_all(fd, (char *)head, sizeof(head));
    if(got == 0) return 1;
    if(got < sizeof(head)) return -1;
    size_t len = ((size_t)head[0] << 24) | ((size_t)head[1] << 16)
        | ((size_t)head[2] << 8) | (size_t)head[3];
    if(len == 0 || len > HC_SYNC_MAX_BYTES || !hc_buf_reserve(out, len + 1u)) return -1;
    if(recv_all(fd, out->data + out->len, len) != len) return -1;
    out->data[out->len + len] = '\0';
    out->len += len;
    return 0;
}

static bool send_message(int fd, const hc_vc *vc, const hc_sync_event *ev,
    size_t n, bool more)
{
    hc_buf out;
    (void)hc_buf_init(&out, 1024);
    bool ok = hc_sync_encode(&out, vc, ev, n, more) && send_frame(fd, out.data, out.len);
    hc_buf_free(&out);
    return ok;
}

/* One step of the session: returns false on an error, sets *done when the
 * session is over. An empty message is answered once with our clock — the
 * caller's hello needs it before it can send — and ignored when it comes
 * again: then neither side has anything and the session ends. */
static bool step(int fd, hc_buf *frame, hc_sync_event *page, hc_sync_result *res,
    bool *done, bool *answered_empty)
{
    frame->len = 0;
    int rc = recv_frame(fd, frame);
    if(rc == 1) {
        *done = true;
        return true;
    }
    if(rc < 0) {
        plat_log("sync: the stream failed or a frame was too large");
        return false;
    }
    hc_arena a;
    (void)hc_arena_init(&a, HC_SYNC_MAX_BYTES + 1024u, 64u * HC_SYNC_MAX_BYTES);
    hc_sync_msg msg;
    if(!hc_sync_decode(frame->data, frame->len, &a, &msg)) {
        plat_log("sync: a message did not pass the check; the session ends");
        hc_arena_free(&a);
        return false;
    }
    res->events_in += store_apply(msg.events, msg.n);
    hc_vc vc;
    store_vc(&vc);
    bool more = false;
    size_t n = store_page(&msg.vc, HC_SYNC_MAX_EVENTS, page, &more);
    hc_arena_free(&a);
    if(getenv("HC_NET_TRACE") != NULL) {
        char line[512];
        size_t used = (size_t)snprintf(line, sizeof(line), "sync trace: got %zu, peer vc:", msg.n);
        for(size_t i = 0; i < msg.vc.n && used < sizeof(line); i++) {
            used += (size_t)snprintf(line + used, sizeof(line) - used, " %.6s=%llu",
                msg.vc.v[i].dev + 30, (unsigned long long)msg.vc.v[i].seq);
        }
        plat_log("%s; page %zu, more %d, mine %zu", line, n, more ? 1 : 0, vc.n);
    }
    if(!msg.more && n == 0) {
        if(msg.n > 0 || *answered_empty) {
            *done = true; /* the peer is done and we have nothing more to say */
        }
        else {
            *answered_empty = true;
        }
        return send_message(fd, &vc, NULL, 0, false);
    }
    if(!send_message(fd, &vc, page, n, more)) return false;
    res->events_out += n;
    return true;
}

static bool exchange(int fd, bool initiator, hc_sync_result *res)
{
    hc_buf frame;
    (void)hc_buf_init(&frame, HC_SYNC_MAX_BYTES + 1024u);
    hc_sync_event *page = malloc(HC_SYNC_MAX_EVENTS * sizeof(*page));
    if(page == NULL) {
        hc_buf_free(&frame);
        return false;
    }
    bool ok = true;
    bool answered_empty = false;
    if(initiator) {
        hc_vc vc;
        store_vc(&vc);
        ok = send_message(fd, &vc, NULL, 0, false);
    }
    for(uint32_t round = 0; ok && round < SYNC_ROUNDS_MAX; round++) {
        bool done = false;
        if(!step(fd, &frame, page, res, &done, &answered_empty)) {
            ok = false;
            break;
        }
        if(done) break;
    }
    free(page);
    hc_buf_free(&frame);
    return ok;
}

static void set_timeouts(int fd)
{
    struct timeval tv;
    tv.tv_sec = SYNC_IO_TIMEOUT_MS / 1000;
    tv.tv_usec = (SYNC_IO_TIMEOUT_MS % 1000) * 1000;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

bool session_responder(int fd, hc_sync_result *res)
{
    set_timeouts(fd);
    bool ok = exchange(fd, false, res);
    (void)close(fd);
    return ok;
}

/* Connect with a bound on the wait: the phone at the other end may have
 * just been woken by the knock, or may be gone. */
static int connect_one(uint32_t addr_host, uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) return -1;
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(addr_host);
    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if(rc < 0 && errno != EINPROGRESS) {
        (void)close(fd);
        return -1;
    }
    struct pollfd pfd = { .fd = fd, .events = POLLOUT, .revents = 0 };
    if(rc < 0) {
        rc = poll(&pfd, 1, SYNC_CONNECT_MS);
        if(rc <= 0) {
            (void)close(fd);
            return -1;
        }
    }
    int err = 0;
    socklen_t len = sizeof(err);
    if(getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) {
        (void)close(fd);
        return -1;
    }
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
    set_timeouts(fd);
    return fd;
}

bool session_initiator(uint16_t port, const hc_announce_addr *addr, size_t n,
    hc_sync_result *res)
{
    for(size_t i = 0; i < n; i++) {
        if(addr[i].family != 4u) continue;
        uint32_t host = ((uint32_t)addr[i].bytes[0] << 24)
            | ((uint32_t)addr[i].bytes[1] << 16) | ((uint32_t)addr[i].bytes[2] << 8)
            | (uint32_t)addr[i].bytes[3];
        int fd = connect_one(host, port);
        if(fd < 0) continue;
        bool ok = exchange(fd, true, res);
        (void)close(fd);
        return ok;
    }
    return false;
}
