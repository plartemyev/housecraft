/* store.c — see store.h. */

#include "store.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_events.h"
#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_valid.h"
#include "platform.h"

typedef struct {
    char *json; /* the envelope, NUL-terminated */
    size_t len;
    char dev[HC_ID_TEXT];
    char grp[HC_ID_TEXT]; /* empty when the event has no group */
    uint64_t seq;
    uint64_t hlc; /* the stamp as a number: the first sort key */
} entry_t;

static entry_t *entries; /* in (hlc, dev, seq) order */
static size_t *by_id; /* indices into entries, in (dev, seq) order */
static size_t n_entries;
static size_t cap_entries;
static char own_dev[HC_ID_TEXT];
static uint64_t own_seq;
static hc_hlc clock_state;
static hc_peer peers[HC_STORE_PEERS_MAX];
static size_t n_peers;
static char dir_path[480];
static FILE *log_file;

static unsigned nibble(char c)
{
    if(c >= '0' && c <= '9') {
        return (unsigned)(c - '0');
    }
    return (unsigned)(c - 'a') + 10u;
}

static uint64_t hlc_num(const char *stamp)
{
    uint64_t v = 0;
    for(size_t i = 0; i < 16u; i++) {
        v = (v << 4) | nibble(stamp[i]);
    }
    return v;
}

/* (hlc, dev, seq): the total order every replica folds in (02 §11). */
static int order_cmp(const entry_t *a, const entry_t *b)
{
    if(a->hlc != b->hlc) {
        return (a->hlc < b->hlc) ? -1 : 1;
    }
    int dev = strcmp(a->dev, b->dev);
    if(dev != 0) {
        return dev;
    }
    return (a->seq < b->seq) ? -1 : (a->seq > b->seq) ? 1 : 0;
}

static int id_cmp(const entry_t *a, const char *dev, uint64_t seq)
{
    int d = strcmp(a->dev, dev);
    if(d != 0) {
        return d;
    }
    return (a->seq < seq) ? -1 : (a->seq > seq) ? 1 : 0;
}

/* The first index whose entry does not come before e. */
static size_t order_pos(const entry_t *e)
{
    size_t lo = 0, hi = n_entries;
    while(lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if(order_cmp(&entries[mid], e) < 0) {
            lo = mid + 1u;
        }
        else {
            hi = mid;
        }
    }
    return lo;
}

/* The first index in by_id whose entry does not come before (dev, seq);
 * *found says whether it is exactly that event. */
static size_t id_pos(const char *dev, uint64_t seq, bool *found)
{
    size_t lo = 0, hi = n_entries;
    while(lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if(id_cmp(&entries[by_id[mid]], dev, seq) < 0) {
            lo = mid + 1u;
        }
        else {
            hi = mid;
        }
    }
    *found = lo < n_entries && id_cmp(&entries[by_id[lo]], dev, seq) == 0;
    return lo;
}

static bool grow(void)
{
    if(n_entries < cap_entries) {
        return true;
    }
    size_t cap = (cap_entries == 0) ? 1024u : cap_entries * 2u;
    if(cap > HC_STORE_MAX_EVENTS) {
        cap = HC_STORE_MAX_EVENTS;
    }
    entry_t *e = realloc(entries, cap * sizeof(*e));
    if(e == NULL) {
        return false;
    }
    entries = e;
    size_t *idx = realloc(by_id, cap * sizeof(*idx));
    if(idx == NULL) {
        return false;
    }
    by_id = idx;
    cap_entries = cap;
    return true;
}

/* Keep e (taking its json); false when the event is held already, the log
 * is full or memory is out. */
static bool insert(entry_t *e)
{
    bool found = false;
    size_t idpos = id_pos(e->dev, e->seq, &found);
    if(found) {
        free(e->json);
        return false; /* held already: the merge is idempotent on dev:seq */
    }
    if(!grow()) {
        free(e->json);
        return false;
    }
    size_t pos = order_pos(e);
    memmove(entries + pos + 1u, entries + pos, (n_entries - pos) * sizeof(*entries));
    entries[pos] = *e;
    for(size_t i = 0; i < n_entries; i++) {
        if(by_id[i] >= pos) {
            by_id[i]++;
        }
    }
    memmove(by_id + idpos + 1u, by_id + idpos, (n_entries - idpos) * sizeof(*by_id));
    by_id[idpos] = pos;
    n_entries++;
    return true;
}

static bool file_append(const char *json, size_t len)
{
    if(log_file == NULL) {
        return true; /* in memory only */
    }
    if(fwrite(json, 1, len, log_file) != len || fputc('\n', log_file) == EOF) {
        return false;
    }
    return fflush(log_file) == 0;
}

/* One checked envelope into an entry (json is a copy to make); false when
 * the envelope does not pass the check. */
static bool entry_from_json(const char *json, size_t len, entry_t *e,
    char stamp[HC_HLC_TEXT])
{
    hc_arena a;
    hc_event_head head;
    (void)hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
    bool ok = hc_event_check(json, len, &a, &head);
    if(ok) {
        memset(e, 0, sizeof(*e));
        memcpy(e->dev, head.dev, sizeof(e->dev));
        memcpy(e->grp, head.grp, sizeof(e->grp));
        e->seq = head.seq;
        e->len = len;
        e->hlc = hlc_num(head.hlc);
        memcpy(stamp, head.hlc, HC_HLC_TEXT);
    }
    hc_arena_free(&a);
    return ok;
}

/* Check, copy and keep one envelope; false when it is not kept. */
static bool keep(const char *json, size_t len)
{
    entry_t e;
    char stamp[HC_HLC_TEXT];
    if(!entry_from_json(json, len, &e, stamp)) {
        return false;
    }
    hc_hlc_see(&clock_state, stamp); /* our stamps stay after what we hold */
    e.json = malloc(len + 1u);
    if(e.json == NULL) {
        return false;
    }
    memcpy(e.json, json, len);
    e.json[len] = '\0';
    if(!insert(&e)) {
        free(e.json);
        return false;
    }
    return true;
}

static void load_events(void)
{
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/events.jsonl", dir_path);
    FILE *f = fopen(path, "r");
    if(f == NULL) {
        return;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t got;
    size_t dropped = 0;
    while((got = getline(&line, &cap, f)) > 0) {
        size_t len = (size_t)got;
        while(len > 0 && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            len--;
        }
        if(!keep(line, len)) {
            dropped++;
        }
    }
    free(line);
    (void)fclose(f);
    if(dropped > 0) {
        plat_log("store: %zu line(s) of the log are not kept", dropped);
    }
}

static void load_peers(void)
{
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/peers.txt", dir_path);
    FILE *f = fopen(path, "r");
    if(f == NULL) {
        return;
    }
    char line[512];
    while(fgets(line, sizeof(line), f) != NULL && n_peers < HC_STORE_PEERS_MAX) {
        hc_peer *p = &peers[n_peers];
        memset(p, 0, sizeof(*p));
        unsigned long long ms = 0;
        unsigned port = 0;
        int used = 0;
        if(sscanf(line, "%36s %llu %u%n", p->dev, &ms, &port, &used) != 3
            || !hc_valid_uuid7(p->dev)) {
            continue;
        }
        p->last_ms = (uint64_t)ms;
        p->tcp_port = (uint16_t)port;
        const char *rest = line + used;
        while(*rest == ' ' && p->n_addr < HC_STORE_PEER_ADDR) {
            unsigned v[4];
            int n = 0;
            if(sscanf(rest, "%u.%u.%u.%u%n", &v[0], &v[1], &v[2], &v[3], &n) != 4) {
                break;
            }
            hc_announce_addr *a = &p->addr[p->n_addr++];
            a->family = 4u;
            for(size_t i = 0; i < 4u; i++) {
                a->bytes[i] = (uint8_t)v[i];
            }
            rest += n;
        }
        n_peers++;
    }
    (void)fclose(f);
}

bool store_open(const char *dir, const char *dev)
{
    assert(dir != NULL);
    assert(dev != NULL);

    (void)snprintf(dir_path, sizeof(dir_path), "%s", dir);
    (void)snprintf(own_dev, sizeof(own_dev), "%s", dev);
    load_events();
    own_seq = 0;
    for(size_t i = 0; i < n_entries; i++) {
        if(strcmp(entries[i].dev, own_dev) == 0 && entries[i].seq > own_seq) {
            own_seq = entries[i].seq;
        }
    }
    load_peers();
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/events.jsonl", dir);
    log_file = fopen(path, "a");
    if(log_file == NULL) {
        plat_log("store: cannot append to %s; the log stays in memory", path);
    }
    plat_log("store: %zu events, own seq %llu, %zu peers", n_entries,
        (unsigned long long)own_seq, n_peers);
    return true;
}

size_t store_count(void)
{
    return n_entries;
}

size_t store_own_count(void)
{
    size_t n = 0;
    for(size_t i = 0; i < n_entries; i++) {
        if(strcmp(entries[i].dev, own_dev) == 0) {
            n++;
        }
    }
    return n;
}

/* One note of the spike's traffic: note.upsert with a text. */
static bool make_note(const char *grp, const char *text, char stamp[HC_HLC_TEXT],
    entry_t *e)
{
    char id[HC_ID_TEXT];
    (void)hc_id_uuid7(plat_unix_ms(), id);
    hc_ev_note_upsert_t note;
    memset(&note, 0, sizeof(note));
    note.id = id;
    note.text = text;
    note.has_entity = true;
    note.null_entity = true;
    note.has_entity_id = true;
    note.null_entity_id = true;
    hc_buf payload, env;
    (void)hc_buf_init(&payload, 256);
    (void)hc_buf_init(&env, 512);
    hc_hlc_now(&clock_state, plat_unix_ms(), stamp);
    hc_event_head head;
    memset(&head, 0, sizeof(head));
    memcpy(head.dev, own_dev, sizeof(head.dev));
    memcpy(head.grp, grp, sizeof(head.grp));
    memcpy(head.hlc, stamp, sizeof(head.hlc));
    (void)snprintf(head.type, sizeof(head.type), "note.upsert");
    head.version = 1;
    head.seq = own_seq + 1u;
    bool ok = hc_ev_encode_note_upsert(&payload, &note);
    head.payload = payload.data;
    head.payload_len = payload.len;
    ok = ok && hc_event_build(&env, &head);
    if(ok) {
        ok = entry_from_json(env.data, env.len, e, stamp);
        e->json = malloc(env.len + 1u);
        ok = ok && e->json != NULL;
    }
    if(ok) {
        memcpy(e->json, env.data, env.len);
        e->json[env.len] = '\0';
    }
    hc_buf_free(&payload);
    hc_buf_free(&env);
    return ok;
}

bool store_add_group(uint32_t count)
{
    if(count > 1000u) {
        return false;
    }
    char grp[HC_ID_TEXT];
    (void)hc_id_uuid7(plat_unix_ms(), grp);
    for(uint32_t i = 0; i < count; i++) {
        char text[64], stamp[HC_HLC_TEXT];
        (void)snprintf(text, sizeof(text), "spike note %u", i);
        entry_t e;
        if(!make_note(grp, text, stamp, &e)) {
            return false;
        }
        bool ok = insert(&e) && file_append(e.json, e.len);
        if(!ok) {
            return false;
        }
        own_seq++;
    }
    return true;
}

size_t store_apply(const hc_sync_event *ev, size_t n)
{
    size_t kept = 0;
    for(size_t i = 0; i < n; i++) {
        entry_t e;
        char stamp[HC_HLC_TEXT];
        if(!entry_from_json(ev[i].json, ev[i].len, &e, stamp)) {
            plat_log("store: an event of the message does not pass the check; skipped");
            continue;
        }
        if(strcmp(e.dev, own_dev) == 0 && e.seq > own_seq) {
            own_seq = e.seq; /* a sequence of ours seen elsewhere is never reused */
        }
        if(keep(ev[i].json, ev[i].len) && file_append(ev[i].json, ev[i].len)) {
            kept++;
        }
    }
    return kept;
}

void store_vc(hc_vc *vc)
{
    hc_vc_init(vc);
    /* by_id is in (dev, seq) order: each device's events are one run. */
    size_t i = 0;
    while(i < n_entries) {
        const char *dev = entries[by_id[i]].dev;
        uint64_t prefix = 0;
        size_t j = i;
        while(j < n_entries && strcmp(entries[by_id[j]].dev, dev) == 0) {
            if(entries[by_id[j]].seq == prefix + 1u) {
                prefix++; /* contiguous: the prefix may advance */
            }
            j++;
        }
        (void)hc_vc_raise(vc, dev, prefix);
        i = j;
    }
}

static bool wanted(const hc_vc *peer, const entry_t *e)
{
    const hc_vc_pair *have = hc_vc_get(peer, e->dev);
    return have == NULL || have->seq < e->seq;
}

size_t store_page(const hc_vc *peer, size_t max_events, hc_sync_event *out,
    bool *more)
{
    size_t n = 0, bytes = 0, i = 0;
    const char *last_grp = "";
    while(i < n_entries) {
        const entry_t *e = &entries[i];
        if(!wanted(peer, e)) {
            i++;
            continue;
        }
        if(n >= max_events) {
            break;
        }
        /* a page ends between groups, never inside one: consecutive events
         * of one group go together, whatever the budget says */
        bool same_group = e->grp[0] != '\0' && strcmp(e->grp, last_grp) == 0;
        if(bytes >= HC_STORE_PAGE_BYTES && !same_group) {
            break;
        }
        out[n].json = e->json;
        out[n].len = e->len;
        n++;
        bytes += e->len + 1u;
        last_grp = e->grp;
        i++;
    }
    *more = false;
    for(size_t k = i; k < n_entries && !*more; k++) {
        *more = wanted(peer, &entries[k]);
    }
    return n;
}

static void peers_save(void)
{
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/peers.txt", dir_path);
    FILE *f = fopen(path, "w");
    if(f == NULL) {
        plat_log("store: cannot write %s", path);
        return;
    }
    for(size_t i = 0; i < n_peers; i++) {
        const hc_peer *p = &peers[i];
        (void)fprintf(f, "%s %llu %u", p->dev, (unsigned long long)p->last_ms,
            (unsigned)p->tcp_port);
        for(size_t a = 0; a < p->n_addr; a++) {
            const uint8_t *b = p->addr[a].bytes;
            (void)fprintf(f, " %u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        }
        (void)fputc('\n', f);
    }
    (void)fclose(f);
}

static bool peer_addr_add(hc_peer *p, const hc_announce_addr *a)
{
    for(size_t i = 0; i < p->n_addr; i++) {
        if(p->addr[i].family == a->family
            && memcmp(p->addr[i].bytes, a->bytes, sizeof(a->bytes)) == 0) {
            return true;
        }
    }
    if(p->n_addr >= HC_STORE_PEER_ADDR) {
        return false;
    }
    p->addr[p->n_addr++] = *a;
    return true;
}

bool store_peer_touch(const char *dev, uint16_t port,
    const hc_announce_addr *addr, size_t n, const char *source_ip)
{
    hc_peer *p = NULL;
    for(size_t i = 0; i < n_peers && p == NULL; i++) {
        if(strcmp(peers[i].dev, dev) == 0) {
            p = &peers[i];
        }
    }
    if(p == NULL) {
        if(n_peers >= HC_STORE_PEERS_MAX) {
            return false;
        }
        p = &peers[n_peers++];
        memset(p, 0, sizeof(*p));
        (void)snprintf(p->dev, sizeof(p->dev), "%s", dev);
    }
    p->last_ms = plat_unix_ms();
    if(port != 0) {
        p->tcp_port = port;
    }
    for(size_t i = 0; i < n; i++) {
        if(addr[i].family == 4u) {
            (void)peer_addr_add(p, &addr[i]);
        }
    }
    if(source_ip != NULL) {
        hc_announce_addr a;
        unsigned v[4];
        memset(&a, 0, sizeof(a));
        if(sscanf(source_ip, "%u.%u.%u.%u", &v[0], &v[1], &v[2], &v[3]) == 4) {
            a.family = 4u;
            for(size_t i = 0; i < 4u; i++) {
                a.bytes[i] = (uint8_t)v[i];
            }
            (void)peer_addr_add(p, &a);
        }
    }
    peers_save();
    return true;
}

const hc_peer *store_peers(size_t *n)
{
    *n = n_peers;
    return peers;
}

const hc_peer *store_find(const char *dev)
{
    for(size_t i = 0; i < n_peers; i++) {
        if(strcmp(peers[i].dev, dev) == 0) {
            return &peers[i];
        }
    }
    return NULL;
}
