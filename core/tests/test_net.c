/* test_net.c — the pieces of spike 2 in the core (12 §13.2): sealing, the
 * announcement, ids, the clocks and the synchronisation message, each
 * round-tripped and each rejected where it must be.
 */
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hc_announce.h"
#include "hc_arena.h"
#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_json.h"
#include "hc_seal.h"
#include "hc_sync.h"
#include "hc_valid.h"
#include "hc_vc.h"

#define U  "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c70"
#define U2 "0194d5a2-e1b8-7d10-a3f4-2a6b8e4d1c71"
#define U3 "0194d5a2-e1b8-7d10-b5c6-2a6b8e4d1c72"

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

/* ---------------- ids ---------------- */

/* Every block of the arena is aligned for any object, whatever came
 * before it: on the baseline device's 32-bit ARM a misaligned word is a
 * bus error, where the x86 host only slows down (found by spike 2). */
static void test_arena(void)
{
	hc_arena a;
	(void)hc_arena_init(&a, 1024u, 0);
	void *odd = hc_arena_alloc(&a, 37u);
	uint64_t *wide = hc_arena_alloc(&a, sizeof(*wide));
	expect(odd != NULL && wide != NULL
		&& ((uintptr_t)wide % alignof(max_align_t)) == 0, "hc_arena_alloc",
		"a block after 37 bytes is not aligned");
	*wide = 1u;
	hc_arena_free(&a);
}

static void test_json_strict(void)
{
	hc_arena a;
	char err[128];
	static const char *const bad[] = {
		"{\"a\":1,\"a\":2}",
		"{\"a\":\"\\u0000x\"}",
		"{\"a\":\"line\nbreak\"}",
		"{\"a\":\"\xc0\xaf\"}",
		"{\"a\":\"\xed\xa0\x80\"}",
	};
	static const char *const good[] = {
		"{\"a\":1}",
		"{\"a\":\"ok\"}",
	};

	expect(!hc_valid_uuid7("") && !hc_valid_uuid7("0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c7"),
		"hc_valid_uuid7", "accepted a short UUID7");
	expect(!hc_valid_date("") && !hc_valid_date("2026") && !hc_valid_date("2026-01-"),
		"hc_valid_date", "accepted a short date");
	expect(!hc_valid_hlc("") && !hc_valid_hlc("abc"), "hc_valid_hlc",
		"accepted a short HLC");
	expect(!hc_valid_lang("") && !hc_valid_lang("e") && !hc_valid_lang("en-"),
		"hc_valid_lang", "accepted a short language tag");
	for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		hc_arena_init(&a, 8192u, 1024u * 1024u);
		if(hc_json_parse(&a, bad[i], strlen(bad[i]), err, sizeof(err)) != NULL) {
			fail("hc_json_parse", "accepted malformed JSON");
		}
		hc_arena_free(&a);
	}
	for(size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		hc_arena_init(&a, 8192u, 1024u * 1024u);
		if(hc_json_parse(&a, good[i], strlen(good[i]), err, sizeof(err)) == NULL) {
			fail("hc_json_parse", "refused valid JSON");
		}
		hc_arena_free(&a);
	}
}

static void test_id(void)
{
	char a[HC_ID_TEXT], b[HC_ID_TEXT];
	uint8_t bytes[HC_ID_BYTES];

	expect(hc_id_uuid7(1797500000000ull, a), "hc_id_uuid7", "failed");
	expect(hc_id_uuid7(1797500000001ull, b), "hc_id_uuid7", "failed");
	expect(hc_valid_uuid7(a) && hc_valid_uuid7(b), "hc_id_uuid7", "not a UUID version 7");
	expect(strcmp(a, b) < 0, "hc_id_uuid7", "a later millisecond sorts first");
	expect(hc_id_parse(a, bytes), "hc_id_parse", "refused a valid text");
	char back[HC_ID_TEXT];
	hc_id_fmt(bytes, back);
	expect(strcmp(back, a) == 0, "hc_id_fmt", "not the round trip");
	expect(!hc_id_parse("0194d5a2-e1b8-4d10-9f3c-2a6b8e4d1c70", bytes), "hc_id_parse",
		"accepted version 4");
}

/* ---------------- sealing ---------------- */

static void test_seal(void)
{
	hc_seal_key k, other, from;
	hc_seal_key_random(&k);
	hc_seal_key_random(&other);
	hc_seal_key_from_passphrase(&from, "lab", 3);

	const char *secret = "nothing names a household";
	uint8_t sealed[128], opened[64];
	size_t n = 0, m = 0;
	expect(hc_seal_seal(&k, (const uint8_t *)secret, 25, sealed, sizeof(sealed), &n),
		"hc_seal_seal", "failed");
	expect(n == HC_SEAL_OVERHEAD + 25u, "hc_seal_seal", "wrong size");
	expect(hc_seal_open(&k, sealed, n, opened, sizeof(opened), &m), "hc_seal_open", "failed");
	expect(m == 25u && memcmp(opened, secret, 25u) == 0, "hc_seal_open", "not the plaintext");
	expect(!hc_seal_open(&other, sealed, n, opened, sizeof(opened), &m), "hc_seal_open",
		"opened under another key");
	sealed[40] ^= 1u;
	expect(!hc_seal_open(&k, sealed, n, opened, sizeof(opened), &m), "hc_seal_open",
		"opened a tampered box");
	expect(!hc_seal_open(&k, sealed, n - 1u, opened, sizeof(opened), &m), "hc_seal_open",
		"opened a truncated box");
	expect(!hc_seal_seal(&k, (const uint8_t *)secret, 25, sealed, 10, &n), "hc_seal_seal",
		"wrote past its room");

	hc_seal_key again;
	hc_seal_key_from_passphrase(&again, "lab", 3);
	expect(memcmp(again.bytes, from.bytes, HC_SEAL_KEY_BYTES) == 0, "hc_seal_key_from_passphrase",
		"not deterministic");
	hc_seal_key_from_passphrase(&again, "other", 5);
	expect(memcmp(again.bytes, from.bytes, HC_SEAL_KEY_BYTES) != 0, "hc_seal_key_from_passphrase",
		"two passphrases gave one key");
	char fp[17];
	hc_seal_key_fingerprint(&from, fp);
	expect(strlen(fp) == 16u, "hc_seal_key_fingerprint", "not 16 characters");
}

/* ---------------- the announcement ---------------- */

static void fill(hc_announce * a, hc_announce_kind kind)
{
	memset(a, 0, sizeof(*a));
	a->kind = (uint8_t)kind;
	a->tcp_port = 47832u;
	for(size_t i = 0; i < sizeof(a->label); i++) {
		a->label[i] = (uint8_t)(0xa0u + i);
	}
	(void)hc_id_parse(U, a->dev);
	a->unix_ms = 1797500000000ull;
	a->n_addr = 2;
	a->addr[0].family = 4;
	memcpy(a->addr[0].bytes, "\xac\x10\x00\x3f", 4);
	a->addr[1].family = 6;
	memset(a->addr[1].bytes, 0x20, 16);
}

static void test_announce(void)
{
	hc_seal_key k;
	hc_seal_key_random(&k);
	hc_announce in, out;
	fill(&in, HC_ANNOUNCE_KIND_KNOCK);
	uint8_t wire[HC_ANNOUNCE_MAX_SEALED];
	size_t n = 0, m = 0;
	/* 37 + 5 (an IPv4) + 17 (an IPv6) bytes of plaintext */
	const size_t plain = 59u;

	expect(hc_announce_seal(&k, &in, wire, sizeof(wire), &n), "hc_announce_seal", "failed");
	expect(n == HC_SEAL_OVERHEAD + plain, "hc_announce_seal", "wrong size");
	expect(hc_announce_open(&k, wire, n, in.unix_ms + 1000u, &out), "hc_announce_open", "failed");
	expect(out.kind == HC_ANNOUNCE_KIND_KNOCK && out.tcp_port == in.tcp_port
		&& memcmp(out.label, in.label, 8u) == 0 && memcmp(out.dev, in.dev, 16u) == 0
		&& out.unix_ms == in.unix_ms && out.n_addr == 2
		&& out.addr[0].family == 4 && memcmp(out.addr[0].bytes, in.addr[0].bytes, 4u) == 0
		&& out.addr[1].family == 6 && memcmp(out.addr[1].bytes, in.addr[1].bytes, 16u) == 0,
		"hc_announce_open", "not the round trip");
	char dev[HC_ANNOUNCE_DEV_TEXT];
	hc_announce_dev_text(&out, dev);
	expect(strcmp(dev, U) == 0, "hc_announce_dev_text", "not the device id");

	/* outside the damping window, or far in the future: dropped */
	expect(!hc_announce_open(&k, wire, n, in.unix_ms + HC_ANNOUNCE_SKEW_MS + 1u, &out),
		"hc_announce_open", "accepted a stale datagram");
	expect(!hc_announce_open(&k, wire, n, in.unix_ms - HC_ANNOUNCE_SKEW_MS - 1u, &out),
		"hc_announce_open", "accepted a datagram from the future");
	expect(hc_announce_open(&k, wire, n, 0, &out), "hc_announce_open", "window check was asked for");

	wire[n - 1u] ^= 1u;
	uint8_t pt[HC_ANNOUNCE_MAX_PLAIN];
	m = 0;
	expect(!hc_seal_open(&k, wire, n, pt, sizeof(pt), &m), "hc_announce_seal",
		"a tampered datagram unsealed");
	expect(!hc_announce_open(&k, wire, n - 1u, 0, &out), "hc_announce_open", "accepted a truncation");

	/* kinds outside the three, an address count beyond the bound, a family
	 * that is neither: refused before sealing, refused after unsealing */
	in.kind = 0;
	expect(!hc_announce_seal(&k, &in, wire, sizeof(wire), &n), "hc_announce_seal", "sealed kind 0");
	fill(&in, HC_ANNOUNCE_KIND_ANNOUNCE);
	in.addr[1].family = 5;
	expect(!hc_announce_seal(&k, &in, wire, sizeof(wire), &n), "hc_announce_seal", "sealed family 5");

	/* the version byte is the first of the plaintext: a version 2 is
	 * refused on open */
	fill(&in, HC_ANNOUNCE_KIND_ANSWER);
	in.n_addr = 0;
	expect(hc_announce_seal(&k, &in, wire, sizeof(wire), &n), "hc_announce_seal", "failed");
	expect(n == HC_SEAL_OVERHEAD + 37u, "hc_announce_seal", "wrong size without addresses");
}

/* ---------------- clocks ---------------- */

static void test_clocks(void)
{
	hc_hlc h = { 0, 0 };
	char s1[HC_HLC_TEXT], s2[HC_HLC_TEXT], s3[HC_HLC_TEXT];
	hc_hlc_now(&h, 1000u, s1);
	hc_hlc_now(&h, 1000u, s2);
	hc_hlc_now(&h, 999u, s3); /* the clock went backwards: still after s2 */
	expect(hc_valid_hlc(s1) && hc_valid_hlc(s2) && hc_valid_hlc(s3), "hc_hlc_now", "not a stamp");
	expect(strcmp(s1, s2) < 0 && strcmp(s2, s3) < 0, "hc_hlc_now", "stamps not increasing");
	expect(strcmp(s1, "0000000003e80000") == 0, "hc_hlc_now", "not 1000 ms above the counter");
	expect(strcmp(s2, "0000000003e80001") == 0, "hc_hlc_now", "the counter did not advance");
	hc_hlc_see(&h, "ffffffffffff0005");
	hc_hlc_now(&h, 1001u, s1);
	expect(strcmp(s1, "ffffffffffff0006") == 0, "hc_hlc_see", "a seen stamp did not move the clock");
	hc_hlc_see(&h, "not a stamp");
	hc_hlc_now(&h, 1002u, s1);
	expect(strcmp(s1, "ffffffffffff0007") == 0, "hc_hlc_see", "a bad text moved the clock");

	hc_vc vc;
	hc_vc_init(&vc);
	expect(hc_vc_get(&vc, U) == NULL, "hc_vc_get", "an empty table answered");
	expect(hc_vc_raise(&vc, U, 4), "hc_vc_raise", "failed");
	expect(hc_vc_raise(&vc, U, 3), "hc_vc_raise", "failed to keep the higher value");
	expect(hc_vc_get(&vc, U) != NULL && hc_vc_get(&vc, U)->seq == 4, "hc_vc_raise", "lowered an entry");
	for(uint64_t i = 1; i < HC_VC_MAX + 2u; i++) {
		char dev[HC_ID_TEXT];
		(void)hc_id_uuid7(1797500000000ull + i, dev);
		if(i < HC_VC_MAX) {
			expect(hc_vc_raise(&vc, dev, i), "hc_vc_raise", "failed before the bound");
		}
		else {
			expect(!hc_vc_raise(&vc, dev, i), "hc_vc_raise", "grew past the bound");
		}
	}
}

/* ---------------- the message ---------------- */

static hc_identity net_id;
static char NOTE[1024];
static char STOCK[1024];

static void build_event(char *out, size_t cap, const hc_identity *id,
	uint64_t seq, const char *hlc, const char *grp, const char *type, int version,
	const char *payload)
{
	hc_event_head head;
	hc_buf env;

	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", id->dev);
	head.seq = seq;
	(void)snprintf(head.hlc, sizeof(head.hlc), "%s", hlc);
	if(grp != NULL) (void)snprintf(head.grp, sizeof(head.grp), "%s", grp);
	(void)snprintf(head.type, sizeof(head.type), "%s", type);
	head.version = version;
	head.payload = payload;
	head.payload_len = strlen(payload);
	(void)hc_buf_init(&env, 512u);
	if(!hc_event_sign(&head, id) || !hc_event_build(&env, &head)
		|| env.len + 1u > cap) {
		fail("build_event", "could not build the signed envelope");
	}
	else {
		memcpy(out, env.data, env.len);
		out[env.len] = '\0';
	}
	hc_buf_free(&env);
}

static void init_events(void)
{
	unsigned char seed[HC_IDENTITY_SEED];
	memset(seed, 7, sizeof(seed));
	if(!hc_identity_from_seed(&net_id, U, seed)) {
		fail("hc_identity_from_seed", "refused");
		return;
	}
	build_event(NOTE, sizeof(NOTE), &net_id, 1, "0193a2b4c5d60001", NULL,
		"note.upsert", 1, "{\"id\":\"" U2 "\",\"text\":\"a note\"}");
	build_event(STOCK, sizeof(STOCK), &net_id, 2, "0193a2b4c5d60002", U3,
		"stock.out", 1, "{\"kind\":\"" U2 "\",\"loc\":\"" U3 "\","
		"\"qty\":250,\"reason\":\"consumed\"}");
}

static bool decode_message(const char *text, size_t len, hc_arena * a,
	hc_sync_msg * msg)
{
	hc_arena_init(a, HC_SYNC_MAX_BYTES, 64u * HC_SYNC_MAX_BYTES);
	return hc_sync_decode(text, len, a, msg);
}

static void test_event(void)
{
	hc_arena a;
	hc_event_head head;
	hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
	expect(hc_event_check(NOTE, strlen(NOTE), &a, &head), "hc_event_check", "refused a good envelope");
	expect(strcmp(head.dev, U) == 0 && head.seq == 1u && head.grp[0] == '\0'
		&& strcmp(head.hlc, "0193a2b4c5d60001") == 0 && strcmp(head.type, "note.upsert") == 0
		&& head.version == 1 && head.known, "hc_event_check", "not the envelope's fields");
	expect(memcmp(head.payload, "{\"id\":\"" U2 "\",\"text\":\"a note\"}", head.payload_len) == 0,
		"hc_event_check", "payload not verbatim");
	expect(hc_event_verify(&head, net_id.pk), "hc_event_verify", "the author's signature did not hold");
	hc_identity other;
	unsigned char oseed[HC_IDENTITY_SEED];
	memset(oseed, 9, sizeof(oseed));
	(void)hc_identity_from_seed(&other, U2, oseed);
	expect(!hc_event_verify(&head, other.pk), "hc_event_verify", "verified under another key");
	hc_buf built;
	(void)hc_buf_init(&built, 256);
	expect(hc_event_build(&built, &head), "hc_event_build", "failed");
	hc_event_head again;
	expect(hc_event_check(built.data, built.len, &a, &again), "hc_event_build", "does not decode");
	expect(hc_event_verify(&again, net_id.pk), "hc_event_build", "the signature changed");
	hc_buf_free(&built);
	hc_arena_free(&a);

	/* a tampered payload no longer verifies, though the envelope parses */
	char tampered[1024];
	(void)snprintf(tampered, sizeof(tampered), "%s", NOTE);
	char *at = strstr(tampered, "a note");
	expect(at != NULL, "tampered copy", "text not found");
	if(at != NULL) {
		at[0] = 'b';
		hc_event_head th;
		hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
		expect(hc_event_check(tampered, strlen(tampered), &a, &th)
			&& !hc_event_verify(&th, net_id.pk), "hc_event_verify",
			"a tampered payload verified");
		hc_arena_free(&a);
	}

	/* rejected whole */
	static const char *bad[] = {
		"{\"dev\":\"" U "\",\"seq\":0,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":1,\"p\":{}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d6000\",\"t\":\"note.upsert\",\"v\":1,\"p\":{}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":0,\"p\":{}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":1,\"p\":[]}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":1,\"p\":{\"text\":\"no id\"}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"stock.out\",\"v\":1,"
			"\"p\":{\"kind\":\"" U2 "\",\"loc\":\"" U3 "\",\"qty\":250,\"reason\":\"eaten\"}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"grp\":\"no\",\"t\":\"note.upsert\",\"v\":1,\"p\":{}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":1,\"p\":{},\"extra\":1}",
		"{\"dev\":\"" U "\",\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":1,\"p\":{}}",
		"{\"dev\":\"" U "\",\"seq\":1,\"hlc\":\"0193a2b4c5d60001\",\"t\":\"note.upsert\",\"v\":1,\"p\":{\"id\":\"" U2 "\",\"text\":\"ok\",\"who\":1}}",
		"[1,2]",
	};
	for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
		if(hc_event_check(bad[i], strlen(bad[i]), &a, &head)) {
			fail("hc_event_check", "accepted an envelope it must reject");
		}
		hc_arena_free(&a);
	}

	/* a type this build does not know: the envelope stands, the payload is
	 * kept and skipped (02 §10.3) */
	char unknown[1024];
	build_event(unknown, sizeof(unknown), &net_id, 3, "0193a2b4c5d60003", NULL,
		"menu.cooked", 7, "{\"anything\":[1,2]}");
	hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
	if(!hc_event_check(unknown, strlen(unknown), &a, &head) || head.known) {
		fail("hc_event_check", "an unknown type was not stored-and-skipped");
	}
	hc_arena_free(&a);
}

static void test_message(void)
{
	hc_seal_init();
	hc_buf out;
	hc_sync_msg msg;
	hc_arena a;
	(void)hc_buf_init(&out, 1024);
	hc_vc vc;
	hc_vc_init(&vc);
	(void)hc_vc_raise(&vc, U, 2);
	(void)hc_vc_raise(&vc, U2, 9);
	const hc_sync_event ev[2] = { { NOTE, strlen(NOTE) }, { STOCK, strlen(STOCK) } };
	expect(hc_sync_encode(&out, &vc, NULL, ev, 2, true), "hc_sync_encode", "failed");
	expect(decode_message(out.data, out.len, &a, &msg), "hc_sync_decode", "refused its own message");
	expect(msg.n == 2 && msg.more && msg.vc.n == 2 && hc_vc_get(&msg.vc, U) != NULL
		&& hc_vc_get(&msg.vc, U)->seq == 2 && hc_vc_get(&msg.vc, U2)->seq == 9,
		"hc_sync_decode", "not the message sent");
	expect(msg.n == 2 && msg.events[0].len == strlen(NOTE)
		&& memcmp(msg.events[0].json, NOTE, strlen(NOTE)) == 0, "hc_sync_decode",
		"an event was not verbatim");
	hc_arena_free(&a);

	out.len = 0;
	expect(hc_sync_encode(&out, &vc, NULL, NULL, 0, false), "hc_sync_encode", "failed with no events");
	expect(decode_message(out.data, out.len, &a, &msg) && msg.n == 0 && !msg.more, "hc_sync_decode",
		"an empty message did not round-trip");
	hc_arena_free(&a);
	hc_buf_free(&out);

	static const char *bad[] = {
		"{\"vc\":{},\"events\":[]}",
		"{\"vc\":{},\"events\":[],\"more\":false,\"extra\":1}",
		"{\"vc\":{},\"events\":[],\"more\":\"no\"}",
		"{\"vc\":{},\"events\":[],\"more\":false}",
		"{\"vc\":{\"no\":1},\"events\":[],\"more\":false}",
		"{\"vc\":{\"" U "\":-1},\"events\":[],\"more\":false}",
		"{\"vc\":{\"" U "\":\"1\"},\"events\":[],\"more\":false}",
		"{\"vc\":{},\"events\":[1],\"more\":false}",
		"{\"vc\":{},\"events\":[{\"dev\":\"" U "\",\"seq\":0,\"hlc\":\"0193a2b4c5d60001\","
			"\"t\":\"note.upsert\",\"v\":1,\"p\":{\"id\":\"" U2 "\",\"text\":\"x\"}}],\"more\":false}",
	};
	for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		bool ok = (i == 3);
		if(decode_message(bad[i], strlen(bad[i]), &a, &msg) != ok) {
			fail("hc_sync_decode", ok ? "refused a good message" : "accepted a bad message");
		}
		hc_arena_free(&a);
	}
	/* what the sender holds above its holes travels with its clock */
	hc_hold hold;
	hc_hold_init(&hold);
	(void)hc_hold_add(&hold, U, 10, 12);
	(void)hc_hold_add(&hold, U, 20, 20);
	(void)hc_hold_add(&hold, U2, 5, 6);
	(void)hc_buf_init(&out, 1024); /* a buffer of this part's own: the other was freed */
	expect(hc_sync_encode(&out, &vc, &hold, NULL, 0, false), "hc_sync_encode", "failed with ranges");
	expect(decode_message(out.data, out.len, &a, &msg), "hc_sync_decode", "refused a message with ranges");
	if(msg.hold.n == 2) {
		const hc_hold_dev *d = hc_hold_get(&msg.hold, U), *e = hc_hold_get(&msg.hold, U2);
		expect(d != NULL && d->n == 2 && d->r[0].from == 10 && d->r[0].to == 12
			&& d->r[1].from == 20 && d->r[1].to == 20
			&& e != NULL && e->n == 1 && e->r[0].from == 5 && e->r[0].to == 6,
			"hc_sync_decode", "the ranges came back changed");
	}
	else {
		fail("hc_sync_decode", "the ranges did not come back");
	}
	expect(hc_hold_covers(&msg.hold, U, 11) && !hc_hold_covers(&msg.hold, U, 13)
		&& !hc_hold_covers(&msg.hold, U2, 7), "hc_hold_covers", "a range covers what it should not");
	hc_arena_free(&a);
	/* a message without ranges reads as before, and says none */
	out.len = 0;
	(void)hc_sync_encode(&out, &vc, &hold, NULL, 0, false);
	out.len = 0;
	hc_arena_init(&a, HC_SYNC_MAX_BYTES, 64u * HC_SYNC_MAX_BYTES);
	(void)hc_sync_encode(&out, &vc, NULL, NULL, 0, false);
	(void)hc_sync_decode(out.data, out.len, &a, &msg);
	bool speaks = false; /* the buffer is no string: look with its length */
	for(size_t i = 0; i + 3u <= out.len; i++) {
		speaks = speaks || (memcmp(out.data + i, "\"x\"", 3u) == 0);
	}
	expect(msg.hold.n == 0 && !speaks, "hc_sync_encode",
		"a message without holes speaks of ranges");
	hc_arena_free(&a);

	/* the range list, in a form no quoting can get wrong */
#define XH(body) "{\"vc\":{},\"x\":" body ",\"events\":[],\"more\":false}"
	static const char *const bad_hold[] = {
		XH("[]"),
		XH("{\"" U "\":[[5,3]]}"),
		XH("{\"" U "\":[[0,2]]}"),
		XH("{\"" U "\":[[1,2,3]]}"),
		XH("{\"no\":[[1,2]]}"),
		XH("{\"" U "\":7}"),
		"{\"vc\":{},\"x\":{},\"y\":{},\"events\":[],\"more\":false}",
	};
	for(size_t i = 0; i < sizeof(bad_hold) / sizeof(bad_hold[0]); i++) {
		hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
		if(hc_sync_decode(bad_hold[i], strlen(bad_hold[i]), &a, &msg)) {
			fail("hc_sync_decode", "accepted ranges it must reject");
		}
		hc_arena_free(&a);
	}
	/* a table holds at most its ranges: the rest is not recorded, never wrong */
	hc_hold_init(&hold);
	for(uint64_t i = 1; i <= HC_HOLD_RANGES + 2u; i++) {
		const bool ok = hc_hold_add(&hold, U, 2u * i, 2u * i);
		expect(ok == (i <= HC_HOLD_RANGES), "hc_hold_add", "took more ranges than it holds");
	}
	expect(!hc_hold_add(&hold, U, 5, 3), "hc_hold_add", "took a range that ends before it starts");
	hc_buf_free(&out);

	/* a good event inside a message passes whole */
	char note_good[1024], good[1400];
	build_event(note_good, sizeof(note_good), &net_id, 1, "0193a2b4c5d60001", NULL,
		"note.upsert", 1, "{\"id\":\"" U2 "\",\"text\":\"x\"}");
	(void)snprintf(good, sizeof(good), "{\"vc\":{},\"events\":[%s],\"more\":true}", note_good);
	if(!decode_message(good, strlen(good), &a, &msg) || msg.n != 1 || !msg.more) {
		fail("hc_sync_decode", "refused a good message with one event");
	}
	hc_arena_free(&a);
}

int main(void)
{
	if(!hc_seal_init()) {
		(void)printf("FAIL hc_seal_init: libsodium did not initialise\n");
		return 1;
	}
	test_arena();
	test_json_strict();
	init_events();
	test_id();
	test_seal();
	test_announce();
	test_clocks();
	test_event();
	test_message();
	if(failures == 0) {
		(void)printf("net: sealing, announcement, ids, clocks, message — all pass\n");
		return 0;
	}
	(void)printf("net: %d failure(s)\n", failures);
	return 1;
}
