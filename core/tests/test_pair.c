/* test_pair.c — the device identity and the signed handshake of a session
 * (12 §7.6): the key pair made, kept and read back; the public key as the
 * device directory carries it; both signatures over the two hellos, and
 * what each refuses; the pairing code with its proof; the safety number,
 * the same on both sides.
 *
 * The directory for the identity's file comes as the argument.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_buf.h"
#include "hc_handshake.h"
#include "hc_hlc.h"
#include "hc_identity.h"
#include "hc_seal.h"
#include "hc_sync.h"

#define MS 1797500000000ull

static int failures;

static void fail(const char *what, const char *why)
{
	failures++;
	(void)printf("FAIL %s: %s\n", what, why);
}

static void expect(bool ok, const char *what, const char *why)
{
	if(!ok) {
		fail(what, why);
	}
}

static void test_identity(const char *dir)
{
	hc_identity a, b;
	char text[HC_IDENTITY_PK_TEXT], path[600], pay[256];
	unsigned char pk[HC_IDENTITY_PK];
	hc_arena arena;
	hc_event_head head, back;
	hc_hlc hlc = { 0, 0 };
	hc_buf ev;

	(void)snprintf(path, sizeof(path), "%s/identity-test", dir);
	(void)remove(path);
	expect(hc_identity_create(&a, MS), "hc_identity_create", "refused");
	hc_identity_public_text(&a, text);
	expect(strlen(text) == HC_IDENTITY_PK_TEXT - 1u && text[43] == '=',
		"the public key's text", "not 44 characters of base64");
	expect(hc_identity_public_bytes(text, pk) && memcmp(pk, a.pk, HC_IDENTITY_PK) == 0,
		"hc_identity_public_bytes", "not the key the text encodes");

	/* the device's own record of the directory carries it, and passes the check */
	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", a.dev);
	head.seq = 1;
	hc_hlc_now(&hlc, MS, head.hlc);
	(void)snprintf(head.type, sizeof(head.type), "device.upsert");
	head.version = 1;
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\"}", a.dev, text);
	head.payload = pay;
	head.payload_len = strlen(pay);
	(void)hc_buf_init(&ev, 1024u);
	expect(hc_event_sign(&head, &a), "hc_event_sign", "refused");
	expect(hc_event_build(&ev, &head), "hc_event_build", "refused");
	(void)hc_arena_init(&arena, 8192u, 1024u * 1024u);
	expect(hc_event_check(ev.data, ev.len, &arena, &back), "device.upsert",
		"the device's own record does not pass the check");
	expect(hc_event_verify(&back, a.pk), "hc_event_verify",
		"the device's own record does not verify under its key");
	hc_arena_free(&arena);
	hc_buf_free(&ev);

	text[0] = '!';
	expect(!hc_identity_public_bytes(text, pk), "hc_identity_public_bytes",
		"took a text that is no key");

	expect(hc_identity_save(&a, path), "hc_identity_save", "not written");
	expect(hc_identity_load(&b, path) && strcmp(a.dev, b.dev) == 0
		&& memcmp(a.pk, b.pk, HC_IDENTITY_PK) == 0
		&& memcmp(a.sk, b.sk, HC_IDENTITY_SK) == 0, "hc_identity_load",
		"not the same identity back");
	(void)remove(path);
	expect(!hc_identity_load(&b, path), "hc_identity_load", "read a file that is not there");
}

/* A hello the other side sent, read back into its fields. */
static void read_hello(hc_buf *hello, hc_hello *out)
{
	hc_arena arena;

	(void)hc_arena_init(&arena, 8192u, 1024u * 1024u);
	expect(hc_handshake_read(hello->data, hello->len, &arena, out), "hc_handshake_read",
		"refused a hello of ours");
	hc_arena_free(&arena);
}

static void test_handshake(void)
{
	hc_identity a, b, c;
	hc_hello ha, hb, bad;
	hc_buf hello_a, hello_b, sig_b, sig_a;
	hc_arena arena;
	unsigned char cert_a[HC_HANDSHAKE_HASH], cert_b[HC_HANDSHAKE_HASH];
	char code[HC_PAIR_CODE_DIGITS + 1u];
	char safety_a[HC_SAFETY_TEXT + 1u], safety_b[HC_SAFETY_TEXT + 1u];
	char other[HC_SAFETY_TEXT + 1u], changed[128];

	expect(hc_identity_create(&a, MS) && hc_identity_create(&b, MS + 1u)
		&& hc_identity_create(&c, MS + 2u), "hc_identity_create", "refused");
	(void)hc_buf_init(&hello_a, 1024u);
	(void)hc_buf_init(&hello_b, 1024u);
	(void)hc_buf_init(&sig_b, 256u);
	(void)hc_buf_init(&sig_a, 256u);
	memset(cert_a, 0x11, sizeof(cert_a));
	memset(cert_b, 0x22, sizeof(cert_b));

	/* a session: the initiator's hello, the responder's with its signature,
	 * the initiator's signature; each checked against the other's key */
	expect(hc_handshake_hello(&hello_a, &a, cert_a, MS, NULL), "the initiator's hello", "refused");
	expect(hc_handshake_hello(&hello_b, &b, cert_b, MS + 1000u, NULL), "the responder's hello", "refused");
	read_hello(&hello_a, &ha);
	read_hello(&hello_b, &hb);
	expect(!ha.pair && !hb.pair, "a hello", "asks to pair unasked");
	expect(hc_handshake_sign(&sig_b, &b, &ha, &hb), "the responder's signature", "refused");
	expect(hc_handshake_sign(&sig_a, &a, &ha, &hb), "the initiator's signature", "refused");
	(void)hc_arena_init(&arena, 8192u, 1024u * 1024u);
	expect(hc_handshake_verify(sig_b.data, sig_b.len, &arena, b.pk, &ha, &hb),
		"the responder's signature", "not verified with its key");
	expect(hc_handshake_verify(sig_a.data, sig_a.len, &arena, a.pk, &ha, &hb),
		"the initiator's signature", "not verified with its key");
	/* the key of another device: refused */
	expect(!hc_handshake_verify(sig_b.data, sig_b.len, &arena, c.pk, &ha, &hb),
		"a signature under another key", "verified");
	/* a hello changed on the way — another nonce, another certificate — and
	 * the signature no longer holds */
	memcpy(&bad, &hb, sizeof(bad));
	bad.nonce[0] ^= 1u;
	expect(!hc_handshake_verify(sig_b.data, sig_b.len, &arena, b.pk, &ha, &bad),
		"a hello with another nonce", "verified");
	memcpy(&bad, &hb, sizeof(bad));
	bad.cert[0] ^= 1u;
	expect(!hc_handshake_verify(sig_b.data, sig_b.len, &arena, b.pk, &ha, &bad),
		"a hello with another certificate hash", "verified");
	memcpy(&bad, &hb, sizeof(bad));
	bad.unix_ms += 1u;
	expect(!hc_handshake_verify(sig_b.data, sig_b.len, &arena, b.pk, &ha, &bad),
		"a hello with another wall clock", "verified");
	/* the hellos the other way round: another transcript */
	expect(!hc_handshake_verify(sig_b.data, sig_b.len, &arena, b.pk, &hb, &ha),
		"the hellos swapped", "verified");
	/* a signature with one character changed: {"sig":"X… — the ninth byte */
	memcpy(changed, sig_b.data, sig_b.len);
	changed[sig_b.len] = '\0';
	changed[8] = (changed[8] == 'A') ? 'B' : 'A';
	expect(!hc_handshake_verify(changed, sig_b.len, &arena, b.pk, &ha, &hb),
		"a signature changed", "verified");
	expect(!hc_handshake_verify("{\"sig\":\"!\"}", 12u, &arena, b.pk, &ha, &hb),
		"a signature that is no text of ours", "verified");
	hc_arena_free(&arena);

	/* the pairing code and its proof */
	expect(hc_pair_code(code) && strlen(code) == HC_PAIR_CODE_DIGITS
		&& code[0] >= '1', "hc_pair_code", "not six digits, none leading");
	expect(hc_handshake_hello(&hello_a, &a, cert_a, MS + 2000u, code), "a request to pair", "refused");
	read_hello(&hello_a, &ha);
	expect(ha.pair, "a request to pair", "does not ask to pair");
	expect(hc_pair_proof_ok(code, &ha), "the pairing proof", "refused the right code");
	(void)snprintf(other, sizeof(other), "%06u", (unsigned)((atoi(code) + 1u) % 1000000u));
	expect(!hc_pair_proof_ok(other, &ha), "the pairing proof", "took a wrong code");
	expect(!hc_pair_proof_ok(code, &hb), "the pairing proof", "a hello that does not pair proved one");

	/* the safety number: the same on both sides, in either order, and of
	 * no other pair */
	hc_safety_number(a.pk, b.pk, safety_a);
	hc_safety_number(b.pk, a.pk, safety_b);
	hc_safety_number(a.pk, c.pk, other);
	expect(strcmp(safety_a, safety_b) == 0 && strcmp(safety_a, other) != 0,
		"the safety number", "not the same on both sides, or the same for another pair");
	expect(strlen(safety_a) == HC_SAFETY_TEXT && safety_a[5] == ' ' && safety_a[70] != ' '
		&& safety_a[4] >= '0' && safety_a[4] <= '9', "the safety number",
		"not twelve groups of five digits");
	(void)printf("pair: a safety number reads %s\n", safety_a);

	hc_buf_free(&hello_a);
	hc_buf_free(&hello_b);
	hc_buf_free(&sig_b);
	hc_buf_free(&sig_a);
}

int main(int argc, char *argv[])
{
	if(argc != 2) {
		(void)fprintf(stderr, "usage: test_pair <dir>\n");
		return 2;
	}
	if(!hc_seal_init()) {
		(void)printf("FAIL hc_seal_init: libsodium did not initialise\n");
		return 1;
	}
	test_identity(argv[1]);
	test_handshake();
	if(failures == 0) {
		(void)printf("pair: identity, handshake, pairing code, safety number — all pass\n");
		return 0;
	}
	(void)printf("pair: %d failure(s)\n", failures);
	return 1;
}
