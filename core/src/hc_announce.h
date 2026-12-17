/* hc_announce.h — the private announcement, the knock and its answer
 * (12 §7.2, §7.3).
 *
 * One sealed datagram serves three purposes, told apart by its kind:
 *
 *   ANNOUNCE  to the group address and the local broadcast, while the
 *             application is in front (12 §7.1);
 *   KNOCK     to the addresses a peer last reported for this network, from
 *             the quarter-hour alarm and when a VPN interface appears
 *             (D51, D53);
 *   ANSWER    back to whoever announced or knocked, with the answerer's
 *             own addresses; then the announcer connects and the two
 *             synchronise (12 §7.3 step 4).
 *
 * What a stranger on the network sees is opaque bytes of a fixed shape.
 * Inside, nothing names a device, a person or a household: a random label
 * per run of the application, the device id (a UUID the directory will
 * hold from spike 3 on), the addresses to reach it on, and its clock. The
 * clock is a damping window against replays, not an authentication: a
 * datagram further than HC_ANNOUNCE_SKEW_MS from the receiver's clock is
 * dropped, and nothing else depends on the two clocks agreeing.
 *
 * The wire is little-endian and private to this implementation (D46):
 *
 *   0  u8    version
 *   1  u8    kind
 *   2  u16   TCP port of the listener
 *   4  [8]   instance label, random per run
 *   12 [16]  device id
 *   28 u64   Unix milliseconds
 *   36 u8    address count
 *   37 each  u8 family (4 or 6), then 4 or 16 bytes
 */
#ifndef HC_ANNOUNCE_H
#define HC_ANNOUNCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_seal.h"

#define HC_ANNOUNCE_VERSION 1u
#define HC_ANNOUNCE_MAX_ADDR 8u
#define HC_ANNOUNCE_ADDR_BYTES 16u
#define HC_ANNOUNCE_MAX_PLAIN \
	(37u + HC_ANNOUNCE_MAX_ADDR * (1u + HC_ANNOUNCE_ADDR_BYTES))
#define HC_ANNOUNCE_MAX_SEALED (HC_SEAL_OVERHEAD + HC_ANNOUNCE_MAX_PLAIN)
#define HC_ANNOUNCE_SKEW_MS (24u * 60u * 60u * 1000u)
#define HC_ANNOUNCE_DEV_BYTES 16u
#define HC_ANNOUNCE_DEV_TEXT 37u

typedef enum {
	HC_ANNOUNCE_KIND_ANNOUNCE = 1,
	HC_ANNOUNCE_KIND_KNOCK = 2,
	HC_ANNOUNCE_KIND_ANSWER = 3
} hc_announce_kind;

typedef struct {
	uint8_t family; /* 4 or 6; bytes[4..15] stay zero for a 4 */
	uint8_t bytes[HC_ANNOUNCE_ADDR_BYTES];
} hc_announce_addr;

typedef struct {
	uint8_t kind;
	uint16_t tcp_port;
	uint8_t label[8];
	uint8_t dev[HC_ANNOUNCE_DEV_BYTES];
	uint64_t unix_ms;
	size_t n_addr;
	hc_announce_addr addr[HC_ANNOUNCE_MAX_ADDR];
} hc_announce;

/* out needs HC_ANNOUNCE_MAX_SEALED bytes. */
bool hc_announce_seal(const hc_seal_key * k, const hc_announce * a,
	uint8_t * out, size_t out_cap, size_t * out_len);

/* Fails on a wrong key, a wrong version, a kind outside the three, a
 * truncated datagram, an address count beyond the bound — and, when
 * now_ms is not zero, on a stamp outside the skew window. */
bool hc_announce_open(const hc_seal_key * k, const uint8_t * in,
	size_t in_len, uint64_t now_ms, hc_announce * a);

/* The device id as text. */
void hc_announce_dev_text(const hc_announce * a, char out[HC_ANNOUNCE_DEV_TEXT]);

#endif /* HC_ANNOUNCE_H */
