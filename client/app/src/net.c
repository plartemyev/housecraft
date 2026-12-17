/* net.c — see net.h. The shapes are the design's (12 §7): a listener that
 * is always there and never awake, an announcement only in front, a knock
 * to remembered addresses every quarter of an hour, the two searches for
 * a missing peer. One thread polls the sockets; between a knock and the
 * next it holds no lock and turns no wheel — a woken listener is woken by
 * the datagram itself.
 */

#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hc_announce.h"
#include "hc_id.h"
#include "hc_seal.h"
#include "platform.h"
#include "store.h"
#include "session.h"

#define WAKE_LEASE_MS 15000u     /* a woken listener holds the processor until its peer has connected */
#define SESSION_LEASE_MS 60000u
#define ANSWER_WAIT_MS 3000u     /* a knock waits this long for answers */
#define ANNOUNCE_MIN_MS 1000u    /* the announcement interval doubles up to the maximum: low, and falling */
#define ANNOUNCE_MAX_MS 60000u
#define SEARCH_SLOW_MS 2000u
#define SEARCH_FAST_MS 40u
#define SEARCH_SLOW_LIMIT 256u
#define SEARCH_FAST_LIMIT 4096u
#define SKIP_MAX 8u
#define DGRAMS_PER_WAKE 64u

typedef struct {
    uint32_t addr, mask, bcast; /* host byte order */
    int sock; /* UDP, bound to addr: the source address of what leaves through it */
    bool multicast; /* the interface carries multicast */
} local_t;

static local_t local[HC_NET_MAX_ADDR];
static size_t n_local;
static int udp_rx = -1, tcp_listen = -1, wake_pipe[2] = { -1, -1 };
static pthread_t thread;
static pthread_mutex_t start_mu = PTHREAD_MUTEX_INITIALIZER;
static bool started, start_failed;
static volatile bool running = true;

static hc_seal_key key;
static char dev_id[HC_ID_TEXT];
static char key_fp[17];
static uint8_t label[8];

/* The schedule: the net thread's alone. */
static bool foreground;
static uint32_t announce_gap = ANNOUNCE_MIN_MS;
static uint64_t announce_at; /* 0: none */
static uint64_t await_until; /* 0: not waiting for answers */
static bool search_on;
static uint64_t search_at;
static uint32_t search_pace, search_limit, search_asked, search_index;
static uint32_t search_net, search_mask, search_center;
static uint32_t skip[SKIP_MAX];
static size_t n_skip;

static hc_net_status st; /* the snapshot; st_mu guards it between the threads */
static bool foreground_wanted; /* set by the interface before the thread may exist */
static bool quiet; /* the lab switch of net_quiet(): nothing announced in front */
static uint32_t exempt_ticks; /* the exemption is asked of the platform every tenth refresh */
static bool exempt;
static pthread_mutex_t st_mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *contact_log;

/* ---------------- local addresses ---------------- */

static uint32_t be32(const uint8_t *b)
{
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8)
        | (uint32_t)b[3];
}

static void to_wire(uint32_t a, uint8_t *b)
{
    b[0] = (uint8_t)(a >> 24);
    b[1] = (uint8_t)(a >> 16);
    b[2] = (uint8_t)(a >> 8);
    b[3] = (uint8_t)a;
}

static bool local_is_ours(uint32_t a)
{
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].addr == a) return true;
    }
    return false;
}

static int bind_udp(uint32_t addr)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if(s < 0) return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(addr);
    if(bind(s, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        (void)close(s);
        return -1;
    }
    int on = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    return s;
}

/* Note one address of the table unless it is there already. */
static void note_local(local_t *table, size_t *n, const local_t *l)
{
    for(size_t i = 0; i < *n; i++) {
        if(table[i].addr == l->addr) return;
    }
    if(*n < HC_NET_MAX_ADDR) {
        table[(*n)++] = *l;
    }
}

/* One socket per local IPv4 address, refreshed before anything is sent:
 * addresses change under a phone. */
static void locals_refresh(void)
{
    local_t now[HC_NET_MAX_ADDR];
    size_t n_now = 0;
    struct ifaddrs *ifa = NULL;
    if(getifaddrs(&ifa) == 0) {
        for(struct ifaddrs *it = ifa; it != NULL; it = it->ifa_next) {
            if(it->ifa_addr == NULL || it->ifa_addr->sa_family != AF_INET) continue;
            if((it->ifa_flags & IFF_UP) == 0 || (it->ifa_flags & IFF_LOOPBACK) != 0) continue;
            const struct sockaddr_in *sin = (const struct sockaddr_in *)it->ifa_addr;
            uint32_t a = ntohl(sin->sin_addr.s_addr);
            /* unspecified, loopback and link-local addresses reach nobody */
            if((a >> 24u) == 0u || (a >> 24u) == 127u || (a & 0xffff0000u) == 0xa9fe0000u) continue;
            local_t l;
            memset(&l, 0, sizeof(l));
            l.addr = a;
            l.sock = -1;
            l.mask = 0xffffffffu;
            l.multicast = (it->ifa_flags & IFF_MULTICAST) != 0;
            if(it->ifa_netmask != NULL && it->ifa_netmask->sa_family == AF_INET) {
                l.mask = ntohl(((const struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr);
            }
            if((it->ifa_flags & IFF_BROADCAST) && it->ifa_broadaddr != NULL
                && it->ifa_broadaddr->sa_family == AF_INET) {
                l.bcast = ntohl(((const struct sockaddr_in *)it->ifa_broadaddr)->sin_addr.s_addr);
            }
            note_local(now, &n_now, &l);
        }
        freeifaddrs(ifa);
    }
    for(size_t i = 0; i < n_local; i++) {
        bool kept = false;
        for(size_t k = 0; k < n_now && !kept; k++) {
            kept = (now[k].addr == local[i].addr);
        }
        if(!kept && local[i].sock >= 0) {
            (void)close(local[i].sock);
        }
    }
    for(size_t k = 0; k < n_now; k++) {
        for(size_t i = 0; i < n_local && now[k].sock < 0; i++) {
            if(local[i].addr == now[k].addr) now[k].sock = local[i].sock;
        }
        if(now[k].sock < 0) now[k].sock = bind_udp(now[k].addr);
    }
    memcpy(local, now, sizeof(now));
    n_local = n_now;
}

/* The group is joined on every interface that carries multicast: that is
 * what lets the announcement in (12 §7.1). Joining again is harmless. */
static void membership_sync(void)
{
    struct in_addr g;
    if(inet_pton(AF_INET, HC_NET_GROUP, &g) != 1) return;
    for(size_t i = 0; i < n_local; i++) {
        if(!local[i].multicast) continue;
        struct ip_mreqn mreq;
        memset(&mreq, 0, sizeof(mreq));
        mreq.imr_multiaddr = g;
        mreq.imr_address.s_addr = htonl(local[i].addr);
        (void)setsockopt(udp_rx, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
    }
}

/* ---------------- identity ---------------- */

static bool file_write(const char *path, const void *data, size_t len)
{
    char tmp[608];
    (void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if(f == NULL) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    (void)fclose(f);
    return ok && rename(tmp, path) == 0;
}

static bool file_slurp(const char *path, char *out, size_t cap, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if(f == NULL) return false;
    size_t n = fread(out, 1, cap, f);
    bool ok = !ferror(f);
    (void)fclose(f);
    *len = n;
    return ok;
}

static bool key_load(const char *dir, const char *passphrase)
{
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/net.key", dir);
    uint8_t bytes[HC_SEAL_KEY_BYTES];
    size_t len = 0;
    bool have = file_slurp(path, (char *)bytes, sizeof(bytes), &len) && len == HC_SEAL_KEY_BYTES;
    if(!have) {
        if(passphrase != NULL && passphrase[0] != '\0') {
            hc_seal_key_from_passphrase(&key, passphrase, strlen(passphrase));
            plat_log("net: the key comes from the passphrase given");
        }
        else {
            hc_seal_key_random(&key);
            plat_log("net: a key was made at random");
        }
        memcpy(bytes, key.bytes, HC_SEAL_KEY_BYTES);
        if(!file_write(path, bytes, HC_SEAL_KEY_BYTES)) {
            plat_log("net: cannot keep the key in %s", path);
            return false;
        }
    }
    memcpy(key.bytes, bytes, HC_SEAL_KEY_BYTES);
    hc_seal_key_fingerprint(&key, key_fp);
    return true;
}

static bool device_load(const char *dir)
{
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/device.id", dir);
    char text[64];
    size_t len = 0;
    uint8_t id[HC_ID_BYTES];
    bool have = file_slurp(path, text, sizeof(text) - 1u, &len);
    text[len] = '\0';
    if(have) {
        text[strcspn(text, "\r\n")] = '\0';
        have = hc_id_parse(text, id);
    }
    if(have) { /* hc_id_parse wrote id; the text itself is the id */
        size_t n = strlen(text);
        if(n >= sizeof(dev_id)) return false;
        memcpy(dev_id, text, n + 1u);
    }
    else {
        (void)hc_id_uuid7(plat_unix_ms(), dev_id);
        size_t n = strlen(dev_id);
        text[n] = '\n';
        memcpy(text, dev_id, n);
        if(!file_write(path, text, n + 1u)) return false;
    }
    randombytes_buf(label, sizeof(label));
    plat_log("net: device %s, key %s", dev_id, key_fp);
    return true;
}

/* ---------------- sealed sends ---------------- */

/* The socket whose address shares the destination's network, else the first. */
static size_t sock_index(uint32_t dst)
{
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].sock >= 0 && local[i].mask != 0
            && (local[i].addr & local[i].mask) == (dst & local[i].mask)) {
            return i;
        }
    }
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].sock >= 0) return i;
    }
    return n_local; /* none */
}

static void fill_announce(hc_announce *a, hc_announce_kind kind)
{
    memset(a, 0, sizeof(*a));
    a->kind = (uint8_t)kind;
    a->tcp_port = (uint16_t)HC_NET_TCP_PORT;
    memcpy(a->label, label, sizeof(a->label));
    (void)hc_id_parse(dev_id, a->dev);
    a->unix_ms = plat_unix_ms();
    for(size_t i = 0; i < n_local && a->n_addr < HC_ANNOUNCE_MAX_ADDR; i++) {
        a->addr[a->n_addr].family = 4u;
        to_wire(local[i].addr, a->addr[a->n_addr].bytes);
        a->n_addr++;
    }
}

static bool send_sealed(const hc_announce *a, uint32_t dst, uint16_t port, size_t via)
{
    if(via >= n_local || local[via].sock < 0) return false;
    uint8_t wire[HC_ANNOUNCE_MAX_SEALED];
    size_t n = 0;
    if(!hc_announce_seal(&key, a, wire, sizeof(wire), &n)) return false;
    struct in_addr src = { .s_addr = htonl(local[via].addr) };
    (void)setsockopt(local[via].sock, IPPROTO_IP, IP_MULTICAST_IF, &src, sizeof(src));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(dst);
    return sendto(local[via].sock, wire, n, 0, (struct sockaddr *)&sa, sizeof(sa)) == (ssize_t)n;
}

static bool send_to(const hc_announce *a, uint32_t dst)
{
    return send_sealed(a, dst, (uint16_t)HC_NET_UDP_PORT, sock_index(dst));
}

/* ---------------- announce, knock, search ---------------- */

/* Whether an address is the broadcast address of a network we are on. */
static bool local_bcast_of(uint32_t dst)
{
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].bcast != 0 && local[i].bcast == dst) return true;
    }
    return false;
}

static void bump(uint32_t *counter, uint32_t by)
{
    pthread_mutex_lock(&st_mu);
    *counter += by;
    pthread_mutex_unlock(&st_mu);
}

static void do_announce(void)
{
    locals_refresh();
    membership_sync();
    hc_announce a;
    fill_announce(&a, HC_ANNOUNCE_KIND_ANNOUNCE);
    struct in_addr g;
    uint32_t group = (inet_pton(AF_INET, HC_NET_GROUP, &g) == 1) ? ntohl(g.s_addr) : 0;
    uint32_t sent = 0;
    for(size_t i = 0; i < n_local; i++) {
        if(group != 0 && local[i].multicast && send_sealed(&a, group, HC_NET_UDP_PORT, i)) sent++;
        if(local[i].bcast != 0 && local[i].bcast != 0xffffffffu && local[i].bcast != local[i].addr
            && send_sealed(&a, local[i].bcast, HC_NET_UDP_PORT, i)) sent++;
    }
    bump(&st.announces_sent, sent);
    plat_log("announce: %u datagram(s) from %zu address(es)", sent, n_local);
    announce_at = plat_mono_ms() + announce_gap;
    announce_gap = (announce_gap < ANNOUNCE_MAX_MS / 2u) ? announce_gap * 2u : ANNOUNCE_MAX_MS;
}

static void do_knock(void)
{
    locals_refresh();
    hc_announce a;
    fill_announce(&a, HC_ANNOUNCE_KIND_KNOCK);
    size_t n = 0;
    const hc_peer *peers = store_peers(&n);
    uint32_t sent = 0;
    for(size_t p = 0; p < n; p++) {
        for(size_t i = 0; i < peers[p].n_addr; i++) {
            if(peers[p].addr[i].family == 4u && send_to(&a, be32(peers[p].addr[i].bytes))) sent++;
        }
    }
    bump(&st.knocks_sent, sent);
    plat_log("knock: %u datagram(s) to %zu peer(s)", sent, n);
    await_until = plat_mono_ms() + ANSWER_WAIT_MS;
    plat_wake_lock(ANSWER_WAIT_MS + 5000u);
}

static bool skipped(uint32_t a)
{
    for(size_t i = 0; i < n_skip; i++) {
        if(skip[i] == a) return true;
    }
    return false;
}

static void search_start(uint32_t pace, uint32_t limit)
{
    locals_refresh();
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].mask == 0 || local[i].mask == 0xffffffffu) continue;
        search_mask = local[i].mask;
        search_net = local[i].addr & local[i].mask;
        search_center = local[i].addr & ~local[i].mask;
        search_on = true;
        search_pace = pace;
        search_limit = limit;
        search_asked = 0;
        search_index = 0;
        search_at = plat_mono_ms();
        plat_log("search: asking up to %u address(es) around the phone's own", limit);
        return;
    }
    plat_log("search: no network with a range to ask");
}

/* The next address of the range: the phone's own, then outward in both
 * directions (D53). Returns false when the range is exhausted. */
static bool search_next(uint32_t *dst)
{
    uint32_t range = ~search_mask;
    for(uint32_t probe = 0; probe <= 2u * range; probe++) {
        uint32_t index = search_index++;
        int64_t off = (int64_t)((index + 1u) / 2u);
        if(index % 2u == 0) off = -off;
        int64_t h = (int64_t)search_center + off;
        h %= (int64_t)range;
        if(h < 0) h += (int64_t)range;
        uint32_t host = (uint32_t)h;
        if(host == 0u || host == range - 1u) continue; /* the network and the broadcast address */
        *dst = search_net | host;
        if(host == search_center || skipped(*dst) || local_is_ours(*dst)) continue;
        return true;
    }
    return false;
}

static void search_step(void)
{
    hc_announce a;
    fill_announce(&a, HC_ANNOUNCE_KIND_KNOCK);
    uint32_t dst = 0;
    bool sent = search_next(&dst) && send_to(&a, dst);
    if(sent) search_asked++;
    if(!sent || search_asked >= search_limit) {
        search_on = false;
        plat_log("search: done after %u address(es)", search_asked);
    }
    pthread_mutex_lock(&st_mu);
    st.searching = search_on;
    st.search_asked = search_asked;
    pthread_mutex_unlock(&st_mu);
    if(search_on) search_at = plat_mono_ms() + search_pace;
}

/* ---------------- datagrams, connections, sessions ---------------- */

/* The last six characters of a device id: what the log shows. */
static void short_id(char *out, size_t cap, const char *dev)
{
    size_t n = strlen(dev);
    const char *tail = (n > 6u) ? dev + n - 6u : dev;
    size_t len = strlen(tail);
    if(len + 1u > cap) len = cap - 1u;
    memcpy(out, tail, len);
    out[len] = '\0';
}

static void session_end(const char *role, const char *peer, bool ok,
    const hc_sync_result *res)
{
    char sid[16];
    short_id(sid, sizeof(sid), peer);
    uint64_t now = plat_unix_ms();
    pthread_mutex_lock(&st_mu);
    if(ok) st.syncs++;
    else st.sessions_failed++;
    st.events_in += (uint32_t)res->events_in;
    st.events_out += (uint32_t)res->events_out;
    st.last_in = (uint32_t)res->events_in;
    st.last_out = (uint32_t)res->events_out;
    st.last_ms = res->ms;
    st.last_contact_ms = now;
    (void)snprintf(st.last_peer, sizeof(st.last_peer), "%s", peer);
    pthread_mutex_unlock(&st_mu);
    plat_log("sync %s with %s: %s, in %zu out %zu, %u ms", role, sid,
        ok ? "done" : "failed", res->events_in, res->events_out, res->ms);
    if(contact_log != NULL) {
        (void)fprintf(contact_log, "%llu %llu %s %s %d %zu %zu %u\n",
            (unsigned long long)now, (unsigned long long)plat_mono_ms(), role, peer,
            ok ? 1 : 0, res->events_in, res->events_out, res->ms);
        (void)fflush(contact_log);
    }
}

static void run_initiator(const char *peer, uint16_t port,
    const hc_announce_addr *addr, size_t n)
{
    hc_sync_result res;
    memset(&res, 0, sizeof(res));
    uint64_t t0 = plat_mono_ms();
    plat_wake_lock(SESSION_LEASE_MS);
    bool ok = session_initiator(port, addr, n, &res);
    res.ms = (uint32_t)(plat_mono_ms() - t0);
    plat_wake_release();
    res.ok = ok;
    session_end("caller", peer, ok, &res);
}

static void accept_one(void)
{
    int fd = accept(tcp_listen, NULL, NULL);
    if(fd < 0) return;
    hc_sync_result res;
    memset(&res, 0, sizeof(res));
    uint64_t t0 = plat_mono_ms();
    plat_wake_lock(SESSION_LEASE_MS);
    bool ok = session_responder(fd, &res);
    res.ms = (uint32_t)(plat_mono_ms() - t0);
    plat_wake_release();
    res.ok = ok;
    session_end("listener", "peer", ok, &res);
}

static void on_datagram(const uint8_t *buf, size_t n, const struct sockaddr_in *src, uint32_t dst)
{
    hc_announce a;
    if(!hc_announce_open(&key, buf, n, plat_unix_ms(), &a)) {
        bump(&st.datagrams_bad, 1); /* not ours, not this household's, or replayed */
        return;
    }
    char sdev[HC_ANNOUNCE_DEV_TEXT], ip[INET_ADDRSTRLEN], sid[16];
    hc_announce_dev_text(&a, sdev);
    if(strcmp(sdev, dev_id) == 0) return; /* our own, looped back */
    (void)inet_ntop(AF_INET, &src->sin_addr, ip, sizeof(ip));
    short_id(sid, sizeof(sid), sdev);
    uint32_t from = ntohl(src->sin_addr.s_addr);
    (void)store_peer_touch(sdev, a.tcp_port, a.addr, a.n_addr, ip);
    plat_wake_lock(WAKE_LEASE_MS); /* woken by the datagram: stay up for what follows */
    if(a.kind == HC_ANNOUNCE_KIND_ANSWER) {
        bump(&st.answers_rcvd, 1);
        await_until = 0;
        search_on = false; /* a peer answered: the search stops */
        plat_log("net: answer from %s at %s", sid, ip);
        const hc_peer *p = store_find(sdev);
        if(p != NULL) run_initiator(sdev, p->tcp_port, p->addr, p->n_addr);
        return;
    }
    /* a knock or an announcement: answer to the sender's listener port,
     * then wait for its connection */
    bump(&st.knocks_rcvd, 1);
    struct in_addr g;
    const char *how = "broadcast";
    if(inet_pton(AF_INET, HC_NET_GROUP, &g) == 1 && dst == ntohl(g.s_addr)) {
        how = "the group";
    }
    else if(!local_bcast_of(dst) && (dst & 0xf0000000u) != 0xe0000000u
        && (dst & 0xff000000u) != 0xff000000u) {
        how = "unicast";
    }
    plat_log("net: %s from %s at %s to %s, answering",
        (a.kind == HC_ANNOUNCE_KIND_KNOCK) ? "knock" : "announce", sid, ip, how);
    hc_announce mine;
    fill_announce(&mine, HC_ANNOUNCE_KIND_ANSWER);
    (void)send_to(&mine, from);
}

/* ---------------- status ---------------- */

static void status_refresh(void)
{
    pthread_mutex_lock(&st_mu);
    st.running = running;
    st.foreground = foreground;
    st.searching = search_on;
    st.n_addr = n_local;
    for(size_t i = 0; i < n_local && i < HC_NET_MAX_ADDR; i++) {
        struct in_addr a = { .s_addr = htonl(local[i].addr) };
        (void)inet_ntop(AF_INET, &a, st.addr[i], sizeof(st.addr[i]));
    }
    (void)snprintf(st.dev, sizeof(st.dev), "%s", dev_id);
    (void)snprintf(st.key_fp, sizeof(st.key_fp), "%s", key_fp);
    if(exempt_ticks == 0) exempt = plat_battery_exempt();
    exempt_ticks = (exempt_ticks + 1u) % 10u;
    st.battery_exempt = exempt;
    st.events = store_count();
    st.own_events = store_own_count();
    size_t n = 0;
    const hc_peer *peers = store_peers(&n);
    st.peers = n;
    size_t used = 0;
    st.peers_text[0] = '\0';
    for(size_t i = 0; i < n; i++) {
        char sid[16], line[160];
        short_id(sid, sizeof(sid), peers[i].dev);
        uint64_t ago = (peers[i].last_ms != 0) ? (plat_unix_ms() - peers[i].last_ms) / 1000u : 0;
        int w = snprintf(line, sizeof(line), "%s  %us ago  %zu addr\n", sid,
            (unsigned)ago, peers[i].n_addr);
        if(w < 0 || used + (size_t)w >= sizeof(st.peers_text)) break;
        memcpy(st.peers_text + used, line, (size_t)w);
        used += (size_t)w;
        st.peers_text[used] = '\0';
    }
    pthread_mutex_unlock(&st_mu);
}

void net_status(hc_net_status *out)
{
    pthread_mutex_lock(&st_mu);
    *out = st;
    pthread_mutex_unlock(&st_mu);
}

/* ---------------- commands and the thread ---------------- */

static bool post(uint8_t cmd, uint32_t arg)
{
    if(wake_pipe[1] < 0) return false;
    uint8_t msg[5] = { cmd, (uint8_t)arg, (uint8_t)(arg >> 8), (uint8_t)(arg >> 16),
        (uint8_t)(arg >> 24) };
    return write(wake_pipe[1], msg, sizeof(msg)) == (ssize_t)sizeof(msg);
}

void net_foreground(bool on)
{
    pthread_mutex_lock(&st_mu);
    foreground_wanted = on;
    pthread_mutex_unlock(&st_mu);
    (void)post(on ? 'f' : 'b', 0);
}
void net_announce(void) { (void)post('a', 0); }
void net_quiet(void) { quiet = true; }
void net_knock(void) { (void)post('k', 0); }
void net_search_slow(void) { (void)post('s', 0); }
void net_search_aggressive(void) { (void)post('g', 0); }
void net_add_events(uint32_t count) { (void)post('e', count); }

void net_skip(const char *ip)
{
    struct in_addr a;
    if(inet_pton(AF_INET, ip, &a) == 1) {
        (void)post('x', ntohl(a.s_addr));
    }
}

static void command(uint8_t cmd, uint32_t arg)
{
    switch(cmd) {
        case 'a':
            announce_at = plat_mono_ms();
            break;
        case 'k':
            do_knock();
            break;
        case 's':
            search_start(SEARCH_SLOW_MS, SEARCH_SLOW_LIMIT);
            break;
        case 'g':
            search_start(SEARCH_FAST_MS, SEARCH_FAST_LIMIT);
            break;
        case 'x':
            if(n_skip < SKIP_MAX) skip[n_skip++] = arg;
            break;
        case 'e':
            if(store_add_group(arg)) plat_log("store: a group of %u note(s) written", arg);
            else plat_log("store: the group was not written");
            break;
        case 'f':
            foreground = true;
            plat_multicast_lock(true);
            announce_gap = ANNOUNCE_MIN_MS;
            announce_at = quiet ? 0 : plat_mono_ms();
            break;
        case 'b':
            foreground = false;
            plat_multicast_lock(false);
            announce_at = 0;
            break;
        default:
            break;
    }
}

static void commands_drain(void)
{
    uint8_t buf[5u * 16u];
    ssize_t got = read(wake_pipe[0], buf, sizeof(buf));
    for(ssize_t i = 0; i + 4 < got; i += 5) {
        uint32_t arg = (uint32_t)buf[i + 1] | ((uint32_t)buf[i + 2] << 8)
            | ((uint32_t)buf[i + 3] << 16) | ((uint32_t)buf[i + 4] << 24);
        command(buf[i], arg);
    }
}

/* One datagram, with the address it was sent to (IP_PKTINFO): the group
 * address means multicast, a broadcast address broadcast, anything else a
 * unicast knock. */
static ssize_t recv_dgram(uint8_t *buf, size_t cap, struct sockaddr_in *src, uint32_t *dst)
{
    struct iovec iov = { .iov_base = buf, .iov_len = cap };
    union {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(struct in_pktinfo))];
    } control;
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_name = src;
    msg.msg_namelen = sizeof(*src);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control.bytes;
    msg.msg_controllen = sizeof(control.bytes);
    ssize_t n = recvmsg(udp_rx, &msg, MSG_DONTWAIT);
    *dst = 0;
    for(struct cmsghdr *c = CMSG_FIRSTHDR(&msg); n > 0 && c != NULL; c = CMSG_NXTHDR(&msg, c)) {
        if(c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            struct in_pktinfo info;
            memcpy(&info, CMSG_DATA(c), sizeof(info));
            *dst = ntohl(info.ipi_addr.s_addr);
        }
    }
    return n;
}

static void datagrams_drain(void)
{
    uint8_t buf[2048];
    for(uint32_t i = 0; i < DGRAMS_PER_WAKE; i++) {
        struct sockaddr_in src;
        uint32_t dst = 0;
        ssize_t n = recv_dgram(buf, sizeof(buf), &src, &dst);
        if(n <= 0) return;
        if(src.sin_family == AF_INET) {
            struct in_addr g;
            uint32_t group = (inet_pton(AF_INET, HC_NET_GROUP, &g) == 1) ? ntohl(g.s_addr) : 0;
            uint32_t *counter = &st.rx_ucast;
            if(dst == group) counter = &st.rx_mcast;
            else if((dst & 0xf0000000u) == 0xe0000000u || (dst & 0xff000000u) == 0xff000000u
                || dst == local_bcast_of(dst)) counter = &st.rx_bcast;
            bump(counter, 1);
            on_datagram(buf, (size_t)n, &src, dst);
        }
    }
}

static int next_timeout(void)
{
    uint64_t now = plat_mono_ms(), next = 0;
    if(foreground && announce_at != 0) next = announce_at;
    if(await_until != 0 && (next == 0 || await_until < next)) next = await_until;
    if(search_on && (next == 0 || search_at < next)) next = search_at;
    if(next == 0) return -1; /* nothing to do until a datagram, a connection or a command */
    return (next > now) ? (int)(next - now) : 0;
}

static void *net_thread(void *arg)
{
    (void)arg;
    locals_refresh();
    membership_sync();
    plat_log("net: listening on %u/tcp, knocks on %u/udp, %zu address(es)",
        HC_NET_TCP_PORT, HC_NET_UDP_PORT, n_local);
    /* the interface may have come to the front before this thread existed */
    pthread_mutex_lock(&st_mu);
    bool front = foreground_wanted;
    pthread_mutex_unlock(&st_mu);
    if(front) command('f', 0);
    status_refresh();
    while(running) {
        struct pollfd fds[3] = {
            { .fd = udp_rx, .events = POLLIN, .revents = 0 },
            { .fd = tcp_listen, .events = POLLIN, .revents = 0 },
            { .fd = wake_pipe[0], .events = POLLIN, .revents = 0 },
        };
        int rc = poll(fds, 3, next_timeout());
        if(rc < 0 && errno == EINTR) continue;
        if(rc < 0) {
            plat_log("net: poll failed: %s", strerror(errno));
            break;
        }
        uint64_t now = plat_mono_ms();
        if(fds[2].revents != 0) commands_drain();
        if(fds[0].revents != 0) datagrams_drain();
        if(fds[1].revents != 0) accept_one();
        if(foreground && announce_at != 0 && now >= announce_at) do_announce();
        if(await_until != 0 && now >= await_until) {
            await_until = 0;
            plat_wake_release();
        }
        if(search_on && now >= search_at) search_step();
        status_refresh();
    }
    plat_log("net: the thread stops");
    return NULL;
}

/* ---------------- start ---------------- */

static bool sockets_open(void)
{
    udp_rx = socket(AF_INET, SOCK_DGRAM, 0);
    tcp_listen = socket(AF_INET, SOCK_STREAM, 0);
    if(udp_rx < 0 || tcp_listen < 0 || pipe(wake_pipe) != 0) return false;
    int on = 1;
    (void)setsockopt(udp_rx, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    (void)setsockopt(udp_rx, IPPROTO_IP, IP_PKTINFO, &on, sizeof(on)); /* where a datagram went */
    (void)setsockopt(tcp_listen, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(HC_NET_UDP_PORT);
    if(bind(udp_rx, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        plat_log("net: cannot bind udp %u: %s", HC_NET_UDP_PORT, strerror(errno));
        return false;
    }
    sa.sin_port = htons(HC_NET_TCP_PORT);
    if(bind(tcp_listen, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(tcp_listen, 8) != 0) {
        plat_log("net: cannot listen on tcp %u: %s", HC_NET_TCP_PORT, strerror(errno));
        return false;
    }
    (void)fcntl(udp_rx, F_SETFL, fcntl(udp_rx, F_GETFL, 0) | O_NONBLOCK);
    (void)fcntl(tcp_listen, F_SETFL, fcntl(tcp_listen, F_GETFL, 0) | O_NONBLOCK);
    (void)fcntl(wake_pipe[0], F_SETFL, fcntl(wake_pipe[0], F_GETFL, 0) | O_NONBLOCK);
    (void)fcntl(wake_pipe[1], F_SETFL, fcntl(wake_pipe[1], F_GETFL, 0) | O_NONBLOCK);
    return true;
}

bool net_start(const char *dir, const char *passphrase)
{
    (void)mkdir(dir, 0700);
    pthread_mutex_lock(&start_mu);
    if(started) {
        bool r = !start_failed;
        pthread_mutex_unlock(&start_mu);
        return r;
    }
    started = true;
    bool ok = hc_seal_init() && key_load(dir, passphrase) && device_load(dir)
        && store_open(dir, dev_id) && sockets_open();
    if(ok) {
        char path[600];
        (void)snprintf(path, sizeof(path), "%s/contacts.log", dir);
        contact_log = fopen(path, "a");
        ok = pthread_create(&thread, NULL, net_thread, NULL) == 0;
    }
    start_failed = !ok;
    if(!ok) plat_log("net: cannot start");
    pthread_mutex_unlock(&start_mu);
    return ok;
}
