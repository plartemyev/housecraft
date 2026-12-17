/* session.h — one synchronisation session over a connection (06 §5.3). */
#ifndef HC_SESSION_H
#define HC_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_announce.h"

typedef struct {
    bool ok;
    size_t events_in; /* applied from the peer */
    size_t events_out; /* sent to the peer */
    uint32_t ms;
} hc_sync_result;

/* Connect to the peer and run the session as the caller. False when no
 * address of the peer accepted the connection. */
bool session_initiator(uint16_t port, const hc_announce_addr *addr, size_t n,
    hc_sync_result *res);

/* Run the session on an accepted connection. */
bool session_responder(int fd, hc_sync_result *res);

#endif /* HC_SYNC_H */
