/* hc_seal.h — sealed datagrams under the household key (12 §7.2).
 *
 * An announcement or a knock is opaque to everybody but a device of the
 * household: secretbox (XSalsa20-Poly1305) under one symmetric key that
 * every paired device holds. libsodium (ISC, third_party/PIN) does the
 * arithmetic; the wire format is ours and private (D46): 24 bytes of
 * random nonce, then the sealed payload — 16 bytes of authenticator on
 * top of the plaintext.
 *
 * Until pairing exists (spike 3, 13 §4) the key is made at random or taken
 * alike on every device from a passphrase; that derivation is a plain hash,
 * a lab provision and no password protection.
 */
#ifndef HC_SEAL_H
#define HC_SEAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HC_SEAL_KEY_BYTES 32u
#define HC_SEAL_NONCE_BYTES 24u
#define HC_SEAL_OVERHEAD (HC_SEAL_NONCE_BYTES + 16u) /* nonce and authenticator */

typedef struct {
	uint8_t bytes[HC_SEAL_KEY_BYTES];
} hc_seal_key;

/* Exactly once, before anything else of this family (libsodium's rule);
 * false when the library cannot initialise or has no random source. */
bool hc_seal_init(void);

void hc_seal_key_random(hc_seal_key * k);

/* BLAKE2b-256 of a domain string and the passphrase; the lab provision. */
void hc_seal_key_from_passphrase(hc_seal_key * k, const char * passphrase,
	size_t len);

/* 16 lowercase hex digits of a public fingerprint and the terminator. */
void hc_seal_key_fingerprint(const hc_seal_key * k, char out[17]);

/* out needs HC_SEAL_OVERHEAD + pt_len bytes. */
bool hc_seal_seal(const hc_seal_key * k, const uint8_t * pt, size_t pt_len,
	uint8_t * out, size_t out_cap, size_t * out_len);

/* A sealed box of any size fits in pt_cap; a wrong key, a truncated or a
 * tampered box fails as a whole. */
bool hc_seal_open(const hc_seal_key * k, const uint8_t * in, size_t in_len,
	uint8_t * pt, size_t pt_cap, size_t * pt_len);

#endif /* HC_SEAL_H */
