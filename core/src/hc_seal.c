/* hc_seal.c — see hc_seal.h. */

#include "hc_seal.h"

#include <assert.h>
#include <sodium.h>
#include <string.h>

static const char FINGERPRINT_DOMAIN[] = "housecraft key fingerprint v1";
static const char PASSPHRASE_DOMAIN[] = "housecraft lab passphrase v1";

bool hc_seal_init(void)
{
	return sodium_init() >= 0;
}

void hc_seal_key_random(hc_seal_key * k)
{
	assert(k != NULL);

	randombytes_buf(k->bytes, HC_SEAL_KEY_BYTES);
}

void hc_seal_key_from_passphrase(hc_seal_key * k, const char * passphrase,
	size_t len)
{
	assert(k != NULL);
	assert(passphrase != NULL || len == 0);

	crypto_generichash_state st;
	(void)crypto_generichash_init(&st, NULL, 0u, HC_SEAL_KEY_BYTES);
	(void)crypto_generichash_update(&st, (const unsigned char *)PASSPHRASE_DOMAIN,
		sizeof(PASSPHRASE_DOMAIN));
	if(len > 0) {
		(void)crypto_generichash_update(&st, (const unsigned char *)passphrase, len);
	}
	(void)crypto_generichash_final(&st, k->bytes, HC_SEAL_KEY_BYTES);
}

void hc_seal_key_fingerprint(const hc_seal_key * k, char out[17])
{
	assert(k != NULL);
	assert(out != NULL);

	uint8_t digest[HC_SEAL_KEY_BYTES];
	crypto_generichash(digest, sizeof(digest), k->bytes, HC_SEAL_KEY_BYTES,
		(const unsigned char *)FINGERPRINT_DOMAIN, sizeof(FINGERPRINT_DOMAIN));
	static const char digits[] = "0123456789abcdef";
	for(size_t i = 0; i < 8u; i++) {
		out[i * 2u] = digits[digest[i] >> 4];
		out[i * 2u + 1u] = digits[digest[i] & 0xfu];
	}
	out[16] = '\0';
}

bool hc_seal_seal(const hc_seal_key * k, const uint8_t * pt, size_t pt_len,
	uint8_t * out, size_t out_cap, size_t * out_len)
{
	assert(k != NULL);
	assert(pt != NULL || pt_len == 0);
	assert(out != NULL);
	assert(out_len != NULL);

	if(out_cap < HC_SEAL_OVERHEAD + pt_len) {
		return false;
	}
	uint8_t nonce[HC_SEAL_NONCE_BYTES];
	randombytes_buf(nonce, sizeof(nonce));
	if(crypto_secretbox_easy(out + HC_SEAL_NONCE_BYTES, pt, pt_len,
		nonce, k->bytes) != 0) {
		return false;
	}
	memcpy(out, nonce, HC_SEAL_NONCE_BYTES);
	*out_len = HC_SEAL_OVERHEAD + pt_len;
	return true;
}

bool hc_seal_open(const hc_seal_key * k, const uint8_t * in, size_t in_len,
	uint8_t * pt, size_t pt_cap, size_t * pt_len)
{
	assert(k != NULL);
	assert(in != NULL);
	assert(pt != NULL);
	assert(pt_len != NULL);

	if(in_len < HC_SEAL_OVERHEAD || in_len - HC_SEAL_OVERHEAD > pt_cap) {
		return false;
	}
	size_t pt_len_ = in_len - HC_SEAL_OVERHEAD;
	if(crypto_secretbox_open_easy(pt, in + HC_SEAL_NONCE_BYTES,
		pt_len_ + 16u, in, k->bytes) != 0) {
		return false;
	}
	*pt_len = pt_len_;
	return true;
}
