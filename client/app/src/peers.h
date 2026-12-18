/* peers.h — the peers remembered from the last contact (12 §7.3: addresses
 * come from the last contact, and a knock reaches a phone whose address did
 * not change).
 *
 * The log and its fold are the core's since spike 3 (12 §13.3,
 * ../core/src/hc_store.h); what is left here is the net code's own local
 * state, which no event carries: one file of addresses. The device
 * directory replaces the file when pairing arrives. The net thread alone
 * owns it.
 */
#ifndef HC_PEERS_H
#define HC_PEERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_announce.h"
#include "hc_id.h"

#define HC_PEERS_MAX 16u
#define HC_PEER_ADDR 8u

typedef struct {
    char dev[HC_ID_TEXT];
    uint64_t last_ms; /* the last contact, Unix milliseconds */
    uint16_t tcp_port;
    size_t n_addr;
    hc_announce_addr addr[HC_PEER_ADDR];
} hc_peer;

/* Read the addresses in dir/peers.txt (nothing happens when there is none). */
void peers_load(const char *dir);

/* Remember a peer: its addresses and the address the datagram came from. */
bool peers_touch(const char *dev, uint16_t port,
    const hc_announce_addr *addr, size_t n, const char *source_ip);

const hc_peer *peers_all(size_t *n);
const hc_peer *peers_find(const char *dev); /* NULL when unknown */

#endif /* HC_PEERS_H */
