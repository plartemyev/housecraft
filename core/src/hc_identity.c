/* hc_identity.c — see hc_identity.h. */

#define _POSIX_C_SOURCE 200809L

#include "hc_identity.h"

#include <assert.h>
#include <sodium.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hc_valid.h"

#define IDENTITY_MAGIC "HCIDENT"
#define IDENTITY_MAGIC_LEN 7u
#define IDENTITY_VERSION 1u
#define IDENTITY_FILE (IDENTITY_MAGIC_LEN + 1u + HC_ID_BYTES + HC_IDENTITY_SEED)
#define IDENTITY_PATH_MAX 480u

static_assert(IDENTITY_FILE == 56u, "the identity file is 56 bytes");

bool hc_identity_from_seed(hc_identity *id, const char dev[HC_ID_TEXT],
	const unsigned char seed[HC_IDENTITY_SEED])
{
	memset(id, 0, sizeof(*id));
	memcpy(id->dev, dev, HC_ID_TEXT);
	return crypto_sign_seed_keypair(id->pk, id->sk, seed) == 0;
}

bool hc_identity_create(hc_identity *id, uint64_t unix_ms)
{
	unsigned char seed[HC_IDENTITY_SEED];
	char dev[HC_ID_TEXT];
	bool ok;

	if(!hc_id_uuid7(unix_ms, dev)) {
		return false;
	}
	randombytes_buf(seed, sizeof(seed));
	ok = hc_identity_from_seed(id, dev, seed);
	sodium_memzero(seed, sizeof(seed));
	return ok;
}

bool hc_identity_save(const hc_identity *id, const char *path)
{
	unsigned char file[IDENTITY_FILE];
	uint8_t dev[HC_ID_BYTES];
	char tmp[IDENTITY_PATH_MAX + 4u];
	FILE *f;
	bool ok;

	if(strlen(path) + 1u > IDENTITY_PATH_MAX || !hc_id_parse(id->dev, dev)) {
		return false;
	}
	memcpy(file, IDENTITY_MAGIC, IDENTITY_MAGIC_LEN);
	file[IDENTITY_MAGIC_LEN] = IDENTITY_VERSION;
	memcpy(file + IDENTITY_MAGIC_LEN + 1u, dev, HC_ID_BYTES);
	/* the seed is the first half of the secret key */
	memcpy(file + IDENTITY_MAGIC_LEN + 1u + HC_ID_BYTES, id->sk, HC_IDENTITY_SEED);
	(void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "wb");
	if(f == NULL) {
		return false;
	}
	ok = fwrite(file, 1, sizeof(file), f) == sizeof(file);
	if(ok && fflush(f) != 0) ok = false;
	if(ok && fsync(fileno(f)) != 0) ok = false;
	if(ok && fchmod(fileno(f), 0600) != 0) ok = false;
	if(fclose(f) != 0) ok = false;
	if(ok && rename(tmp, path) != 0) ok = false;
	sodium_memzero(file, sizeof(file));
	if(!ok) {
		(void)remove(tmp);
	}
	return ok;
}

bool hc_identity_load(hc_identity *id, const char *path)
{
	unsigned char file[IDENTITY_FILE];
	char dev[HC_ID_TEXT];
	FILE *f;
	bool ok;

	f = fopen(path, "rb");
	if(f == NULL) {
		return false;
	}
	ok = fread(file, 1, sizeof(file), f) == sizeof(file) && fgetc(f) == EOF;
	(void)fclose(f);
	if(!ok || memcmp(file, IDENTITY_MAGIC, IDENTITY_MAGIC_LEN) != 0
		|| file[IDENTITY_MAGIC_LEN] != IDENTITY_VERSION) {
		return false;
	}
	hc_id_fmt(file + IDENTITY_MAGIC_LEN + 1u, dev);
	ok = hc_valid_uuid7(dev)
		&& hc_identity_from_seed(id, dev, file + IDENTITY_MAGIC_LEN + 1u + HC_ID_BYTES);
	sodium_memzero(file, sizeof(file));
	return ok;
}

void hc_identity_public_text(const hc_identity *id, char out[HC_IDENTITY_PK_TEXT])
{
	(void)sodium_bin2base64(out, HC_IDENTITY_PK_TEXT, id->pk, HC_IDENTITY_PK,
		sodium_base64_VARIANT_ORIGINAL);
}

bool hc_identity_public_bytes(const char *text, unsigned char pk[HC_IDENTITY_PK])
{
	size_t len = 0;

	return sodium_base642bin(pk, HC_IDENTITY_PK, text, strlen(text), NULL, &len, NULL,
		sodium_base64_VARIANT_ORIGINAL) == 0 && len == HC_IDENTITY_PK;
}
