/* hc_identity.h — a device's key pair (02 §8.3, 12 §7.6).
 *
 * An Ed25519 pair from libsodium, made at the device's first start and
 * never leaving it: the private key signs every session's handshake
 * (hc_handshake.h), and the public one is in the device's own record of
 * the device directory — its device.upsert event — as base64. The pair is
 * kept in one file of the device's own directory: the device id, then the
 * seed the pair is grown from again.
 *
 * Needs the random source of hc_seal_init().
 */
#ifndef HC_IDENTITY_H
#define HC_IDENTITY_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_id.h"

#define HC_IDENTITY_PK 32u
#define HC_IDENTITY_SK 64u
#define HC_IDENTITY_SEED 32u
#define HC_IDENTITY_PK_TEXT 45u /* base64: 32 bytes and the padding */

typedef struct {
	char dev[HC_ID_TEXT];
	unsigned char pk[HC_IDENTITY_PK];
	unsigned char sk[HC_IDENTITY_SK];
} hc_identity;

/* A new identity: a key pair, and an id stamped with unix_ms. */
bool hc_identity_create(hc_identity *id, uint64_t unix_ms);
/* The identity of a seed and an id, as the file keeps them. */
bool hc_identity_from_seed(hc_identity *id, const char dev[HC_ID_TEXT],
	const unsigned char seed[HC_IDENTITY_SEED]);

/* Written beside path, then renamed onto it, readable by the device only. */
bool hc_identity_save(const hc_identity *id, const char *path);
/* False when there is no file, or it is not one of ours. */
bool hc_identity_load(hc_identity *id, const char *path);

/* The public key as the directory carries it; and the text back to bytes. */
void hc_identity_public_text(const hc_identity *id, char out[HC_IDENTITY_PK_TEXT]);
bool hc_identity_public_bytes(const char *text, unsigned char pk[HC_IDENTITY_PK]);

#endif /* HC_IDENTITY_H */
