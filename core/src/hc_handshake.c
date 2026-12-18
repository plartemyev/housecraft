/* hc_handshake.c — see hc_handshake.h. */

#include "hc_handshake.h"

#include <sodium.h>
#include <stdio.h>
#include <string.h>

#include "hc_json.h"
#include "hc_valid.h"

#define HELLO_DOMAIN "hc-handshake-1"
#define PAIR_DOMAIN "hc-pair-1"
#define SAFETY_DOMAIN "hc-safety-1"
#define TEXT_MAX 192u /* the longest encoded field, with room to spare */

static void put_millis(unsigned char *out, uint64_t v)
{
	for(size_t i = 0; i < 8u; i++) {
		out[i] = (unsigned char)(v >> (8u * (7u - i)));
	}
}

/* The transcript both sides sign: the domain, then the two hellos, the
 * initiator's first, each its id, key, nonce, wall clock and certificate
 * hash. */
static void transcript(hc_buf *t, const hc_hello *i, const hc_hello *r)
{
	unsigned char mi[8], mr[8];

	put_millis(mi, i->unix_ms);
	put_millis(mr, r->unix_ms);
	t->len = 0;
	(void)hc_buf_puts(t, HELLO_DOMAIN);
	(void)hc_buf_putb(t, i->dev, HC_ID_TEXT - 1u);
	(void)hc_buf_putb(t, r->dev, HC_ID_TEXT - 1u);
	(void)hc_buf_putb(t, (const char *)i->pk, HC_IDENTITY_PK);
	(void)hc_buf_putb(t, (const char *)r->pk, HC_IDENTITY_PK);
	(void)hc_buf_putb(t, (const char *)i->nonce, HC_HANDSHAKE_NONCE);
	(void)hc_buf_putb(t, (const char *)r->nonce, HC_HANDSHAKE_NONCE);
	(void)hc_buf_putb(t, (const char *)i->cert, HC_HANDSHAKE_HASH);
	(void)hc_buf_putb(t, (const char *)r->cert, HC_HANDSHAKE_HASH);
	(void)hc_buf_putb(t, (const char *)mi, sizeof(mi));
	(void)hc_buf_putb(t, (const char *)mr, sizeof(mr));
}

static bool put_b64(hc_buf *out, const unsigned char *bin, size_t n)
{
	char text[TEXT_MAX];

	if(sodium_bin2base64(text, sizeof(text), bin, n, sodium_base64_VARIANT_ORIGINAL) == NULL) {
		return false;
	}
	return hc_buf_put_json_str(out, text, strlen(text));
}

static bool put_hex(hc_buf *out, const unsigned char *bin, size_t n)
{
	char text[TEXT_MAX];

	(void)sodium_bin2hex(text, sizeof(text), bin, n);
	return hc_buf_put_json_str(out, text, strlen(text));
}

static bool take_b64(const char *text, unsigned char *out, size_t n)
{
	size_t len = 0;

	return sodium_base642bin(out, n, text, strlen(text), NULL, &len, NULL,
		sodium_base64_VARIANT_ORIGINAL) == 0 && len == n;
}

static bool take_hex(const char *text, unsigned char *out, size_t n)
{
	size_t len = 0;

	return sodium_hex2bin(out, n, text, strlen(text), NULL, &len, NULL) == 0 && len == n;
}

/* The proof of the offering device's code: HMAC-SHA-256 under the code
 * over the hello's own fields. */
static void pair_proof(const char *code, const hc_hello *h, unsigned char out[HC_PAIR_PROOF])
{
	unsigned char key[crypto_auth_hmacsha256_KEYBYTES] = { 0 };
	unsigned char msg[200];
	size_t n = 0;

	memcpy(msg, PAIR_DOMAIN, strlen(PAIR_DOMAIN) + 1u);
	n += strlen(PAIR_DOMAIN) + 1u;
	memcpy(msg + n, h->dev, HC_ID_TEXT - 1u);
	n += HC_ID_TEXT - 1u;
	memcpy(msg + n, h->pk, HC_IDENTITY_PK);
	n += HC_IDENTITY_PK;
	memcpy(msg + n, h->nonce, HC_HANDSHAKE_NONCE);
	n += HC_HANDSHAKE_NONCE;
	memcpy(msg + n, h->cert, HC_HANDSHAKE_HASH);
	n += HC_HANDSHAKE_HASH;
	put_millis(msg + n, h->unix_ms);
	n += 8u;
	memcpy(key, code, strlen(code));
	(void)crypto_auth_hmacsha256(out, msg, n, key);
}

/* The hello as JSON; the proof only of a request that pairs. */
static bool hello_json(hc_buf *out, const hc_hello *h, bool with_proof)
{
	char wall[24];
	const int wn = snprintf(wall, sizeof(wall), ",\"wall\":%llu",
		(unsigned long long)h->unix_ms);

	out->len = 0;
	bool ok = wn > 0 && (size_t)wn < sizeof(wall)
		&& hc_buf_puts(out, "{\"v\":2,\"dev\":")
		&& hc_buf_put_json_str(out, h->dev, HC_ID_TEXT - 1u)
		&& hc_buf_puts(out, ",\"pk\":") && put_b64(out, h->pk, HC_IDENTITY_PK)
		&& hc_buf_puts(out, ",\"nonce\":") && put_b64(out, h->nonce, HC_HANDSHAKE_NONCE)
		&& hc_buf_puts(out, ",\"cert\":") && put_hex(out, h->cert, HC_HANDSHAKE_HASH)
		&& hc_buf_puts(out, wall)
		&& hc_buf_puts(out, h->pair ? ",\"pair\":1" : ",\"pair\":0");

	if(ok && with_proof) {
		ok = hc_buf_puts(out, ",\"proof\":") && put_hex(out, h->proof, HC_PAIR_PROOF);
	}
	return ok && hc_buf_puts(out, "}");
}

bool hc_handshake_hello(hc_buf *out, const hc_identity *id,
	const unsigned char cert[HC_HANDSHAKE_HASH], uint64_t unix_ms,
	const char *code)
{
	hc_hello h;

	if(code != NULL && strlen(code) != HC_PAIR_CODE_DIGITS) {
		return false;
	}
	memset(&h, 0, sizeof(h));
	memcpy(h.dev, id->dev, HC_ID_TEXT);
	memcpy(h.pk, id->pk, HC_IDENTITY_PK);
	memcpy(h.cert, cert, HC_HANDSHAKE_HASH);
	h.unix_ms = unix_ms;
	randombytes_buf(h.nonce, HC_HANDSHAKE_NONCE);
	h.pair = (code != NULL);
	if(h.pair) {
		pair_proof(code, &h, h.proof);
	}
	return hc_valid_uuid7(h.dev) && hello_json(out, &h, h.pair);
}

bool hc_handshake_read(const char *json, size_t len, hc_arena *a, hc_hello *h)
{
	char err[128];
	const hc_jnode *root = hc_json_parse(a, json, len, err, sizeof(err));
	const hc_jnode *v, *dev, *pk, *nonce, *cert, *pair, *proof, *wall;

	if(root == NULL || root->type != HC_J_OBJ) {
		return false;
	}
	for(const hc_jnode *k = root->child; k != NULL; k = k->next) {
		const bool known = (k->key_len == 1u && k->key[0] == 'v')
			|| (k->key_len == 3u && memcmp(k->key, "dev", 3u) == 0)
			|| (k->key_len == 2u && memcmp(k->key, "pk", 2u) == 0)
			|| (k->key_len == 5u && memcmp(k->key, "nonce", 5u) == 0)
			|| (k->key_len == 4u && memcmp(k->key, "cert", 4u) == 0)
			|| (k->key_len == 4u && memcmp(k->key, "wall", 4u) == 0)
			|| (k->key_len == 4u && memcmp(k->key, "pair", 4u) == 0)
			|| (k->key_len == 5u && memcmp(k->key, "proof", 5u) == 0);
		if(!known) {
			return false;
		}
	}
	v = hc_jobj_get(root, "v");
	dev = hc_jobj_get(root, "dev");
	pk = hc_jobj_get(root, "pk");
	nonce = hc_jobj_get(root, "nonce");
	cert = hc_jobj_get(root, "cert");
	wall = hc_jobj_get(root, "wall");
	pair = hc_jobj_get(root, "pair");
	proof = hc_jobj_get(root, "proof");
	if(v == NULL || v->type != HC_J_NUM || v->num != 2
		|| dev == NULL || dev->type != HC_J_STR || dev->str_len != HC_ID_TEXT - 1u
		|| !hc_valid_uuid7(dev->str)
		|| pk == NULL || pk->type != HC_J_STR || nonce == NULL || nonce->type != HC_J_STR
		|| cert == NULL || cert->type != HC_J_STR
		|| wall == NULL || wall->type != HC_J_NUM || wall->num < 0
		|| pair == NULL || pair->type != HC_J_NUM || (pair->num != 0 && pair->num != 1)) {
		return false;
	}
	memset(h, 0, sizeof(*h));
	memcpy(h->dev, dev->str, HC_ID_TEXT);
	h->unix_ms = (uint64_t)wall->num;
	h->pair = (pair->num == 1);
	if(!take_b64(pk->str, h->pk, HC_IDENTITY_PK)
		|| !take_b64(nonce->str, h->nonce, HC_HANDSHAKE_NONCE)
		|| !take_hex(cert->str, h->cert, HC_HANDSHAKE_HASH)) {
		return false;
	}
	if(h->pair) {
		return proof != NULL && proof->type == HC_J_STR
			&& take_hex(proof->str, h->proof, HC_PAIR_PROOF);
	}
	return proof == NULL;
}

bool hc_handshake_sign(hc_buf *out, const hc_identity *id, const hc_hello *initiator,
	const hc_hello *responder)
{
	hc_buf t;
	unsigned char sig[HC_HANDSHAKE_SIG];
	bool ok;

	(void)hc_buf_init(&t, 256u);
	transcript(&t, initiator, responder);
	ok = crypto_sign_detached(sig, NULL, (const unsigned char *)t.data, t.len, id->sk) == 0;
	hc_buf_free(&t);
	out->len = 0;
	return ok && hc_buf_puts(out, "{\"sig\":") && put_b64(out, sig, HC_HANDSHAKE_SIG)
		&& hc_buf_puts(out, "}");
}

bool hc_handshake_verify(const char *json, size_t len, hc_arena *a,
	const unsigned char pk[HC_IDENTITY_PK], const hc_hello *initiator,
	const hc_hello *responder)
{
	char err[128];
	const hc_jnode *root = hc_json_parse(a, json, len, err, sizeof(err));
	const hc_jnode *sig;
	hc_buf t;
	unsigned char bin[HC_HANDSHAKE_SIG];
	bool ok;

	if(root == NULL || root->type != HC_J_OBJ || root->child == NULL
		|| root->child->next != NULL) {
		return false;
	}
	sig = hc_jobj_get(root, "sig");
	if(sig == NULL || sig->type != HC_J_STR || !take_b64(sig->str, bin, sizeof(bin))) {
		return false;
	}
	(void)hc_buf_init(&t, 256u);
	transcript(&t, initiator, responder);
	ok = crypto_sign_verify_detached(bin, (const unsigned char *)t.data, t.len, pk) == 0;
	hc_buf_free(&t);
	return ok;
}

bool hc_pair_code(char out[HC_PAIR_CODE_DIGITS + 1u])
{
	const uint32_t n = 100000u + randombytes_uniform(900000u);
	const int w = snprintf(out, HC_PAIR_CODE_DIGITS + 1u, "%06u", n);

	return w == (int)HC_PAIR_CODE_DIGITS;
}

bool hc_pair_proof_ok(const char *code, const hc_hello *hello)
{
	unsigned char want[HC_PAIR_PROOF];

	if(!hello->pair || strlen(code) != HC_PAIR_CODE_DIGITS) {
		return false;
	}
	pair_proof(code, hello, want);
	return sodium_memcmp(want, hello->proof, HC_PAIR_PROOF) == 0;
}

void hc_safety_number(const unsigned char pk_a[HC_IDENTITY_PK],
	const unsigned char pk_b[HC_IDENTITY_PK], char out[HC_SAFETY_TEXT + 1u])
{
	const bool a_first = (memcmp(pk_a, pk_b, HC_IDENTITY_PK) <= 0);
	const unsigned char *lo = a_first ? pk_a : pk_b;
	const unsigned char *hi = a_first ? pk_b : pk_a;
	unsigned char digest[crypto_hash_sha512_BYTES];
	size_t o = 0;

	/* a group of five digits out of each hash of the pair under its number */
	for(unsigned g = 0; g < HC_SAFETY_GROUPS; g++) {
		crypto_hash_sha512_state st;
		const unsigned char number = (unsigned char)g;

		(void)crypto_hash_sha512_init(&st);
		(void)crypto_hash_sha512_update(&st, (const unsigned char *)SAFETY_DOMAIN,
			strlen(SAFETY_DOMAIN) + 1u);
		(void)crypto_hash_sha512_update(&st, &number, 1u);
		(void)crypto_hash_sha512_update(&st, lo, HC_IDENTITY_PK);
		(void)crypto_hash_sha512_update(&st, hi, HC_IDENTITY_PK);
		(void)crypto_hash_sha512_final(&st, digest);
		for(unsigned d = 0; d < 5u; d++) {
			out[o++] = (char)('0' + digest[d] % 10u);
		}
		if(g + 1u < HC_SAFETY_GROUPS) {
			out[o++] = ' ';
		}
	}
	out[o] = '\0';
}

