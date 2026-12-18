/* hc_handshake.h — the signed handshake of a session (12 §7.6).
 *
 * Over the TLS channel (the client's tls.h), before any event moves, each
 * side says what it is — its device id, its public key, a nonce, the hash
 * of its TLS certificate — and signs the two hellos with its device key.
 * The signatures cover the nonces, so a replay is another transcript, and
 * both certificate hashes, so that whoever sits between two devices with
 * certificates of its own cannot relay them: the client end checks the
 * hash in the peer's hello against the certificate it saw, and signs only
 * when they agree, and the server end proceeds only on the client's
 * signature. A side trusts the other by the key the device directory holds
 * for its id, and by nothing else: a device it does not know, or one that
 * is revoked, is refused.
 *
 * The first pairing has no directory entry yet. There the two people
 * compare the safety number — a function of the two public keys, the same
 * on both screens — and only when it matches does each side sign. The
 * offering device shows a pairing code, and a request carries a proof of
 * it: the offer is the user's deliberate act, and nothing is answered
 * without it.
 *
 * Needs the random source of hc_seal_init().
 */
#ifndef HC_HANDSHAKE_H
#define HC_HANDSHAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_identity.h"

#define HC_HANDSHAKE_NONCE 24u
#define HC_HANDSHAKE_HASH 32u
#define HC_HANDSHAKE_SIG 64u
#define HC_PAIR_PROOF 32u
#define HC_PAIR_CODE_DIGITS 6u
#define HC_SAFETY_GROUPS 12u
#define HC_SAFETY_TEXT 71u /* twelve groups of five digits and the spaces */

/* What a side says of itself first. */
typedef struct {
	char dev[HC_ID_TEXT];
	unsigned char pk[HC_IDENTITY_PK];
	unsigned char nonce[HC_HANDSHAKE_NONCE];
	unsigned char cert[HC_HANDSHAKE_HASH];
	uint64_t unix_ms;                   /* the sender's wall clock, signed too */
	bool pair;                          /* it asks to pair */
	unsigned char proof[HC_PAIR_PROOF]; /* of the offering device's code */
} hc_hello;

/* The initiator's hello, as JSON: a new nonce in it. With a code, the
 * device asks to pair and proves the code. */
bool hc_handshake_hello(hc_buf *out, const hc_identity *id,
	const unsigned char cert[HC_HANDSHAKE_HASH], uint64_t unix_ms,
	const char *code);

/* The hello the other side sent; false when it is not one of ours. */
bool hc_handshake_read(const char *json, size_t len, hc_arena *a, hc_hello *hello);

/* A signature over the two hellos, as the message {"sig":"…"}; and one
 * checked against a public key. The initiator's hello is first in both. */
bool hc_handshake_sign(hc_buf *out, const hc_identity *id,
	const hc_hello *initiator, const hc_hello *responder);
bool hc_handshake_verify(const char *json, size_t len, hc_arena *a,
	const unsigned char pk[HC_IDENTITY_PK], const hc_hello *initiator,
	const hc_hello *responder);

/* The pairing code an offering device shows: six digits. */
bool hc_pair_code(char out[HC_PAIR_CODE_DIGITS + 1u]);
/* Whether a hello carries the proof of that code. */
bool hc_pair_proof_ok(const char *code, const hc_hello *hello);

/* The safety number of two public keys: the same on both sides, whatever
 * their order — twelve groups of five digits, spaced. */
void hc_safety_number(const unsigned char pk_a[HC_IDENTITY_PK],
	const unsigned char pk_b[HC_IDENTITY_PK], char out[HC_SAFETY_TEXT + 1u]);

#endif /* HC_HANDSHAKE_H */
