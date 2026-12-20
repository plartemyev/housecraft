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
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hc_action.h"
#include "hc_announce.h"
#include "hc_buf.h"
#include "hc_bundle.h"
#include "hc_db.h"
#include "hc_handshake.h"
#include "hc_identity.h"
#include "hc_id.h"
#include "hc_label.h"
#include "hc_seal.h"
#include "hc_store.h"
#include "hc_view.h"
#include "peers.h"
#include "platform.h"
#include "session.h"
#include "tls.h"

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
#define HC_BUNDLE_NAME_MAX 200u
#define HC_LAB_PASS_MAX 64u
#define PAIR_OFFER_MS (5u * 60u * 1000u) /* an offer stands this long, and for one device */
#define SESSION_QUEUE_MAX 8u

typedef struct {
    uint32_t addr, mask, bcast; /* host byte order */
    int sock; /* UDP, bound to addr: the source address of what leaves through it */
    bool multicast; /* the interface carries multicast */
} local_t;

static local_t local[HC_NET_MAX_ADDR];
static size_t n_local;
static int udp_rx = -1, tcp_listen = -1, wake_pipe[2] = { -1, -1 };
static pthread_t thread;
static pthread_t worker_thread;
static pthread_mutex_t start_mu = PTHREAD_MUTEX_INITIALIZER;
static bool started, start_failed;
static volatile bool running = true;

static hc_seal_key key;
static pthread_mutex_t key_mu = PTHREAD_MUTEX_INITIALIZER;
static hc_store *store; /* the log and its fold: the workers share it under lock */
static uint32_t pending_add; /* notes asked for before the thread existed */
static char state_dir[480];
static bool wipe_wanted; /* the store is emptied before it opens */
static uint32_t pending_skip[SKIP_MAX];
static size_t pending_skip_n;
static bool bundle_wanted[2]; /* an export, an import: asked for before the thread existed */
static bool bundle_share[2];  /* offer a successful export to the share sheet */
static char bundle_name[2][HC_BUNDLE_NAME_MAX];
static char bundle_pass[2][HC_LAB_PASS_MAX];
static uint64_t floor_kept; /* the device's own sequence as last kept on disk */
static size_t cached_events, cached_own, cached_future;
static uint64_t cached_own_seq;
static char dev_id[HC_ID_TEXT];
static char key_fp[17];
static hc_identity identity;     /* the device's key pair (hc_identity.h) */
static atomic_int pair_answer;   /* the user's answer to a safety number */
static atomic_bool pair_auto;    /* the lab's answer, given with no screen to compare on */
static bool offering;            /* a pairing is offered */
static uint64_t offer_until;     /* 0: none */
static char offer_code[HC_PAIR_CODE_DIGITS + 1u];
static char pair_safety[HC_SAFETY_TEXT + 1u];
static bool pair_wanted;         /* a pairing asked for before the thread runs */
static uint32_t pair_addr;       /* the offering device, host order */
static char pair_code[HC_PAIR_CODE_DIGITS + 1u];
static uint8_t label[8];

/* The schedule: the net thread's alone. */
static bool foreground;
static uint32_t announce_gap = ANNOUNCE_MIN_MS;
static uint64_t announce_at; /* 0: none */
static uint64_t await_until; /* 0: not waiting for answers */
static bool search_on;
static uint64_t search_at;
static uint64_t auto_search_last_ms;
static uint32_t search_pace, search_limit, search_asked;
typedef struct {
    uint32_t net, mask, center;
    uint64_t index;
} search_net_t;
static search_net_t search_nets[HC_NET_MAX_ADDR];
static size_t search_n_nets, search_net_i;
static uint32_t skip[SKIP_MAX];
static size_t n_skip;

#define MISSING_AFTER_MS (24ull * 60ull * 60ull * 1000ull)
#define AUTO_SEARCH_EVERY_MS (12ull * 60ull * 60ull * 1000ull)

static hc_net_status st; /* the snapshot; st_mu guards it between the threads */
static bool foreground_wanted; /* set by the interface before the thread may exist */
static atomic_bool quiet; /* the lab switch of net_quiet(): nothing announced in front */
static uint32_t exempt_ticks; /* the exemption is asked of the platform every tenth refresh */
static bool exempt;
static pthread_mutex_t st_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t pre_mu = PTHREAD_MUTEX_INITIALIZER;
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
    if(ok && fflush(f) != 0) ok = false;
    if(ok && fchmod(fileno(f), 0600) != 0) ok = false;
    if(ok && fsync(fileno(f)) != 0) ok = false;
    if(fclose(f) != 0) ok = false;
    if(ok && rename(tmp, path) != 0) ok = false;
    if(!ok) (void)remove(tmp);
    return ok;
}

static bool file_slurp(const char *path, char *out, size_t cap, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if(f == NULL) return false;
    size_t n = fread(out, 1, cap, f);
    int extra = fgetc(f);
    bool ok = !ferror(f) && extra == EOF;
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
    FILE *check = fopen(path, "rb");
    if(check != NULL) {
        (void)fclose(check);
        if(!file_slurp(path, (char *)bytes, sizeof(bytes), &len)
            || len != HC_SEAL_KEY_BYTES) {
            plat_log("net: the key file %s is not whole; refusing to replace it", path);
            return false;
        }
    }
    else {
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
    FILE *check = fopen(path, "rb");
    const bool exists = (check != NULL);
    if(check != NULL) (void)fclose(check);
    if(exists) {
        bool have = file_slurp(path, text, sizeof(text) - 1u, &len);
        text[len] = '\0';
        if(have) {
            text[strcspn(text, "\r\n")] = '\0';
            have = hc_id_parse(text, id);
        }
        if(!have) {
            plat_log("net: the device id file %s is not whole; refusing to replace it", path);
            return false;
        }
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
    /* the device's key pair, kept beside the id; and its TLS certificate */
    (void)snprintf(path, sizeof(path), "%s/identity", dir);
    if(!hc_identity_load(&identity, path)) {
        FILE *probe = fopen(path, "rb");
        if(probe != NULL) {
            (void)fclose(probe);
            plat_log("net: the identity file %s is not whole; refusing to replace it", path);
            return false;
        }
        unsigned char seed[HC_IDENTITY_SEED];
        randombytes_buf(seed, sizeof(seed));
        bool made = hc_identity_from_seed(&identity, dev_id, seed);
        sodium_memzero(seed, sizeof(seed));
        if(!made || !hc_identity_save(&identity, path)) {
            plat_log("net: cannot keep the device's key pair in %s", path);
            return false;
        }
    }
    if(strcmp(identity.dev, dev_id) != 0) {
        plat_log("net: the identity belongs to another device than %s", dev_id);
        return false;
    }
    {
        char err[160];
        if(!tls_init() || !tls_identity(dir, dev_id, err, sizeof(err))) {
            plat_log("net: TLS: %s", err);
            return false;
        }
    }
    randombytes_buf(label, sizeof(label));
    plat_log("net: device %s, key %s", dev_id, key_fp);
    return true;
}

/* The device's own sequence, kept beside the store (13 §4): a phone that
 * lost its log — wiped, restored from an older bundle — must not write a
 * new event under a dev:seq its peers hold with other content. */
static bool floor_load(const char *dir, uint64_t *seq)
{
    char path[600], text[32];

    *seq = 0;
    (void)snprintf(path, sizeof(path), "%s/device.seq", dir);
    FILE *f = fopen(path, "rb");
    if(f == NULL) return errno == ENOENT; /* none yet */
    size_t len = fread(text, 1, sizeof(text) - 1u, f);
    int extra = fgetc(f);
    bool bad = ferror(f) || extra != EOF || len == 0;
    (void)fclose(f);
    if(bad || text[0] < '0' || text[0] > '9') return false;
    text[len] = '\0';
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(text, &end, 10);
    if(errno != 0 || end == text) return false;
    while(*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') end++;
    if(*end != '\0') return false;
    *seq = (uint64_t)v;
    return true;
}

static bool floor_save(const char *dir, uint64_t seq)
{
    char path[600], text[32];
    int n = (int)snprintf(text, sizeof(text), "%llu\n", (unsigned long long)seq);
    (void)snprintf(path, sizeof(path), "%s/device.seq", dir);
    return n > 0 && file_write(path, text, (size_t)n);
}

/* The device's own record of the directory (02 §8.3): its public key, in
 * its own event, once — every device that pairs holds it from then on. */
static void own_record(void)
{
    char text[HC_IDENTITY_PK_TEXT], payload[256], sql[256];
    hc_buf out;
    bool known = false, ok = true;

    (void)hc_buf_init(&out, 64u);
    (void)snprintf(sql, sizeof(sql),
        "SELECT count(*) FROM device WHERE id = '%s' AND deleted_at IS NULL", dev_id);
    if(hc_store_dump(store, sql, &out) && out.len > 0u) known = (out.data[0] != '0');
    hc_buf_free(&out);
    if(known) return;
    hc_identity_public_text(&identity, text);
    (void)snprintf(payload, sizeof(payload),
        "{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\"}", dev_id, text);
    session_store_lock();
    ok = hc_store_emit(store, plat_unix_ms(), "", "device.upsert", 1, payload, strlen(payload));
    if(!ok) {
        char why[256];
        (void)snprintf(why, sizeof(why), "%s", hc_store_error(store));
        session_store_unlock();
        plat_log("net: cannot write the device's own record: %s", why);
        return;
    }
    session_store_unlock();
}

static void maybe_snapshot_locked(void);

static void store_cache_refresh(void)
{
    hc_store_stats counts;
    uint64_t seq;
    size_t future = 0;

    session_store_lock();
    maybe_snapshot_locked();
    hc_store_info(store, &counts);
    seq = hc_store_own_seq(store);
    (void)hc_store_future_events(store, plat_unix_ms(), &future);
    session_store_unlock();
    pthread_mutex_lock(&st_mu);
    cached_events = counts.events;
    cached_own = counts.own;
    cached_future = future;
    cached_own_seq = seq;
    pthread_mutex_unlock(&st_mu);
}

/* The store of dir: the core's, in SQLite (12 §13.3). */
static bool store_open(const char *dir)
{
    char path[600], err[256];
    uint64_t floor = 0;

    (void)snprintf(path, sizeof(path), "%s/housecraft.db", dir);
    pthread_mutex_lock(&pre_mu);
    bool wipe = wipe_wanted;
    wipe_wanted = false;
    pthread_mutex_unlock(&pre_mu);
    if(wipe) {
        char side[608];
        (void)snprintf(side, sizeof(side), "%s-wal", path);
        (void)remove(side);
        (void)snprintf(side, sizeof(side), "%s-shm", path);
        (void)remove(side);
        (void)remove(path);
        plat_log("net: the store was wiped, as asked");
    }
    if(!hc_store_open(&store, path, dev_id, err, sizeof(err))) {
        plat_log("net: cannot open the store %s: %s", path, err);
        store = NULL;
        return false;
    }
    if(!hc_store_set_identity(store, &identity)) {
        plat_log("net: cannot set the store identity: %s", hc_store_error(store));
        hc_store_close(store);
        store = NULL;
        return false;
    }
    (void)chmod(path, 0600);
    if(!floor_load(dir, &floor)) {
        plat_log("net: the device's sequence on disk cannot be read");
        hc_store_close(store);
        store = NULL;
        return false;
    }
    hc_store_own_floor(store, floor);
    floor_kept = floor;
    own_record();
    peers_load(dir);
    store_cache_refresh();
    plat_log("net: the store is %s, engine %s: %zu events, own sequence %llu, floor %llu",
        path, hc_db_version(), cached_events, (unsigned long long)cached_own_seq,
        (unsigned long long)floor);
    return true;
}

/* A bundle out of the store, or back into it; the log says what became of it. */
static void do_bundle(uint32_t which)
{
    char path[sizeof(state_dir) + HC_BUNDLE_NAME_MAX + 1u], pass[HC_LAB_PASS_MAX];
    char err[256];
    hc_bundle_info info;
    hc_store_stats st;
    bool ok;
    bool share;
    int n;

    if(store == NULL) return;
    if(bundle_name[which][0] == '\0') return;
    share = bundle_share[which];
    bundle_share[which] = false;
    /* a bare name goes to the state directory; a path is taken as it is */
    if(strchr(bundle_name[which], '/') != NULL) {
        n = (int)snprintf(path, sizeof(path), "%s", bundle_name[which]);
    }
    else {
        n = (int)snprintf(path, sizeof(path), "%s/%s", state_dir, bundle_name[which]);
    }
    (void)snprintf(pass, sizeof(pass), "%s", bundle_pass[which]);
    bundle_name[which][0] = '\0';
    bundle_pass[which][0] = '\0';
    if(n < 0 || (size_t)n >= sizeof(path)) {
        plat_log("bundle: the path is too long");
        return;
    }
    if(pass[0] == '\0') {
        plat_log("bundle: no passphrase given (--hc-bundle-pass)");
        return;
    }
    plat_wake_lock(SESSION_LEASE_MS);
    const uint64_t t0 = plat_mono_ms();
    memset(&st, 0, sizeof(st));
    err[0] = '\0';
    session_store_lock();
    if(which == 0) {
        ok = hc_bundle_export(store, path, pass, strlen(pass), &info, err, sizeof(err));
    }
    else {
        ok = hc_bundle_import(store, path, pass, strlen(pass), plat_unix_ms(),
            &info, err, sizeof(err));
    }
    uint64_t own_seq = hc_store_own_seq(store);
    if(ok) {
        hc_store_info(store, &st);
    }
    session_store_unlock();
    const uint32_t ms = (uint32_t)(plat_mono_ms() - t0);
    plat_wake_release();
    store_cache_refresh();
    if(ok) {
        plat_log("bundle: %s %s, %zu events, %u ms; the store holds %zu, own sequence %llu",
            (which == 0) ? "written to" : "read from", path, info.events, ms, st.events,
            (unsigned long long)own_seq);
        if(which == 0 && share) plat_share_file(path);
    }
    else {
        plat_log("bundle: not %s: %s", (which == 0) ? "written" : "read", err);
    }
}

/* Own events, the spike's traffic: a group of count notes. */
static bool add_notes(uint32_t count)
{
    if(store == NULL || count > 1000u) return false;
    char grp[HC_ID_TEXT], why[256] = "";
    bool ok = true;
    (void)hc_id_uuid7(plat_unix_ms(), grp);
    session_store_lock();
    for(uint32_t i = 0; i < count; i++) {
        char id[HC_ID_TEXT], payload[256];
        (void)hc_id_uuid7(plat_unix_ms(), id);
        (void)snprintf(payload, sizeof(payload),
            "{\"id\":\"%s\",\"text\":\"spike note %u\",\"entity\":null,\"entity_id\":null}", id, i);
        if(!hc_store_emit(store, plat_unix_ms(), grp, "note.upsert", 1, payload, strlen(payload))) {
            (void)snprintf(why, sizeof(why), "%s", hc_store_error(store));
            ok = false;
            break;
        }
    }
    session_store_unlock();
    store_cache_refresh();
    if(!ok) plat_log("store: the note was not written: %s", why);
    return ok;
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

static void key_snapshot(hc_seal_key *out)
{
    pthread_mutex_lock(&key_mu);
    *out = key;
    pthread_mutex_unlock(&key_mu);
}

static bool send_sealed(const hc_announce *a, uint32_t dst, uint16_t port, size_t via)
{
    if(via >= n_local || local[via].sock < 0) return false;
    uint8_t wire[HC_ANNOUNCE_MAX_SEALED];
    size_t n = 0;
    hc_seal_key k;
    key_snapshot(&k);
    if(!hc_announce_seal(&k, a, wire, sizeof(wire), &n)) return false;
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
    const hc_peer *peers = peers_all(&n);
    uint32_t sent = 0;
    for(size_t p = 0; p < n; p++) {
        for(size_t i = 0; i < peers[p].n_addr; i++) {
            if(peers[p].addr[i].family == 4u && send_to(&a, be32(peers[p].addr[i].bytes))) sent++;
        }
    }
    bump(&st.knocks_sent, sent);
    plat_log("knock: %u datagram(s) to %zu peer(s)", sent, n);
    if(sent > 0) {
        await_until = plat_mono_ms() + ANSWER_WAIT_MS;
        plat_wake_lock(ANSWER_WAIT_MS + 5000u);
    }
}

static void announce_broadcast_once(void)
{
    locals_refresh();
    hc_announce a;
    fill_announce(&a, HC_ANNOUNCE_KIND_ANNOUNCE);
    uint32_t sent = 0;
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].bcast != 0 && local[i].bcast != 0xffffffffu && local[i].bcast != local[i].addr
            && send_sealed(&a, local[i].bcast, HC_NET_UDP_PORT, i)) sent++;
    }
    bump(&st.announces_sent, sent);
    plat_log("announce: %u broadcast datagram(s)", sent);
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
    search_n_nets = 0;
    for(size_t i = 0; i < n_local && search_n_nets < HC_NET_MAX_ADDR; i++) {
        if(local[i].mask == 0 || local[i].mask == 0xffffffffu) continue;
        search_net_t *n = &search_nets[search_n_nets++];
        n->mask = local[i].mask;
        n->net = local[i].addr & local[i].mask;
        n->center = local[i].addr & ~local[i].mask;
        n->index = 0;
    }
    if(search_n_nets == 0) {
        plat_log("search: no network with a range to ask");
        return;
    }
    search_net_i = 0;
    search_on = true;
    search_pace = pace;
    search_limit = limit;
    search_asked = 0;
    search_at = plat_mono_ms();
    plat_log("search: asking up to %u address(es) around the phone's own", limit);
}

/* The next address of the range: the phone's own, then outward in both
 * directions (D53). Returns false when the range is exhausted. */
static bool search_next(uint32_t *dst)
{
    while(search_net_i < search_n_nets) {
        search_net_t *n = &search_nets[search_net_i];
        const uint64_t hosts = ((uint64_t)(~n->mask) + 1u);
        if(hosts <= 2u) {
            search_net_i++;
            continue;
        }
        const uint64_t bound = 2u * hosts + 4u;
        for(uint64_t probe = 0; probe < bound; probe++) {
            const uint64_t index = n->index++;
            int64_t off = (int64_t)((index + 1u) / 2u);
            if(index % 2u == 0) off = -off;
            int64_t h = (int64_t)n->center + off;
            const int64_t mod = (int64_t)hosts;
            h %= mod;
            if(h < 0) h += mod;
            const uint32_t host = (uint32_t)h;
            if(host == 0u || host == hosts - 1u) continue; /* network and broadcast */
            uint32_t cand = n->net | host;
            if(host == n->center || skipped(cand) || local_is_ours(cand)) continue;
            *dst = cand;
            return true;
        }
        search_net_i++;
    }
    return false;
}

static bool search_net_present(const search_net_t *n)
{
    for(size_t i = 0; i < n_local; i++) {
        if(local[i].mask == n->mask && (local[i].addr & local[i].mask) == n->net) {
            return true;
        }
    }
    return false;
}

static void search_step(void)
{
    locals_refresh();
    if(search_net_i >= search_n_nets || !search_net_present(&search_nets[search_net_i])) {
        search_on = false;
        plat_log("search: network went away after %u address(es)", search_asked);
    }
    else {
        hc_announce a;
        fill_announce(&a, HC_ANNOUNCE_KIND_KNOCK);
        uint32_t dst = 0;
        bool sent = search_next(&dst) && send_to(&a, dst);
        if(sent) search_asked++;
        if(!sent || search_asked >= search_limit) {
            search_on = false;
            plat_log("search: done after %u address(es)", search_asked);
        }
    }
    pthread_mutex_lock(&st_mu);
    st.searching = search_on;
    st.search_asked = search_asked;
    pthread_mutex_unlock(&st_mu);
    if(search_on) search_at = plat_mono_ms() + search_pace;
}

static void maybe_auto_search(uint64_t now)
{
    if(search_on) return;
    if(auto_search_last_ms != 0 && now < auto_search_last_ms + AUTO_SEARCH_EVERY_MS) return;
    size_t n = 0;
    const hc_peer *peers = peers_all(&n);
    if(n == 0) return;
    const uint64_t wall = plat_unix_ms();
    bool missing = false;
    for(size_t i = 0; i < n; i++) {
        if(peers[i].last_ms == 0 || (wall > peers[i].last_ms
            && wall - peers[i].last_ms > MISSING_AFTER_MS)) {
            missing = true;
            break;
        }
    }
    if(!missing) return;
    locals_refresh();
    if(n_local == 0) return;
    auto_search_last_ms = now;
    plat_log("search: a peer is missing; the slow search begins");
    search_start(SEARCH_SLOW_MS, SEARCH_SLOW_LIMIT);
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
    if(res->skew) {
        st.clock_skew = true;
        st.clock_skew_ms = res->skew_ms;
    }
    else if(ok) {
        st.clock_skew = false;
        st.clock_skew_ms = 0;
    }
    pthread_mutex_unlock(&st_mu);
    plat_log("sync %s with %s: %s, in %zu out %zu, %u ms", role, sid,
        ok ? "done" : "failed", res->events_in, res->events_out, res->ms);
    if(res->skew) plat_log("clock: %s", res->why);
    if(res->refused) plat_log("sync %s with %s: refused: %s", role, sid, res->why);
    else if(!ok && res->why[0] != '\0') plat_log("sync %s with %s: %s", role, sid, res->why);
    if(contact_log != NULL) {
        (void)fprintf(contact_log, "%llu %llu %s %s %d %zu %zu %u\n",
            (unsigned long long)now, (unsigned long long)plat_mono_ms(), role, peer,
            ok ? 1 : 0, res->events_in, res->events_out, res->ms);
        (void)fflush(contact_log);
    }
}

typedef enum { JOB_RESPOND, JOB_INITIATE, JOB_PAIR_REQUEST } job_kind;

typedef struct job {
    job_kind kind;
    int fd;
    char peer[HC_ID_TEXT];
    uint16_t port;
    hc_announce_addr addr[HC_PEER_ADDR];
    size_t n_addr;
    uint32_t pair_addr;
    char pair_code[HC_PAIR_CODE_DIGITS + 1u];
    struct job *next;
} job;

static job *job_head, *job_tail;
static size_t job_count;
static pthread_mutex_t job_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_cv = PTHREAD_COND_INITIALIZER;

static bool job_enqueue(job *j)
{
    pthread_mutex_lock(&job_mu);
    if(job_count >= SESSION_QUEUE_MAX) {
        pthread_mutex_unlock(&job_mu);
        return false;
    }
    j->next = NULL;
    if(job_tail != NULL) job_tail->next = j;
    else job_head = j;
    job_tail = j;
    job_count++;
    pthread_cond_signal(&job_cv);
    pthread_mutex_unlock(&job_mu);
    return true;
}

static job *job_take(void)
{
    pthread_mutex_lock(&job_mu);
    while(job_head == NULL) {
        pthread_cond_wait(&job_cv, &job_mu);
    }
    job *j = job_head;
    job_head = j->next;
    if(job_head == NULL) job_tail = NULL;
    job_count--;
    pthread_mutex_unlock(&job_mu);
    return j;
}

static void safety_ready(void *ctx, const char *safety)
{
    (void)ctx;
    pthread_mutex_lock(&st_mu);
    (void)snprintf(pair_safety, sizeof(pair_safety), "%s", safety);
    pthread_mutex_unlock(&st_mu);
}

static void session_begin_answer(void)
{
    atomic_store_explicit(&pair_answer,
        atomic_load_explicit(&pair_auto, memory_order_acquire) ? 1 : 0,
        memory_order_release);
}

static void handle_respond(job *j)
{
    hc_session_auth a;
    hc_sync_result res;
    memset(&a, 0, sizeof(a));
    memset(&res, 0, sizeof(res));
    pthread_mutex_lock(&st_mu);
    const bool offer = offering && plat_unix_ms() < offer_until;
    if(!offer) {
        offering = false;
        offer_until = 0;
        offer_code[0] = '\0';
    }
    (void)snprintf(a.offer_code, sizeof(a.offer_code), "%s", offer ? offer_code : "");
    pair_safety[0] = '\0';
    pthread_mutex_unlock(&st_mu);
    session_begin_answer();
    a.id = &identity;
    a.answer = &pair_answer;
    a.household = &key;
    a.on_safety = safety_ready;
    a.ctx = NULL;
    uint64_t t0 = plat_mono_ms();
    plat_wake_lock(SESSION_LEASE_MS);
    bool ok = session_responder(store, j->fd, &a, &res);
    res.ms = (uint32_t)(plat_mono_ms() - t0);
    plat_wake_release();
    res.ok = ok;
    session_end("listener", res.peer[0] ? res.peer : "peer", ok, &res);
    store_cache_refresh();
    if(ok && res.paired) { /* the offer is used up only by a complete pairing */
        pthread_mutex_lock(&st_mu);
        offering = false;
        offer_until = 0;
        offer_code[0] = '\0';
        pthread_mutex_unlock(&st_mu);
    }
}

static void handle_initiate(job *j)
{
    hc_session_auth a;
    hc_sync_result res;
    memset(&a, 0, sizeof(a));
    memset(&res, 0, sizeof(res));
    session_begin_answer();
    pthread_mutex_lock(&st_mu);
    pair_safety[0] = '\0';
    pthread_mutex_unlock(&st_mu);
    a.id = &identity;
    a.answer = &pair_answer;
    a.household = &key;
    a.on_safety = safety_ready;
    a.ctx = NULL;
    uint64_t t0 = plat_mono_ms();
    plat_wake_lock(SESSION_LEASE_MS);
    bool ok = session_initiator(store, j->port, j->addr, j->n_addr, &a, &res);
    res.ms = (uint32_t)(plat_mono_ms() - t0);
    plat_wake_release();
    res.ok = ok;
    session_end("caller", res.peer[0] ? res.peer : j->peer, ok, &res);
    store_cache_refresh();
}

static void handle_pair_request(job *j)
{
    hc_session_auth a;
    hc_sync_result res;
    hc_announce_addr one;
    hc_seal_key received;
    char code[HC_PAIR_CODE_DIGITS + 1u];
    uint32_t addr;
    memset(&a, 0, sizeof(a));
    memset(&res, 0, sizeof(res));
    memset(&one, 0, sizeof(one));
    memset(&received, 0, sizeof(received));
    pthread_mutex_lock(&st_mu);
    addr = j->pair_addr;
    (void)snprintf(code, sizeof(code), "%s", j->pair_code);
    pair_safety[0] = '\0';
    pthread_mutex_unlock(&st_mu);
    one.family = 4u;
    one.bytes[0] = (uint8_t)(addr >> 24);
    one.bytes[1] = (uint8_t)(addr >> 16);
    one.bytes[2] = (uint8_t)(addr >> 8);
    one.bytes[3] = (uint8_t)addr;
    session_begin_answer();
    a.id = &identity;
    a.answer = &pair_answer;
    a.household = &received;
    a.on_safety = safety_ready;
    a.ctx = NULL;
    (void)snprintf(a.request_code, sizeof(a.request_code), "%s", code);
    uint64_t t0 = plat_mono_ms();
    plat_wake_lock(SESSION_LEASE_MS);
    bool ok = session_initiator(store, HC_NET_TCP_PORT, &one, 1u, &a, &res);
    res.ms = (uint32_t)(plat_mono_ms() - t0);
    plat_wake_release();
    res.ok = ok;
    session_end("pairing", res.peer[0] ? res.peer : "the offering device", ok, &res);
    store_cache_refresh();
    if(!ok || !res.paired) return;
    char fp[17], path[600], sid[16];
    hc_seal_key_fingerprint(&received, fp);
    pthread_mutex_lock(&key_mu);
    key = received;
    pthread_mutex_unlock(&key_mu);
    pthread_mutex_lock(&st_mu);
    (void)snprintf(key_fp, sizeof(key_fp), "%s", fp);
    pthread_mutex_unlock(&st_mu);
    (void)snprintf(path, sizeof(path), "%s/net.key", state_dir);
    short_id(sid, sizeof(sid), res.peer);
    if(file_write(path, received.bytes, HC_SEAL_KEY_BYTES)) {
        plat_log("pair: paired with %s: the household key is the one handed over, key %s",
            sid, fp);
    }
    else {
        plat_log("pair: paired with %s, but the household key cannot be kept in %s", sid, path);
    }
    sodium_memzero(&received, sizeof(received));
}

static void *session_worker_thread(void *arg)
{
    (void)arg;
    for(;;) {
        job *j = job_take();
        switch(j->kind) {
            case JOB_RESPOND: handle_respond(j); break;
            case JOB_INITIATE: handle_initiate(j); break;
            case JOB_PAIR_REQUEST: handle_pair_request(j); break;
        }
        free(j);
    }
    return NULL;
}

static void queue_respond_fd(int fd)
{
    job *j = calloc(1, sizeof(*j));
    if(j == NULL) {
        (void)close(fd);
        return;
    }
    j->kind = JOB_RESPOND;
    j->fd = fd;
    if(!job_enqueue(j)) {
        plat_log("net: session queue full; connection dropped");
        (void)close(fd);
        free(j);
    }
}

static void queue_initiator(const char *peer, uint16_t port,
    const hc_announce_addr *addr, size_t n)
{
    job *j = calloc(1, sizeof(*j));
    if(j == NULL) return;
    j->kind = JOB_INITIATE;
    j->port = port;
    (void)snprintf(j->peer, sizeof(j->peer), "%s", peer);
    for(size_t i = 0; i < n && j->n_addr < HC_PEER_ADDR; i++) {
        j->addr[j->n_addr++] = addr[i];
    }
    if(j->n_addr == 0 || !job_enqueue(j)) {
        plat_log("net: session queue full; caller dropped");
        free(j);
    }
}

static void queue_pair_request(void)
{
    job *j = calloc(1, sizeof(*j));
    if(j == NULL) return;
    j->kind = JOB_PAIR_REQUEST;
    pthread_mutex_lock(&st_mu);
    j->pair_addr = pair_addr;
    (void)snprintf(j->pair_code, sizeof(j->pair_code), "%s", pair_code);
    pthread_mutex_unlock(&st_mu);
    if(!job_enqueue(j)) {
        plat_log("pair: session queue full; request dropped");
        free(j);
    }
}

static void accept_one(void)
{
    int fd = accept(tcp_listen, NULL, NULL);
    if(fd < 0) return;
    queue_respond_fd(fd);
}

static void on_datagram(const uint8_t *buf, size_t n, const struct sockaddr_in *src, uint32_t dst)
{
    hc_announce a;
    hc_seal_key k;
    key_snapshot(&k);
    if(!hc_announce_open(&k, buf, n, plat_unix_ms(), &a)) {
        bump(&st.datagrams_bad, 1); /* not ours, not this household's, or replayed */
        return;
    }
    char sdev[HC_ANNOUNCE_DEV_TEXT], ip[INET_ADDRSTRLEN], sid[16];
    hc_announce_dev_text(&a, sdev);
    if(strcmp(sdev, dev_id) == 0) return; /* our own, looped back */
    (void)inet_ntop(AF_INET, &src->sin_addr, ip, sizeof(ip));
    short_id(sid, sizeof(sid), sdev);
    uint32_t from = ntohl(src->sin_addr.s_addr);
    (void)peers_touch(sdev, a.tcp_port, a.addr, a.n_addr, ip);
    plat_wake_lock(WAKE_LEASE_MS); /* woken by the datagram: stay up for what follows */
    if(a.kind == HC_ANNOUNCE_KIND_ANSWER) {
        bump(&st.answers_rcvd, 1);
        await_until = 0;
        search_on = false; /* a peer answered: the search stops */
        plat_log("net: answer from %s at %s", sid, ip);
        const hc_peer *p = peers_find(sdev);
        if(p != NULL) queue_initiator(sdev, p->tcp_port, p->addr, p->n_addr);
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
    st.events = cached_events;
    st.own_events = cached_own;
    st.future_events = cached_future;
    uint64_t seq_to_save = cached_own_seq;
    size_t n = 0;
    const hc_peer *peers = peers_all(&n);
    st.peers = n;
    st.n_peer_list = n < HC_NET_PEERS_MAX ? n : HC_NET_PEERS_MAX;
    const uint64_t wall = plat_unix_ms();
    bool missing = false;
    for(size_t i = 0; i < n; i++) {
        char sid[17];
        short_id(sid, sizeof(sid), peers[i].dev);
        if(peers[i].last_ms == 0 || (wall > peers[i].last_ms
            && wall - peers[i].last_ms > 24ull * 3600ull * 1000ull)) {
            missing = true;
        }
        if(i < HC_NET_PEERS_MAX) {
            (void)snprintf(st.peer_short[i], sizeof(st.peer_short[i]), "%s",
                sid);
            st.peer_last_ms[i] = peers[i].last_ms;
        }
    }
    st.peer_missing = missing;
    pthread_mutex_unlock(&st_mu);
    /* the device's sequence as high as it has ever been, kept on disk: the
     * net thread's alone, as the store is */
    if(store != NULL && seq_to_save > floor_kept) {
        if(floor_save(state_dir, seq_to_save)) {
            floor_kept = seq_to_save;
        }
    }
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
void net_quiet(void) { atomic_store_explicit(&quiet, true, memory_order_release); }
void net_knock(void) { (void)post('k', 0); }
void net_search_slow(void) { (void)post('s', 0); }
void net_search_aggressive(void) { (void)post('g', 0); }
void net_add_events(uint32_t count)
{
    pthread_mutex_lock(&pre_mu);
    bool ready = wake_pipe[1] >= 0;
    if(!ready) {
        pending_add += count; /* the thread is not there yet: it takes them at start */
    }
    pthread_mutex_unlock(&pre_mu);
    if(ready) (void)post('e', count);
}

void net_wipe(void)
{
    pthread_mutex_lock(&pre_mu);
    wipe_wanted = true;
    pthread_mutex_unlock(&pre_mu);
}

static void bundle_ask(uint32_t which, const char *file, const char *passphrase,
    bool share)
{
    if(file == NULL || passphrase == NULL || file[0] == '\0') return;
    if(strlen(file) + 1u > HC_BUNDLE_NAME_MAX || strlen(passphrase) + 1u > HC_LAB_PASS_MAX) return;
    pthread_mutex_lock(&pre_mu);
    (void)snprintf(bundle_name[which], HC_BUNDLE_NAME_MAX, "%s", file);
    (void)snprintf(bundle_pass[which], HC_LAB_PASS_MAX, "%s", passphrase);
    bundle_share[which] = share && which == 0;
    bool ready = wake_pipe[1] >= 0;
    if(!ready) bundle_wanted[which] = true;
    pthread_mutex_unlock(&pre_mu);
    if(ready) (void)post('B', which);
}

void net_bundle_export(const char *file, const char *passphrase)
{
    bundle_ask(0, file, passphrase, false);
}

void net_bundle_export_share(const char *file, const char *passphrase)
{
    bundle_ask(0, file, passphrase, true);
}

void net_bundle_import(const char *file, const char *passphrase)
{
    bundle_ask(1, file, passphrase, false);
}

bool net_backup_schedule_set(bool on, const char *passphrase)
{
    return plat_backup_schedule_set(on ? passphrase : NULL, on);
}

bool net_backup_schedule_enabled(void)
{
    return plat_backup_schedule_enabled();
}

void net_skip(const char *ip)
{
    struct in_addr a;
    if(inet_pton(AF_INET, ip, &a) != 1) return;
    pthread_mutex_lock(&pre_mu);
    bool ready = wake_pipe[1] >= 0;
    if(!ready && pending_skip_n < SKIP_MAX) {
        pending_skip[pending_skip_n++] = ntohl(a.s_addr);
    }
    pthread_mutex_unlock(&pre_mu);
    if(ready) (void)post('x', ntohl(a.s_addr));
}

/* ---------------- pairing (12 §7.6) ---------------- */

bool net_pair_offer(char code[HC_PAIR_CODE_DIGITS + 1u])
{
    if(!hc_pair_code(code)) return false;
    pthread_mutex_lock(&st_mu);
    (void)snprintf(offer_code, sizeof(offer_code), "%s", code);
    pair_safety[0] = '\0';
    offering = true;
    offer_until = plat_unix_ms() + PAIR_OFFER_MS;
    pthread_mutex_unlock(&st_mu);
    atomic_store_explicit(&pair_answer, 0, memory_order_release);
    plat_log("pair: an offer is open for five minutes: the code is %s", code);
    return true;
}

void net_pair_cancel(void)
{
    pthread_mutex_lock(&st_mu);
    offering = false;
    offer_until = 0;
    offer_code[0] = '\0';
    pair_safety[0] = '\0';
    pthread_mutex_unlock(&st_mu);
    atomic_store_explicit(&pair_answer, 2, memory_order_release);
}

bool net_pair_safety(char out[HC_SAFETY_TEXT + 1u])
{
    bool shown;

    pthread_mutex_lock(&st_mu);
    shown = (pair_safety[0] != '\0');
    if(shown) memcpy(out, pair_safety, HC_SAFETY_TEXT + 1u);
    pthread_mutex_unlock(&st_mu);
    return shown;
}

void net_pair_answer(bool match)
{
    atomic_store_explicit(&pair_answer, match ? 1 : 2, memory_order_release);
}

void net_pair_auto(void)
{
    atomic_store_explicit(&pair_auto, true, memory_order_release);
}

/* ---------------- clock recovery ---------------- */

void net_open_time_settings(void)
{
    plat_open_time_settings();
}

static void do_clock_repair(void)
{
    if(store == NULL) return;
    size_t repaired = 0;
    char why[256] = "";
    uint64_t now = plat_unix_ms();
    session_store_lock();
    bool ok = hc_store_repair_future(store, now, &repaired);
    if(!ok) (void)snprintf(why, sizeof(why), "%s", hc_store_error(store));
    session_store_unlock();
    store_cache_refresh();
    if(ok) plat_log("clock: repaired %zu future-stamped event(s)", repaired);
    else plat_log("clock: the future events were not repaired: %s", why);
}

void net_clock_repair(void)
{
    (void)post('R', 0);
}

void net_pair_request(uint32_t addr, const char *code)
{
    pthread_mutex_lock(&st_mu);
    pair_addr = addr;
    (void)snprintf(pair_code, sizeof(pair_code), "%.6s", code);
    if(wake_pipe[1] >= 0) {
        pthread_mutex_unlock(&st_mu);
        (void)post('P', 0);
    }
    else {
        pair_wanted = true;
        pthread_mutex_unlock(&st_mu);
    }
}

/* ---------------- the interface's read side ---------------- */

bool net_view_kinds(const hc_view_query *q, hc_arena *a,
    const hc_view_kind **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_kinds(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_locations(const hc_view_query *q, hc_arena *a,
    const hc_view_location **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_locations(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_stock(const hc_view_query *q, const char *kind_id, hc_arena *a,
    const hc_view_stock_row **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_stock(store, q, kind_id, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_find_account(const hc_view_query *q, const char *text,
    char *id, size_t cap, long long *exponent)
{
    hc_arena a;
    hc_view_account acc;
    bool ok = false;

    if(store == NULL) return false;
    (void)hc_arena_init(&a, 4096u, 64u * 1024u);
    session_store_lock();
    ok = hc_view_find_account(store, q, &a, text, &acc);
    session_store_unlock();
    if(ok && strlen(acc.id) + 1u <= cap) {
        memcpy(id, acc.id, strlen(acc.id) + 1u);
        if(exponent != NULL) *exponent = acc.exponent;
    }
    else {
        ok = false;
    }
    hc_arena_free(&a);
    return ok;
}

bool net_view_inbox(char *id, size_t cap)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_inbox(store, id, cap);
    session_store_unlock();
    return ok;
}

bool net_view_find_lot(const char *kind_id, const char *text,
    char *id, size_t cap)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_find_lot(store, kind_id, text, id, cap);
    session_store_unlock();
    return ok;
}

bool net_view_find_unit(const char *kind_id, const char *text,
    char *id, size_t cap)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_find_unit(store, kind_id, text, id, cap);
    session_store_unlock();
    return ok;
}

bool net_view_transactions(const hc_view_query *q, hc_arena *a,
    const hc_view_transaction **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_transactions(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_accounts(const hc_view_query *q, hc_arena *a,
    const hc_view_account **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_accounts(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_currencies(const hc_view_query *q, hc_arena *a,
    const hc_view_currency **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_currencies(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_wishes(const hc_view_query *q, hc_arena *a,
    const hc_view_wish **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_wishes(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_orders(const hc_view_query *q, hc_arena *a,
    const hc_view_order **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_orders(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_order_lines(const hc_view_query *q, const char *order_id,
    hc_arena *a, const hc_view_order_line **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_order_lines(store, q, order_id, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_conflicts(const hc_view_query *q, hc_arena *a,
    const hc_view_conflict **rows, size_t *n, size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_conflicts(store, q, a, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_view_find_kind(const hc_view_query *q, const char *text,
    char *id, size_t cap)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_find_kind(store, q, text, id, cap);
    session_store_unlock();
    return ok;
}

bool net_view_find_kind_unit(const hc_view_query *q, const char *text,
    char *id, size_t cap, char *unit, size_t unit_cap)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_find_kind_unit(store, q, text, id, cap, unit, unit_cap);
    session_store_unlock();
    return ok;
}

bool net_view_find_location(const char *text, char *id, size_t cap)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_find_location(store, text, id, cap);
    session_store_unlock();
    return ok;
}

bool net_record_count(const char *kind, const char *lot, const char *loc,
    long long qty, const char *counted_on, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_count(store, plat_unix_ms(), kind, lot, loc, qty,
        counted_on, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_stock_in(const char *kind, const char *lot, const char *loc,
    long long qty, const char *reason, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_stock_in(store, plat_unix_ms(), kind, lot, loc, qty,
        reason, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_stock_out(const char *kind, const char *lot, const char *loc,
    long long qty, const char *reason, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_stock_out(store, plat_unix_ms(), kind, lot, loc, qty,
        reason, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_move(const char *kind, const char *lot, const char *from,
    const char *to, long long qty, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_move(store, plat_unix_ms(), kind, lot, from, to, qty,
        err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_purchase(const char *kind, long long qty,
    long long unit_price_minor, const char *paying_account,
    const char *expense_account, const char *inbox, const char *on,
    char *err, size_t errsz)
{
    hc_action_purchase_t p;
    bool ok;

    if(store == NULL) return false;
    memset(&p, 0, sizeof(p));
    p.kind = kind;
    p.qty = qty;
    p.unit_price_minor = unit_price_minor;
    p.paying_account = paying_account;
    p.expense_account = expense_account;
    p.inbox = inbox;
    p.on = on;
    session_store_lock();
    ok = hc_action_purchase(store, plat_unix_ms(), &p, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_lot_open(const char *lot, const char *on,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_lot_open(store, plat_unix_ms(), lot, on, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_unit_move(const char *unit, const char *to,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_unit_move(store, plat_unix_ms(), unit, to, NULL, NULL,
        err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_wish_add(const char *kind, long long qty,
    const char *needed_by, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_wish_add(store, plat_unix_ms(), kind, qty, needed_by,
        err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_wish_status(const char *id, const char *status,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_wish_status(store, plat_unix_ms(), id, status, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_transform(const char *in_kind, const char *in_lot,
    const char *in_loc, long long in_qty, const char *out_kind,
    const char *out_loc, long long out_qty, char *err, size_t errsz)
{
    hc_action_transform_in_t in;
    hc_action_transform_out_t out;
    bool ok;

    if(store == NULL) return false;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    in.kind = in_kind;
    in.lot = in_lot;
    in.loc = in_loc;
    in.qty = in_qty;
    out.kind = out_kind;
    out.loc = out_loc;
    out.qty = out_qty;
    session_store_lock();
    ok = hc_action_transform(store, plat_unix_ms(), &in, 1u, &out, 1u,
        err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_conflict_resolve(const char *conflict, const char *choice,
    const char *note, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_conflict_resolve(store, plat_unix_ms(), conflict, choice,
        note, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_basket(const char *paying_account, const char *expense_account,
    const char *inbox, const char *on, const char *const *kinds,
    const long long *qtys, const long long *prices, size_t n_lines,
    char *err, size_t errsz)
{
    hc_action_basket_line_t lines[HC_ACTION_BASKET_MAX];
    hc_action_basket_t b;
    bool ok;

    if(store == NULL) return false;
    if(n_lines == 0 || n_lines > HC_ACTION_BASKET_MAX) return false;
    memset(lines, 0, sizeof(lines));
    memset(&b, 0, sizeof(b));
    for(size_t i = 0; i < n_lines; i++) {
        lines[i].kind = kinds[i];
        lines[i].qty = qtys[i];
        lines[i].unit_price_minor = prices[i];
    }
    b.paying_account = paying_account;
    b.expense_account = expense_account;
    b.inbox = inbox;
    b.on = on;
    b.lines = lines;
    b.n_lines = n_lines;
    session_store_lock();
    ok = hc_action_basket(store, plat_unix_ms(), &b, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_order_create(const char *on, const char *currency,
    const char *kind, long long qty, long long unit_price_minor,
    const char *expense_account, char *order_id, size_t cap,
    char *err, size_t errsz)
{
    hc_action_order_create_t o;
    hc_action_order_line_in_t line;
    bool ok;

    if(store == NULL) return false;
    memset(&line, 0, sizeof(line));
    memset(&o, 0, sizeof(o));
    line.kind = kind;
    line.qty = qty;
    line.unit_price_minor = unit_price_minor;
    line.expense_account = expense_account;
    o.on = on;
    o.currency = currency;
    o.lines = &line;
    o.n_lines = 1u;
    session_store_lock();
    ok = hc_action_order_create(store, plat_unix_ms(), &o, order_id, cap,
        err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_order_pay(const char *order_id, const char *paying_account,
    long long amount_minor, const char *on, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_order_pay(store, plat_unix_ms(), order_id, paying_account,
        amount_minor, on, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_order_deliver(const char *order_id, const char *on,
    const char *inbox, long long qty, const char *order_line_id,
    const char *batch_code, const char *expires_on, const char *serial,
    char *err, size_t errsz)
{
    hc_action_deliver_t d;
    bool ok;

    if(store == NULL) return false;
    memset(&d, 0, sizeof(d));
    d.order_line_id = order_line_id;
    d.qty = qty;
    d.on = on;
    d.inbox = inbox;
    d.batch_code = batch_code;
    d.expires_on = expires_on;
    d.serial = serial;
    session_store_lock();
    ok = hc_action_order_deliver(store, plat_unix_ms(), order_id, &d, err,
        errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_order_cancel(const char *order_id, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_order_cancel(store, plat_unix_ms(), order_id, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_view_money_overview(const hc_view_query *q, const char *today,
    hc_arena *a, hc_view_money_summary *out)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_money_overview(store, q, today, NULL, a, out);
    session_store_unlock();
    return ok;
}

bool net_record_fx_rate(const char *on, const char *base, const char *quote,
    long long rate_micro, const char *source, const char *note,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_fx_rate_set(store, plat_unix_ms(), on, base, quote,
        rate_micro, source, note, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_transfer(const char *on, const char *from_account,
    const char *to_account, long long amount_minor, long long rate_micro,
    const char *note, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_transfer(store, plat_unix_ms(), on, from_account,
        to_account, amount_minor, rate_micro, note, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_whatif_preview(long long amount_minor, const char *currency,
    int every, const char *on, hc_whatif_result *out, char *err, size_t errsz)
{
    hc_whatif_input in;
    bool ok;

    if(store == NULL) return false;
    memset(&in, 0, sizeof(in));
    in.amount_minor = amount_minor;
    in.currency = currency;
    in.every = (hc_whatif_every)every;
    in.weekdays = 0;
    in.on = on;
    in.preferred_rate_micro = 0;
    session_store_lock();
    ok = hc_whatif_preview(store, &in, out, err, errsz);
    session_store_unlock();
    return ok;
}

bool net_record_kind_add(const char *base_unit, const char *tracking,
    const char *name, const char *lang, char *id_out, size_t id_cap,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_kind_add(store, plat_unix_ms(), base_unit, tracking, name,
        lang, id_out, id_cap, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_location_add(const char *parent, const char *code,
    const char *type, const char *environment, bool is_inbox,
    const char *name, const char *lang, char *id_out, size_t id_cap,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_location_add(store, plat_unix_ms(), parent, code, type,
        environment, is_inbox, name, lang, id_out, id_cap, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_location_move(const char *location, const char *to,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_location_move(store, plat_unix_ms(), location, to, err,
        errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_currency_add(const char *code, long long exponent,
    bool preferred, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_currency_add(store, plat_unix_ms(), code, exponent,
        preferred, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_measure_unit_add(const char *code, const char *dimension,
    long long factor, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_measure_unit_add(store, plat_unix_ms(), code, dimension,
        factor, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_record_account_add(const char *name, const char *type,
    const char *currency, const char *lang, char *id_out, size_t id_cap,
    char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_account_add(store, plat_unix_ms(), name, type, currency,
        lang, id_out, id_cap, err, errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

bool net_render_label(const char *location_text, bool include_name,
    char *path_out, size_t path_cap, char *err, size_t errsz)
{
    char loc_id[64], code[32] = "label", path[600];
    hc_buf svg;
    bool ok = false;

    if(store == NULL || location_text == NULL || location_text[0] == '\0') {
        if(err != NULL) (void)snprintf(err, errsz, "no location given");
        return false;
    }
    memset(&svg, 0, sizeof(svg));
    if(!hc_buf_init(&svg, 4096u)) {
        if(err != NULL) (void)snprintf(err, errsz, "out of memory");
        return false;
    }
    session_store_lock();
    if(!hc_view_find_location(store, location_text, loc_id, sizeof(loc_id))) {
        if(err != NULL) (void)snprintf(err, errsz, "the location is not found");
        session_store_unlock();
        hc_buf_free(&svg);
        return false;
    }
    {
        hc_arena a;
        hc_view_query q;
        const hc_view_location *rows = NULL;
        size_t n = 0, total = 0;
        memset(&a, 0, sizeof(a));
        memset(&q, 0, sizeof(q));
        q.limit = 256u;
        if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)
            && hc_view_locations(store, &q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(strcmp(rows[i].id, loc_id) == 0) {
                    (void)snprintf(code, sizeof(code), "%s", rows[i].code);
                    break;
                }
            }
        }
        hc_arena_free(&a);
    }
    ok = hc_label_location_svg(store, loc_id, NULL, include_name, &svg, err,
        errsz);
    session_store_unlock();
    if(ok) {
        (void)snprintf(path, sizeof(path), "%s/label-%s.svg", plat_state_dir(),
            code);
        FILE *f = fopen(path, "wb");
        if(f == NULL || fwrite(svg.data, 1u, svg.len, f) != svg.len) {
            if(f != NULL) (void)fclose(f);
            if(err != NULL) (void)snprintf(err, errsz, "cannot write the label");
            ok = false;
        }
        else {
            (void)fclose(f);
            if(path_out != NULL && path_cap > 0u) {
                (void)snprintf(path_out, path_cap, "%s", path);
            }
            plat_log("label: %s", path);
        }
    }
    hc_buf_free(&svg);
    return ok;
}

bool net_view_suggest_kinds(const hc_view_query *q, hc_arena *a,
    const char *text, const hc_view_kind_suggestion **rows, size_t *n,
    size_t *total)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_view_suggest_kinds(store, q, a, text, rows, n, total);
    session_store_unlock();
    return ok;
}

bool net_record_kind_merge(const char *survivor, const char *const *merged,
    size_t n, char *err, size_t errsz)
{
    bool ok;

    if(store == NULL) return false;
    session_store_lock();
    ok = hc_action_kind_merge(store, plat_unix_ms(), survivor, merged, n, err,
        errsz);
    session_store_unlock();
    if(ok) store_cache_refresh();
    return ok;
}

/* Snapshot pruning (D52): called with the store lock held, after a change
 * and at start. The threshold is 1 GB or a tenth of the free space,
 * whichever is smaller; the snapshot file stays in the state directory. */
static void maybe_snapshot_locked(void)
{
    uint64_t bytes = 0, freeb = plat_free_bytes();
    uint64_t threshold = 1024ull * 1024ull * 1024ull;

    if(store == NULL) return;
    if(freeb > 0 && freeb / 10u < threshold) threshold = freeb / 10u;
    if(threshold < 8ull * 1024ull * 1024ull) threshold = 8ull * 1024ull * 1024ull;
    if(!hc_store_db_bytes(store, &bytes) || bytes <= threshold) return;
    char path[600], err[256];
    (void)snprintf(path, sizeof(path), "%s/snapshot.hcs", state_dir);
    if(hc_store_snapshot_prune(store, path, err, sizeof(err))) {
        plat_log("snapshot: pruned the log to %s (%llu bytes before)", path,
            (unsigned long long)bytes);
    }
    else {
        plat_log("snapshot: pruning failed: %s", err);
    }
}

void net_snapshot_prune(void)
{
    if(store == NULL) return;
    session_store_lock();
    maybe_snapshot_locked();
    session_store_unlock();
    store_cache_refresh();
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
            announce_broadcast_once();
            search_start(SEARCH_FAST_MS, SEARCH_FAST_LIMIT);
            break;
        case 'x':
            if(n_skip < SKIP_MAX) skip[n_skip++] = arg;
            break;
        case 'e':
            if(add_notes(arg)) {
                pthread_mutex_lock(&st_mu);
                uint64_t seq = cached_own_seq;
                pthread_mutex_unlock(&st_mu);
                plat_log("store: a group of %u note(s) written, up to sequence %llu",
                    arg, (unsigned long long)seq);
            }
            else plat_log("store: the group was not written");
            break;
        case 'P':
            queue_pair_request();
            break;
        case 'R':
            do_clock_repair();
            break;
        case 'B':
            if(arg < 2u) {
                pthread_mutex_lock(&pre_mu);
                bundle_wanted[arg] = false;
                pthread_mutex_unlock(&pre_mu);
                do_bundle(arg);
            }
            break;
        case 'f':
            foreground = true;
            plat_multicast_lock(true);
            announce_gap = ANNOUNCE_MIN_MS;
            announce_at = atomic_load_explicit(&quiet, memory_order_acquire) ? 0 : plat_mono_ms();
            if(store != NULL) store_cache_refresh();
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
    pthread_mutex_lock(&pre_mu);
    uint32_t add = pending_add;
    pending_add = 0;
    pthread_mutex_unlock(&pre_mu);
    if(add != 0) command('e', add);
    pthread_mutex_lock(&st_mu);
    bool want_pair = pair_wanted; /* a pairing asked for before this thread existed */
    pair_wanted = false;
    pthread_mutex_unlock(&st_mu);
    if(want_pair) queue_pair_request();
    pthread_mutex_lock(&pre_mu);
    size_t pre_skip = pending_skip_n;
    pending_skip_n = 0;
    uint32_t skips[SKIP_MAX];
    for(size_t i = 0; i < pre_skip; i++) skips[i] = pending_skip[i];
    pthread_mutex_unlock(&pre_mu);
    for(size_t i = 0; i < pre_skip; i++) command('x', skips[i]);
    for(uint32_t which = 0; which < 2u; which++) { /* asked for before this thread existed */
        pthread_mutex_lock(&pre_mu);
        bool want_bundle = bundle_wanted[which];
        pthread_mutex_unlock(&pre_mu);
        if(want_bundle) command('B', which);
    }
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
        maybe_auto_search(now);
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
    (void)chmod(dir, 0700);
    (void)snprintf(state_dir, sizeof(state_dir), "%s", dir);
    pthread_mutex_lock(&start_mu);
    if(started) {
        if(wipe_wanted) plat_log("net: the store is open already; not wiped");
        bool r = !start_failed;
        pthread_mutex_unlock(&start_mu);
        return r;
    }
    started = true;
    bool ok = hc_seal_init() && key_load(dir, passphrase) && device_load(dir)
        && store_open(dir) && sockets_open();
    if(ok) {
        char path[600];
        (void)snprintf(path, sizeof(path), "%s/contacts.log", dir);
        contact_log = fopen(path, "a");
        ok = pthread_create(&worker_thread, NULL, session_worker_thread, NULL) == 0;
        if(ok) ok = pthread_create(&thread, NULL, net_thread, NULL) == 0;
    }
    start_failed = !ok;
    if(!ok) plat_log("net: cannot start");
    pthread_mutex_unlock(&start_mu);
    return ok;
}
