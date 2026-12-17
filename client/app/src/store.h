/* store.h — the stand-in for the core's log until spike 3 keeps it in
 * SQLite (12 §13.3): one file of event envelopes, one per line, and the
 * peers remembered from the last contact (12 §7.3: addresses come from
 * the last contact, and a knock reaches a phone whose address did not
 * change). The net thread alone owns it.
 */
#ifndef HC_STORE_H
#define HC_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_announce.h"
#include "hc_sync.h"
#include "hc_vc.h"

#define HC_STORE_MAX_EVENTS 50000u
#define HC_STORE_PEERS_MAX 16u
#define HC_STORE_PEER_ADDR 8u
#define HC_STORE_PAGE_BYTES (192u * 1024u) /* of events in one message */

typedef struct {
    char dev[HC_ID_TEXT];
    uint64_t last_ms; /* the last contact, Unix milliseconds */
    uint16_t tcp_port;
    size_t n_addr;
    hc_announce_addr addr[HC_STORE_PEER_ADDR];
} hc_peer;

/* Open the files of dir; events that do not pass the check are dropped. */
bool store_open(const char *dir, const char *own_dev);

/* Own events: a group of count notes (spike traffic). */
bool store_add_group(uint32_t count);

/* Events of a message, already checked by hc_sync_decode: each is kept
 * when its dev:seq is new. Returns how many were new. */
size_t store_apply(const hc_sync_event *ev, size_t n);

/* The vector clock of the log: per device the contiguous prefix (06 §5.2). */
void store_vc(hc_vc *vc);

/* The events the holder of peer lacks, in (hlc, dev, seq) order, cut at
 * a group boundary; *more says whether any remain after the page. */
size_t store_page(const hc_vc *peer, size_t max_events, hc_sync_event *out,
    bool *more);

/* Remember a peer: its addresses and the address the datagram came from. */
bool store_peer_touch(const char *dev, uint16_t port,
    const hc_announce_addr *addr, size_t n, const char *source_ip);

const hc_peer *store_peers(size_t *n);
const hc_peer *store_find(const char *dev); /* NULL when unknown */
size_t store_count(void);
size_t store_own_count(void);

#endif /* HC_STORE_H */
