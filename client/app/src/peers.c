/* peers.c — see peers.h. */

#include "peers.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hc_valid.h"
#include "platform.h"

static hc_peer peers[HC_PEERS_MAX];
static size_t n_peers;
static char dir_path[480];
static uint64_t last_save_ms;

static void peers_save(void)
{
    char path[600], tmp[608];
    (void)snprintf(path, sizeof(path), "%s/peers.txt", dir_path);
    (void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if(f == NULL) {
        plat_log("peers: cannot write %s", path);
        return;
    }
    bool ok = true;
    for(size_t i = 0; ok && i < n_peers; i++) {
        const hc_peer *p = &peers[i];
        if(fprintf(f, "%s %llu %u", p->dev, (unsigned long long)p->last_ms,
            (unsigned)p->tcp_port) < 0) {
            ok = false;
            break;
        }
        for(size_t a = 0; ok && a < p->n_addr; a++) {
            const uint8_t *b = p->addr[a].bytes;
            if(fprintf(f, " %u.%u.%u.%u", b[0], b[1], b[2], b[3]) < 0) {
                ok = false;
            }
        }
        if(ok && fputc('\n', f) == EOF) ok = false;
    }
    if(ok && fflush(f) != 0) ok = false;
    if(ok && fchmod(fileno(f), 0600) != 0) ok = false;
    if(ok && fsync(fileno(f)) != 0) ok = false;
    if(fclose(f) != 0) ok = false;
    if(ok && rename(tmp, path) != 0) ok = false;
    if(!ok) {
        (void)remove(tmp);
        plat_log("peers: cannot write %s whole", path);
    }
}

void peers_load(const char *dir)
{
    (void)snprintf(dir_path, sizeof(dir_path), "%s", dir);
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/peers.txt", dir);
    FILE *f = fopen(path, "r");
    if(f == NULL) {
        return;
    }
    char line[512];
    while(fgets(line, sizeof(line), f) != NULL && n_peers < HC_PEERS_MAX) {
        hc_peer *p = &peers[n_peers];
        memset(p, 0, sizeof(*p));
        unsigned long long ms = 0;
        unsigned port = 0;
        int used = 0;
        if(sscanf(line, "%36s %llu %u%n", p->dev, &ms, &port, &used) != 3
            || !hc_valid_uuid7(p->dev) || port > 65535u) {
            continue;
        }
        p->last_ms = (uint64_t)ms;
        p->tcp_port = (uint16_t)port;
        const char *rest = line + used;
        while(*rest == ' ' && p->n_addr < HC_PEER_ADDR) {
            unsigned v[4];
            int n = 0;
            if(sscanf(rest, "%u.%u.%u.%u%n", &v[0], &v[1], &v[2], &v[3], &n) != 4
                || v[0] > 255u || v[1] > 255u || v[2] > 255u || v[3] > 255u) {
                break;
            }
            hc_announce_addr *a = &p->addr[p->n_addr++];
            a->family = 4u;
            for(size_t i = 0; i < 4; i++) {
                a->bytes[i] = (uint8_t)v[i];
            }
            rest += n;
        }
        n_peers++;
    }
    (void)fclose(f);
}

/* Add an address; false when it is new and replaces no slot. Keeps the
 * newest HC_PEER_ADDR addresses: a roaming peer never stops learning. */
static bool peer_addr_add(hc_peer *p, const hc_announce_addr *a)
{
    for(size_t i = 0; i < p->n_addr; i++) {
        if(p->addr[i].family == a->family
            && memcmp(p->addr[i].bytes, a->bytes, sizeof(a->bytes)) == 0) {
            return false;
        }
    }
    if(p->n_addr >= HC_PEER_ADDR) {
        memmove(&p->addr[0], &p->addr[1], (HC_PEER_ADDR - 1u) * sizeof(p->addr[0]));
        p->addr[HC_PEER_ADDR - 1u] = *a;
        return true;
    }
    p->addr[p->n_addr++] = *a;
    return true;
}

bool peers_touch(const char *dev, uint16_t port,
    const hc_announce_addr *addr, size_t n, const char *source_ip)
{
    assert(dev != NULL);

    hc_peer *p = NULL;
    bool changed = false;
    for(size_t i = 0; i < n_peers && p == NULL; i++) {
        if(strcmp(peers[i].dev, dev) == 0) {
            p = &peers[i];
        }
    }
    if(p == NULL) {
        if(n_peers >= HC_PEERS_MAX) {
            return false;
        }
        p = &peers[n_peers++];
        memset(p, 0, sizeof(*p));
        (void)snprintf(p->dev, sizeof(p->dev), "%s", dev);
        changed = true;
    }
    p->last_ms = plat_unix_ms();
    if(port != 0) {
        if(p->tcp_port != port) changed = true;
        p->tcp_port = port;
    }
    for(size_t i = 0; i < n; i++) {
        if(addr[i].family == 4u) {
            if(peer_addr_add(p, &addr[i])) changed = true;
        }
    }
    if(source_ip != NULL) {
        hc_announce_addr a;
        unsigned v[4];
        memset(&a, 0, sizeof(a));
        if(sscanf(source_ip, "%u.%u.%u.%u", &v[0], &v[1], &v[2], &v[3]) == 4
            && v[0] <= 255u && v[1] <= 255u && v[2] <= 255u && v[3] <= 255u) {
            a.family = 4u;
            for(size_t i = 0; i < 4; i++) {
                a.bytes[i] = (uint8_t)v[i];
            }
            if(peer_addr_add(p, &a)) changed = true;
        }
    }
    const uint64_t now = plat_mono_ms();
    if(changed || last_save_ms == 0 || now - last_save_ms >= 5000u) {
        peers_save();
        last_save_ms = now;
    }
    return true;
}

const hc_peer *peers_all(size_t *n)
{
    *n = n_peers;
    return peers;
}

const hc_peer *peers_find(const char *dev)
{
    for(size_t i = 0; i < n_peers; i++) {
        if(strcmp(peers[i].dev, dev) == 0) {
            return &peers[i];
        }
    }
    return NULL;
}
