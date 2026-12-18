/* peers.c — see peers.h. */

#include "peers.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hc_valid.h"
#include "platform.h"

static hc_peer peers[HC_PEERS_MAX];
static size_t n_peers;
static char dir_path[480];

static void peers_save(void)
{
    char path[600];
    (void)snprintf(path, sizeof(path), "%s/peers.txt", dir_path);
    FILE *f = fopen(path, "w");
    if(f == NULL) {
        plat_log("peers: cannot write %s", path);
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
            || !hc_valid_uuid7(p->dev)) {
            continue;
        }
        p->last_ms = (uint64_t)ms;
        p->tcp_port = (uint16_t)port;
        const char *rest = line + used;
        while(*rest == ' ' && p->n_addr < HC_PEER_ADDR) {
            unsigned v[4];
            int n = 0;
            if(sscanf(rest, "%u.%u.%u.%u%n", &v[0], &v[1], &v[2], &v[3], &n) != 4) {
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

static bool peer_addr_add(hc_peer *p, const hc_announce_addr *a)
{
    for(size_t i = 0; i < p->n_addr; i++) {
        if(p->addr[i].family == a->family
            && memcmp(p->addr[i].bytes, a->bytes, sizeof(a->bytes)) == 0) {
            return true;
        }
    }
    if(p->n_addr >= HC_PEER_ADDR) {
        return false;
    }
    p->addr[p->n_addr++] = *a;
    return true;
}

bool peers_touch(const char *dev, uint16_t port,
    const hc_announce_addr *addr, size_t n, const char *source_ip)
{
    assert(dev != NULL);

    hc_peer *p = NULL;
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
            for(size_t i = 0; i < 4; i++) {
                a.bytes[i] = (uint8_t)v[i];
            }
            (void)peer_addr_add(p, &a);
        }
    }
    peers_save();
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
