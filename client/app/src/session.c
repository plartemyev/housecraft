/* session.c — one synchronisation session over a TCP connection (06 §5.3).
 *
 * Frames are four bytes of big-endian length and one message; a message is
 * {"vc":{…},"events":[…],"more":…}. The caller opens with its vector clock
 * and no events. From there both sides run the same step: apply what
 * arrived, pick the page the peer's clock says it lacks, and answer —
 *
 *   - we have a page: send it, and wait for the peer's answer;
 *   - we have nothing and the peer says "more": answer with our clock
 *     alone, if only to let it send its next page;
 *   - we have nothing, the peer is done, and we have not spoken yet (the
 *     caller's hello): answer once with our clock alone, which the caller
 *     needs before it can send anything;
 *   - we have nothing and the peer is done and we have spoken: the session
 *     is over. We say nothing and close; the peer reads the end of the
 *     stream and ends too. (Each side used to send a last empty message
 *     before closing, and the other's could arrive at a socket already
 *     closed: a session that failed after all its events had moved.)
 *
 * A message carries what its sender holds: its clock and, when it has
 * holes, the ranges it holds above them (hc_vc.h) — without the ranges, a
 * phone restored from an older bundle and its peer each kept sending the
 * other the events above the hole, round after round, and the session
 * never ended. The belt over that: two rounds in a row that bring no event
 * the peer has no more of end the session.
 *
 * Every round moves events one way or ends the session, so the loop is
 * bounded by what the two hold; SYNC_ROUNDS_MAX is the belt over that.
 * The connection is TLS (tls.h), and before any event moves each side
 * signs the handshake with its device key (hc_handshake.h): a peer is
 * trusted by the key the device directory holds for it, and by nothing
 * else — or, at the first pairing, by the safety number the two people
 * compare (12 §7.6).
 */

#include "session.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <sodium.h>

#include "hc_handshake.h"
#include "hc_hlc.h"
#include "hc_identity.h"
#include "hc_id.h"
#include "hc_store.h"
#include "platform.h"
#include "tls.h"

#define SYNC_ROUNDS_MAX 8192u
#define SYNC_PAGE_BYTES (192u * 1024u) /* of events in one message */
#define SYNC_IO_TIMEOUT_MS 15000
#define SYNC_CONNECT_MS 3000

/* TLS (tls.h) over the socket: every frame goes through it. */
typedef struct {
    int fd;
    hc_tls *tls;
} hc_wire;

static pthread_mutex_t store_mu = PTHREAD_MUTEX_INITIALIZER;

void session_store_lock(void)
{
    pthread_mutex_lock(&store_mu);
}

void session_store_unlock(void)
{
    pthread_mutex_unlock(&store_mu);
}

static bool send_all(hc_wire *w, const char *p, size_t n)
{
    while(n > 0) {
        long sent = tls_write(w->tls, p, n);
        if(sent <= 0) return false;
        p += sent;
        n -= (size_t)sent;
    }
    return true;
}

/* Returns what was read before the end of the stream. */
static size_t recv_all(hc_wire *w, char *p, size_t n)
{
    size_t got = 0;
    while(got < n) {
        long r = tls_read(w->tls, p + got, n - got);
        if(r <= 0) break;
        got += (size_t)r;
    }
    return got;
}

static bool send_frame(hc_wire *w, const char *data, size_t len)
{
    if(len > HC_SYNC_MAX_BYTES) return false;
    uint8_t head[4] = {
        (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len
    };
    return send_all(w, (const char *)head, sizeof(head)) && send_all(w, data, len);
}

/* 0: a frame into out. 1: the stream ended between frames. -1: an error
 * or a frame beyond the bound. */
static int recv_frame(hc_wire *w, hc_buf *out)
{
    uint8_t head[4];
    size_t got = recv_all(w, (char *)head, sizeof(head));
    if(got == 0) return 1;
    if(got < sizeof(head)) return -1;
    size_t len = ((size_t)head[0] << 24) | ((size_t)head[1] << 16)
        | ((size_t)head[2] << 8) | (size_t)head[3];
    if(len == 0 || len > HC_SYNC_MAX_BYTES || !hc_buf_reserve(out, len + 1u)) return -1;
    if(recv_all(w, out->data + out->len, len) != len) return -1;
    out->data[out->len + len] = '\0';
    out->len += len;
    return 0;
}

/* A message: what we hold — the clock and the ranges above our holes — the
 * events, and whether more remain. */
static bool send_message(hc_wire *w, const hc_vc *vc, const hc_hold *hold,
    const hc_sync_event *ev, size_t n, bool more)
{
    hc_buf out;
    (void)hc_buf_init(&out, 1024);
    bool ok = hc_sync_encode(&out, vc, hold, ev, n, more) && send_frame(w, out.data, out.len);
    hc_buf_free(&out);
    return ok;
}

/* One step of the session: returns false on an error, sets *done when the
 * session is over. spoke says whether we have sent a message in this
 * session. */
static bool step(hc_store *store, hc_wire *w, hc_buf *frame, hc_sync_event *page,
    hc_sync_result *res, bool *done, bool *spoke, uint32_t *stagnant)
{
    frame->len = 0;
    int rc = recv_frame(w, frame);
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
    hc_store_stats before, after;
    char store_err[256] = "";
    session_store_lock();
    hc_store_info(store, &before);
    size_t kept = hc_store_apply_at(store, msg.events, msg.n, plat_unix_ms());
    hc_store_info(store, &after);
    (void)snprintf(store_err, sizeof(store_err), "%s", hc_store_error(store));
    session_store_unlock();
    if(kept == SIZE_MAX) { /* the transaction failed: nothing was applied */
        plat_log("store: the message was not applied: %s", store_err);
        kept = 0;
    }
    res->events_in += kept;
    if(after.refused != before.refused || after.failed != before.failed
        || (msg.n > 0 && after.events == before.events)) {
        plat_log("store: of %zu event(s), %zu kept, %zu not passing the check, %zu not folded: %s",
            msg.n, kept, after.refused - before.refused, after.failed - before.failed, store_err);
    }
    if(msg.n > 0 && kept == 0 && !msg.more) {
        (*stagnant)++; /* a page of the peer's last, all of it held already */
    }
    else {
        *stagnant = 0;
    }
    if(*stagnant >= 2) {
        *done = true; /* nothing new either way for two rounds: over */
        return true;
    }
    hc_vc vc;
    hc_hold hold;
    session_store_lock();
    hc_store_clock(store, &vc, &hold);
    bool more = false;
    size_t n = hc_store_page(store, &msg.vc, &msg.hold, HC_SYNC_MAX_EVENTS,
        SYNC_PAGE_BYTES, page, &more);
    session_store_unlock();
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
        if(*spoke) {
            *done = true; /* nothing left either way: we close, the peer reads it */
            return true;
        }
        *spoke = true;
        return send_message(w, &vc, &hold, NULL, 0, false); /* the caller's hello */
    }
    *spoke = true;
    if(!send_message(w, &vc, &hold, page, n, more)) return false;
    res->events_out += n;
    return true;
}

static bool exchange(hc_store *store, hc_wire *w, bool initiator, hc_sync_result *res)
{
    hc_buf frame;
    (void)hc_buf_init(&frame, HC_SYNC_MAX_BYTES + 1024u);
    hc_sync_event *page = malloc(HC_SYNC_MAX_EVENTS * sizeof(*page));
    if(page == NULL) {
        hc_buf_free(&frame);
        return false;
    }
    bool ok = true;
    bool spoke = false;
    uint32_t stagnant = 0;
    if(initiator) {
        hc_vc vc;
        hc_hold hold;
        hc_store_clock(store, &vc, &hold);
        ok = send_message(w, &vc, &hold, NULL, 0, false);
        spoke = true;
    }
    for(uint32_t round = 0; ok && round < SYNC_ROUNDS_MAX; round++) {
        bool done = false;
        if(!step(store, w, &frame, page, res, &done, &spoke, &stagnant)) {
            ok = false;
            break;
        }
        if(done) break;
    }
    free(page);
    hc_buf_free(&frame);
    return ok;
}

static void set_timeouts_ms(int fd, uint32_t ms)
{
    struct timeval tv;
    tv.tv_sec = (time_t)(ms / 1000u);
    tv.tv_usec = (suseconds_t)((ms % 1000u) * 1000u);
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

static void set_timeouts(int fd)
{
    set_timeouts_ms(fd, SYNC_IO_TIMEOUT_MS);
}

/* ─────────────────────────── the handshake ─────────────────────────── */

#define PAIR_WAIT_MS (5u * 60u * 1000u) /* the people comparing the numbers */
#define HELLO_MAX 1024u

/* What the device directory says of a device (02 §8.3). */
typedef enum { DIR_UNKNOWN = 0, DIR_KNOWN, DIR_REVOKED } dir_word;

static dir_word directory(hc_store *store, const char *dev,
    unsigned char pk[HC_IDENTITY_PK])
{
    char sql[256], text[256];
    hc_buf out;
    dir_word word = DIR_UNKNOWN;

    (void)snprintf(sql, sizeof(sql),
        "SELECT public_key, COALESCE(revoked_at, '') FROM device"
        " WHERE id = '%s' AND deleted_at IS NULL", dev);
    (void)hc_buf_init(&out, 512u);
    session_store_lock();
    bool dumped = hc_store_dump(store, sql, &out);
    session_store_unlock();
    if(dumped && out.len < sizeof(text)) {
        memcpy(text, out.data, out.len);
        text[out.len] = '\0';
        const size_t key = strcspn(text, "\t\n");
        const char *revoked = text + key + 1u;
        const char *end = (key < out.len) ? strchr(revoked, '\n') : NULL;
        text[key] = '\0';
        if(key > 0u && end != NULL) {
            word = (end > revoked) ? DIR_REVOKED
                : (hc_identity_public_bytes(text, pk) ? DIR_KNOWN : DIR_UNKNOWN);
        }
    }
    hc_buf_free(&out);
    return word;
}

/* The refusal, said once: in the log and in the result. */
static bool refuse(char *why, size_t cap, const char *what)
{
    (void)snprintf(why, cap, "%s", what);
    plat_log("pair: refused: %s", what);
    return false;
}

/* A device paired now is given the household key, with which the
 * announcement is sealed (hc_seal.h): the offering side sends it on the
 * channel the two have just signed. */
static bool household(hc_wire *w, bool initiator, hc_session_auth *auth,
    char *why, size_t cap)
{
    hc_buf msg;
    char text[64];
    bool ok;

    (void)hc_buf_init(&msg, 128u);
    if(initiator) {
        static const char key[] = "\"household\":\"";
        ok = recv_frame(w, &msg) == 0;
        const char *at = ok ? strstr(msg.data, key) : NULL;
        ok = ok && at != NULL && strlen(at) >= sizeof(key) - 1u + 44u
            && sodium_base642bin(auth->household->bytes, HC_SEAL_KEY_BYTES,
                at + sizeof(key) - 1u, 44u, NULL, NULL, NULL,
                sodium_base64_VARIANT_ORIGINAL) == 0;
        if(!ok) (void)refuse(why, cap, "the household key did not arrive whole");
    }
    else {
        (void)sodium_bin2base64(text, sizeof(text), auth->household->bytes,
            HC_SEAL_KEY_BYTES, sodium_base64_VARIANT_ORIGINAL);
        msg.len = 0;
        ok = hc_buf_puts(&msg, "{\"v\":1,\"household\":")
            && hc_buf_put_json_str(&msg, text, strlen(text)) && hc_buf_putc(&msg, '}')
            && send_frame(w, msg.data, msg.len);
        if(!ok) (void)refuse(why, cap, "the household key could not be sent");
    }
    hc_buf_free(&msg);
    return ok;
}

/* The handshake's working set. */
typedef struct {
    hc_buf mine, theirs, sig;
    hc_arena arena;
} hs_t;

/* The signed handshake, as the initiator or the responder. Who is trusted:
 * the key the directory holds for the peer's id; a device the directory
 * does not know only through a pairing — the offering side answers a
 * request that proves its code, then the two people compare the safety
 * number on both screens and give their answer — and a revoked one never.
 * The client end binds the channel to what was signed: the certificate
 * the responder names is the one it presented, and only then does it sign;
 * the server end, which sees no certificate of the client's, proceeds only
 * on the client's signature after that. */
static bool hs_run(hc_store *store, hc_wire *w, bool initiator,
    hc_session_auth *auth, hc_sync_result *res, char *why, size_t cap, hs_t *h)
{
    hc_hello a, b; /* the initiator's, the responder's */
    unsigned char own[HC_HANDSHAKE_HASH], seen[HC_HANDSHAKE_HASH];
    unsigned char trusted[HC_IDENTITY_PK];
    const hc_hello *peer;
    dir_word word;
    bool paired = false;
    bool handover = false;
    bool ok;

    tls_own_hash(own);
    tls_peer_hash(w->tls, seen);
    int64_t wall = (int64_t)plat_unix_ms() + auth->wall_offset_ms;
    ok = hc_handshake_hello(&h->mine, auth->id, own,
        (wall > 0) ? (uint64_t)wall : 0u,
        (initiator && auth->request_code[0] != '\0') ? auth->request_code : NULL);
    if(ok) {
        ok = initiator ? send_frame(w, h->mine.data, h->mine.len) && recv_frame(w, &h->theirs) == 0
            : recv_frame(w, &h->theirs) == 0 && send_frame(w, h->mine.data, h->mine.len);
    }
    if(ok) {
        ok = hc_handshake_read(h->mine.data, h->mine.len, &h->arena, initiator ? &a : &b)
            && hc_handshake_read(h->theirs.data, h->theirs.len, &h->arena, initiator ? &b : &a);
    }
    if(!ok) {
        return refuse(why, cap, "cannot say what this device is, or the peer's hello is not one of ours");
    }
    const uint64_t local_wall = initiator ? a.unix_ms : b.unix_ms;
    const uint64_t peer_wall = initiator ? b.unix_ms : a.unix_ms;
    const int64_t rel = (peer_wall >= local_wall)
        ? (int64_t)(peer_wall - local_wall)
        : -(int64_t)(local_wall - peer_wall);
    if(rel > (int64_t)HC_CLOCK_SKEW_MS || rel < -(int64_t)HC_CLOCK_SKEW_MS) {
        res->skew = true;
        res->skew_ms = rel;
        const uint64_t mag = (uint64_t)((rel < 0) ? -rel : rel);
        char msg[160];
        (void)snprintf(msg, sizeof(msg), "device clock skew: %s by %llu ms (limit %llu ms)",
            (rel < 0) ? "this device is ahead" : "the peer is ahead",
            (unsigned long long)mag, (unsigned long long)HC_CLOCK_SKEW_MS);
        return refuse(why, cap, msg);
    }
    peer = initiator ? &b : &a;
    word = directory(store, peer->dev, trusted);
    if(word == DIR_REVOKED) {
        return refuse(why, cap, "the directory holds this device as revoked");
    }
    /* a pairing request must prove the code, even when the directory
     * already knows the asking device (a retry after a broken exchange) */
    if(!initiator && peer->pair && !hc_pair_proof_ok(auth->offer_code, peer)) {
        return refuse(why, cap, "no pairing is offered for this code");
    }
    /* this side asked to pair, or the peer did and proves the code */
    const bool pairing = initiator ? (auth->request_code[0] != '\0') : peer->pair;
    if(word == DIR_UNKNOWN && !pairing) {
        return refuse(why, cap, initiator ? "the device is in no directory, and this device asked not to pair"
            : "the device is in no directory, and asks not to pair");
    }
    if(pairing) {
        /* both screens show the number even when one side already knows
         * the other's key (a device restored from a bundle) */
        hc_safety_number(auth->id->pk, peer->pk, auth->safety);
        if(auth->on_safety != NULL) {
            auth->on_safety(auth->ctx, auth->safety);
        }
        plat_log("pair: the safety number of %.6s and %.6s: %s", auth->id->dev + 30,
            peer->dev + 30, auth->safety);
        const uint64_t until = plat_unix_ms() + PAIR_WAIT_MS;
        while(atomic_load_explicit(auth->answer, memory_order_acquire) == 0
            && plat_unix_ms() < until) {
            (void)usleep(50000);
        }
        if(atomic_load_explicit(auth->answer, memory_order_acquire) != 1) {
            return refuse(why, cap, "the safety number was not confirmed on this device");
        }
        if(word == DIR_UNKNOWN) {
            memcpy(trusted, peer->pk, HC_IDENTITY_PK);
            paired = true;
        }
        handover = true;
    }
    if(initiator && memcmp(b.cert, seen, HC_HANDSHAKE_HASH) != 0) {
        return refuse(why, cap, "the certificate signed is not the one the channel presented");
    }
    if(handover) {
        set_timeouts_ms(w->fd, PAIR_WAIT_MS + 30000u);
    }
    /* recv_frame appends: each buffer starts empty */
    h->sig.len = 0;
    if(initiator) {
        ok = recv_frame(w, &h->sig) == 0;
        if(!ok) {
            (void)refuse(why, cap, "the peer's signature did not arrive");
        }
        else if(!hc_handshake_verify(h->sig.data, h->sig.len, &h->arena, trusted, &a, &b)) {
            ok = false;
            (void)refuse(why, cap, "the peer's signature does not hold under its key");
        }
        else if(!hc_handshake_sign(&h->sig, auth->id, &a, &b)
            || !send_frame(w, h->sig.data, h->sig.len)) {
            ok = false;
            (void)refuse(why, cap, "this device's signature could not be sent");
        }
    }
    else {
        ok = hc_handshake_sign(&h->sig, auth->id, &a, &b)
            && send_frame(w, h->sig.data, h->sig.len);
        if(!ok) {
            (void)refuse(why, cap, "this device's signature could not be sent");
        }
        else if((h->sig.len = 0, recv_frame(w, &h->sig)) != 0) {
            ok = false;
            (void)refuse(why, cap, "the peer's signature did not arrive");
        }
        else if(!hc_handshake_verify(h->sig.data, h->sig.len, &h->arena, trusted, &a, &b)) {
            ok = false;
            (void)refuse(why, cap, "the peer's signature does not hold under its key");
        }
    }
    if(handover) {
        set_timeouts(w->fd);
    }
    if(!ok) {
        return false;
    }
    memcpy(res->peer_pk, trusted, HC_IDENTITY_PK);
    (void)snprintf(res->peer, sizeof(res->peer), "%s", peer->dev);
    res->paired = paired || handover;
    plat_log("pair: %s %.6s: %s", initiator ? "a session with" : "a session for", peer->dev + 30,
        paired ? "paired by the safety number"
            : (handover ? "household key handed over" : "known from the directory"));
    return !handover || household(w, initiator, auth, why, cap);
}

static bool handshake(hc_store *store, hc_wire *w, bool initiator,
    hc_session_auth *auth, hc_sync_result *res, char *why, size_t cap)
{
    hs_t h;
    bool ok;

    (void)hc_buf_init(&h.mine, HELLO_MAX);
    (void)hc_buf_init(&h.theirs, HELLO_MAX);
    (void)hc_buf_init(&h.sig, 256u);
    (void)hc_arena_init(&h.arena, 16u * 1024u, 1024u * 1024u);
    ok = hs_run(store, w, initiator, auth, res, why, cap, &h);
    hc_buf_free(&h.mine);
    hc_buf_free(&h.theirs);
    hc_buf_free(&h.sig);
    hc_arena_free(&h.arena);
    return ok;
}

/* A device paired now must have come into the directory with the key the
 * safety number stood for: its own record, arrived with the events. */
static bool paired_record(hc_store *store, const hc_sync_result *res, char *why, size_t cap)
{
    unsigned char got[HC_IDENTITY_PK];

    if(!res->paired) {
        return true;
    }
    if(directory(store, res->peer, got) != DIR_KNOWN
        || memcmp(got, res->peer_pk, HC_IDENTITY_PK) != 0) {
        return refuse(why, cap, "paired, but the directory does not hold the device"
            " with the key the safety number stood for");
    }
    return true;
}

/* TLS, the handshake, then the events; the socket is closed here. */
static bool run(hc_store *store, int fd, bool initiator, hc_session_auth *auth,
    hc_sync_result *res)
{
    char err[160];
    hc_wire w;
    bool ok;

    memset(&w, 0, sizeof(w));
    w.fd = fd;
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags >= 0) (void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    set_timeouts(fd);
    w.tls = tls_open(fd, !initiator, err, sizeof(err));
    ok = (w.tls != NULL);
    if(!ok) {
        plat_log("tls: %s", err);
        (void)snprintf(res->why, sizeof(res->why), "TLS: %.120s", err);
    }
    else if(!handshake(store, &w, initiator, auth, res, res->why, sizeof(res->why))) {
        plat_log("pair: as the %s", initiator ? "initiator" : "responder");
        res->refused = true;
        ok = false;
    }
    else {
        ok = exchange(store, &w, initiator, res)
            && paired_record(store, res, res->why, sizeof(res->why));
    }
    tls_close(w.tls);
    (void)close(fd);
    return ok;
}

bool session_responder(hc_store *store, int fd, hc_session_auth *auth, hc_sync_result *res)
{
    return run(store, fd, false, auth, res);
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

bool session_initiator(hc_store *store, uint16_t port, const hc_announce_addr *addr,
    size_t n, hc_session_auth *auth, hc_sync_result *res)
{
    for(size_t i = 0; i < n; i++) {
        if(addr[i].family != 4u) continue;
        uint32_t host = ((uint32_t)addr[i].bytes[0] << 24)
            | ((uint32_t)addr[i].bytes[1] << 16) | ((uint32_t)addr[i].bytes[2] << 8)
            | (uint32_t)addr[i].bytes[3];
        int fd = connect_one(host, port);
        if(fd < 0) continue;
        hc_sync_result attempt;
        memset(&attempt, 0, sizeof(attempt));
        const bool ok = run(store, fd, true, auth, &attempt);
        *res = attempt;
        if(ok) {
            return true;
        }
        if(attempt.refused) {
            return false; /* the peer answered and refused; another address will not help */
        }
    }
    return false;
}
