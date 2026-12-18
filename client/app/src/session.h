/* session.h — one synchronisation session over a connection (06 §5.3):
 * TLS, the signed handshake of the core (12 §7.6), then the events. */
#ifndef HC_SESSION_H
#define HC_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#include "hc_announce.h"
#include "hc_handshake.h"
#include "hc_identity.h"
#include "hc_seal.h"
#include "hc_store.h"

typedef struct {
    bool ok;
    bool refused; /* the handshake refused the peer; why says why */
    bool paired; /* a device the directory did not know, paired by the safety number */
    bool skew; /* the handshake refused a clock difference beyond the bound */
    int64_t skew_ms; /* peer wall clock minus this device's, when skew is set */
    char peer[HC_ID_TEXT];
    unsigned char peer_pk[HC_IDENTITY_PK]; /* the key the session was trusted by */
    char why[160];
    size_t events_in; /* applied from the peer */
    size_t events_out; /* sent to the peer */
    uint32_t ms;
} hc_sync_result;

/* What a session authenticates with: the device's identity, and a pairing
 * — an offer the user keeps open, or a request. */
typedef struct {
    hc_identity *id;
    /* The offer: the code the screen shows, for as long as the screen is
     * open. *answer is 0 until the user gives it, then 1 for a match and 2
     * for none. The safety number is written here for the screen. */
    char offer_code[HC_PAIR_CODE_DIGITS + 1u];
    atomic_int *answer;
    char safety[HC_SAFETY_TEXT + 1u];
    /* Called when the safety number is ready, before the user is awaited. */
    void (*on_safety)(void *ctx, const char *safety);
    void *ctx;
    /* The request: the code typed on the offering device's screen. */
    char request_code[HC_PAIR_CODE_DIGITS + 1u];
    /* The household key: what an offer hands over, what a request receives. */
    hc_seal_key *household;
    /* A test's wall-clock offset in the hello, milliseconds; 0 normally. */
    int64_t wall_offset_ms;
} hc_session_auth;

/* Connect to the peer and run the session as the caller, on store. False
 * when no address of the peer accepted the connection. */
bool session_initiator(hc_store *store, uint16_t port,
    const hc_announce_addr *addr, size_t n, hc_session_auth *auth,
    hc_sync_result *res);

/* Run the session on an accepted connection, on store; the socket is
 * closed here. */
bool session_responder(hc_store *store, int fd, hc_session_auth *auth,
    hc_sync_result *res);

/* The session worker and the net thread share the store under this lock. */
void session_store_lock(void);
void session_store_unlock(void);

#endif /* HC_SESSION_H */
