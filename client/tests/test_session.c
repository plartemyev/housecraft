/* test_session.c — one synchronisation session between two stores over a
 * loopback connection (spike 3, 12 §13.3): what the net thread does when a
 * knock is answered, with the core's store on both sides.
 *
 *   - nothing to exchange: the session ends at once, both sides well;
 *   - one side holds a group of notes: the other takes them, and folds them;
 *   - both hold events: each takes the other's; a second session moves
 *     nothing, and the two logs read the same;
 *   - a log past the page budget travels in several messages, groups whole.
 *
 * All of it over TLS, behind the signed handshake (12 §7.6): a device in no
 * directory is refused; the pairing goes by the code and by the safety
 * number, the same on both screens; the household key reaches the device
 * that asked; a revoked device is refused. The two devices run in one
 * process, so both ends of the TLS channel hold the one TLS identity it
 * made; the directory is the stores' own.
 *
 *   test_session <dir>       the directory of that TLS identity
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sodium.h>
#include <unistd.h>

#include "hc_buf.h"
#include "hc_handshake.h"
#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_identity.h"
#include "hc_seal.h"
#include "hc_store.h"
#include "hc_sync.h"
#include "platform.h"
#include "session.h"
#include "tls.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define DEV_B "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cb0"
#define PORT 47832u
#define DEV_C "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cc0"

static int failures;

static void fail(const char *what, const char *why)
{
	failures++;
	(void)printf("FAIL %s: %s\n", what, why);
}

static void expect(bool ok, const char *what, const char *why)
{
	if(!ok) {
		failures++;
		(void)printf("FAIL %s: %s\n", what, why);
	}
}

static hc_store *a, *b;

/* Two devices of this test, their session parameters, and the answers their
 * "people" give to a safety number. Both run in one process, so both ends
 * of the TLS channel hold the one TLS identity the process made. */
static hc_identity id_a, id_b, id_c;
static hc_session_auth auth_a, auth_b;
static atomic_int answer_a, answer_b;
static hc_seal_key household, household_b;

/* count notes of one group, written to s. */
static size_t notes(hc_store *s, unsigned count)
{
	char grp[HC_ID_TEXT], id[HC_ID_TEXT], payload[256];
	(void)hc_id_uuid7(1797500000000ull, grp);
	size_t n = 0;
	for(unsigned i = 0; i < count; i++) {
		(void)hc_id_uuid7(1797500000000ull + i, id);
		(void)snprintf(payload, sizeof(payload),
			"{\"id\":\"%s\",\"text\":\"note %u of a group of %u\",\"entity\":null,\"entity_id\":null}",
			id, i, count);
		if(hc_store_emit(s, 1797500000000ull + i, grp, "note.upsert", 1, payload,
			strlen(payload))) {
			n++;
		}
	}
	return n;
}

static size_t count(hc_store *s, const char *sql)
{
	hc_buf out;
	char text[64] = "";
	size_t n = 0;

	(void)hc_buf_init(&out, 256u);
	if(hc_store_dump(s, sql, &out) && out.len < sizeof(text)) {
		memcpy(text, out.data, out.len);
		text[out.len] = '\0';
		(void)sscanf(text, "%zu", &n);
	}
	hc_buf_free(&out);
	return n;
}

typedef struct {
	int listen_fd;
	hc_sync_result res;
	bool ok;
} responder_t;

/* The listener's side of one session: one connection accepted, answered. */
static void *respond(void *arg)
{
	responder_t *r = arg;
	int fd = accept(r->listen_fd, NULL, NULL);
	if(fd < 0) {
		(void)printf("FAIL accept: cannot accept the connection\n");
		failures++;
		return NULL;
	}
	r->ok = session_responder(b, fd, &auth_b, &r->res);
	return NULL;
}

/* One session: b listens, a calls. */
static bool session(hc_sync_result *caller, hc_sync_result *listener)
{
	struct sockaddr_in sa;
	int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if(listen_fd < 0) {
		(void)printf("FAIL listen: no socket\n");
		failures++;
		return false;
	}
	int on = 1;
	(void)setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(PORT);
	sa.sin_addr.s_addr = htonl(0x7f000001u);
	if(bind(listen_fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(listen_fd, 4) != 0) {
		(void)printf("FAIL listen: port %u on the loopback is taken\n", PORT);
		failures++;
		(void)close(listen_fd);
		return false;
	}
	responder_t r;
	memset(&r, 0, sizeof(r));
	r.listen_fd = listen_fd;
	memset(caller, 0, sizeof(*caller));
	memset(listener, 0, sizeof(*listener));
	pthread_t thread;
	if(pthread_create(&thread, NULL, respond, &r) != 0) {
		(void)printf("FAIL listen: no thread\n");
		failures++;
		(void)close(listen_fd);
		return false;
	}
	hc_announce_addr loop;
	memset(&loop, 0, sizeof(loop));
	loop.family = 4u;
	loop.bytes[0] = 127u;
	loop.bytes[1] = 0u;
	loop.bytes[2] = 0u;
	loop.bytes[3] = 1u;
	const bool ok = session_initiator(a, PORT, &loop, 1, &auth_a, caller);
	(void)pthread_join(thread, NULL);
	(void)close(listen_fd);
	*listener = r.res;
	caller->ok = ok;
	listener->ok = r.ok;
	if(getenv("HC_TEST_DEBUG") != NULL) {
		(void)printf("  session: caller returned %d, in %zu out %zu %u ms; listener returned %d, in %zu out %zu %u ms\n",
			ok, caller->events_in, caller->events_out, caller->ms, r.ok,
			listener->events_in, listener->events_out, listener->ms);
	}
	return ok && r.ok;
}

/* The two logs and the two folds, as text. */
static bool same(hc_store *x, hc_store *y, const char *sql, const char *what)
{
	hc_buf p, q;
	bool equal = false;

	(void)hc_buf_init(&p, 1024u * 1024u);
	(void)hc_buf_init(&q, 1024u * 1024u);
	if(hc_store_dump(x, sql, &p) && hc_store_dump(y, sql, &q)) {
		equal = (p.len == q.len) && (memcmp(p.data, q.data, p.len) == 0);
	}
	hc_buf_free(&p);
	hc_buf_free(&q);
	expect(equal, what, "the two stores differ after a session");
	return equal;
}

static void stats(hc_store *s, size_t *events, size_t *own, size_t *failed)
{
	hc_store_stats st;
	hc_store_info(s, &st);
	*events = st.events;
	*own = st.own;
	*failed = st.failed;
}

/* A phone restored from an older bundle: it holds its device's events above
 * a hole and has lost those below it. Before the ranges travelled with the
 * clock, each side kept sending the other the events above the hole and the
 * session never ended — the baseline phone and its guest looped two
 * thousand rounds (2026-12-18). */
/* Each device's own record in the directory (its device.upsert, as the net
 * thread writes it at the first start). */
static void own_record(hc_store *s, const hc_identity *id)
{
	char text[HC_IDENTITY_PK_TEXT], payload[256];

	hc_identity_public_text(id, text);
	(void)snprintf(payload, sizeof(payload),
		"{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\"}", id->dev, text);
	(void)hc_store_emit(s, 1797400000000ull, "", "device.upsert", 1, payload, strlen(payload));
}

/* An event of a third device, put into s as a message would bring it. */
static void third_says(hc_store *s, const char *dev, uint64_t seq,
	const char *type, const char *payload)
{
	hc_event_head head;
	hc_hlc hlc = { 0, 0 };
	hc_buf env;
	hc_sync_event ev;

	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", DEV_C);
	head.seq = seq;
	hc_hlc_now(&hlc, 1797400000000ull + seq, head.hlc);
	(void)snprintf(head.type, sizeof(head.type), "%s", type);
	head.version = 1;
	head.payload = payload;
	head.payload_len = strlen(payload);
	(void)hc_buf_init(&env, 1024u);
	if(hc_event_sign(&head, &id_c) && hc_event_build(&env, &head)) {
		ev.json = env.data;
		ev.len = env.len;
		(void)hc_store_apply(s, &ev, 1);
	}
	hc_buf_free(&env);
	(void)dev;
}

static void store_identity(hc_store *s, const hc_identity *id)
{
	expect(hc_store_set_identity(s, id), "hc_store_set_identity", "refused");
	hc_identity *all[3] = { &id_a, &id_b, &id_c };
	for(size_t i = 0; i < 3u; i++) {
		char text[HC_IDENTITY_PK_TEXT];
		hc_identity_public_text(all[i], text);
		expect(hc_store_trust_device(s, all[i]->dev, text), "hc_store_trust_device",
			"refused");
	}
}

/* The offering side's person (b is the listener, so b offers): the answer
 * comes after the given delay. */
typedef struct {
	int match;
	useconds_t delay;
} confirm_t;

static void *confirm_later(void *arg)
{
	const confirm_t *c = arg;

	(void)usleep(c->delay);
	atomic_store_explicit(&answer_b, c->match ? 1 : 2, memory_order_release);
	return NULL;
}

/* A pairing: b offers — its code on its screen — and a asks with the code.
 * The asking side's answer is given beforehand, a shortcut of this test.
 * The offering side's answer comes after delay_us; a delay past the
 * ordinary I/O timeout checks that a pairing waits for the people (the
 * socket kept the 15 s timeout and refused the signature, 2026-12-20). */
static bool pair_after(int match, bool right_code, useconds_t delay_us,
	hc_sync_result *caller, hc_sync_result *listener)
{
	confirm_t arg;
	pthread_t person;
	bool ok;

	arg.match = match;
	arg.delay = delay_us;
	(void)hc_pair_code(auth_b.offer_code);
	(void)snprintf(auth_a.request_code, sizeof(auth_a.request_code), "%s", auth_b.offer_code);
	if(!right_code) {
		auth_a.request_code[5] = (auth_a.request_code[5] == '9') ? '0' : '9';
	}
	auth_b.safety[0] = '\0';
	auth_a.safety[0] = '\0';
	atomic_store_explicit(&answer_b, 0, memory_order_release);
	atomic_store_explicit(&answer_a, 1, memory_order_release);
	(void)pthread_create(&person, NULL, confirm_later, &arg);
	ok = session(caller, listener);
	(void)pthread_join(person, NULL);
	auth_a.request_code[0] = '\0';
	auth_b.offer_code[0] = '\0';
	return ok;
}

static bool pair(int match, bool right_code, hc_sync_result *caller, hc_sync_result *listener)
{
	return pair_after(match, right_code, 300000u, caller, listener);
}

/* The first pairing and what is refused around it: a device no directory
 * knows; a request without the right code; a number the people find
 * different; a device the directory holds as revoked (12 §7.6). */
static void test_pairing(void)
{
	hc_sync_result caller, listener;
	char text[HC_IDENTITY_PK_TEXT], payload[320], hlc[HC_HLC_TEXT];
	hc_hlc clock = { 0, 0 };
	hc_identity stranger;
	unsigned char seed[HC_IDENTITY_SEED];

	/* a device in no directory */
	randombytes_buf(seed, sizeof(seed));
	(void)hc_identity_from_seed(&stranger, DEV_C, seed);
	auth_a.id = &stranger;
	atomic_store_explicit(&answer_a, 1, memory_order_release);
	atomic_store_explicit(&answer_b, 1, memory_order_release);
	expect(!session(&caller, &listener), "a stranger", "a session with a device in no directory ran");
	expect(caller.refused && listener.refused, "a stranger", "not refused by the handshake");
	expect(strstr(listener.why, "no directory") != NULL, "a stranger", listener.why);
	(void)printf("session: a device in no directory: %s\n", listener.why);
	auth_a.id = &id_a;

	/* the wrong code; and a number found different on the offering side */
	expect(!pair(1, false, &caller, &listener), "a wrong code", "the pairing ran");
	expect(strstr(listener.why, "code") != NULL, "a wrong code", listener.why);
	(void)printf("session: a wrong code: %s\n", listener.why);
	expect(!pair(0, true, &caller, &listener), "a different number", "the pairing ran");
	expect(strstr(listener.why, "not confirmed") != NULL, "a different number", listener.why);
	(void)printf("session: a number not confirmed: %s\n", listener.why);

	/* the pairing itself, confirmed on the offering side after the
	 * ordinary 15 s I/O timeout */
	expect(pair_after(1, true, 16000000u, &caller, &listener), "the pairing",
		"the pairing session failed");
	expect(caller.paired && listener.paired, "the pairing", "not paired on both sides");
	expect(strcmp(auth_a.safety, auth_b.safety) == 0, "the safety number",
		"not the same on the two screens");
	(void)printf("session: paired; the safety number on both screens read %s\n", auth_a.safety);
	expect(count(a, "SELECT count(*) FROM device WHERE id = '" DEV_B "'") == 1
		&& count(b, "SELECT count(*) FROM device WHERE id = '" DEV_A "'") == 1,
		"the directory", "does not hold the paired device");
	/* the household key reached the asking side */
	expect(memcmp(household_b.bytes, household.bytes, HC_SEAL_KEY_BYTES) == 0,
		"the household key", "did not reach the device that asked to pair");

	/* a device the directory holds as revoked is refused, whatever its key;
	 * made whole again by a later event, it is answered again */
	hc_identity_public_text(&id_a, text);
	hc_hlc_now(&clock, 1797400001000ull, hlc);
	(void)snprintf(payload, sizeof(payload),
		"{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\",\"revoked_at\":\"%s\"}",
		DEV_A, text, hlc);
	third_says(b, DEV_A, 1u, "device.upsert", payload);
	expect(!session(&caller, &listener), "a revoked device", "the session ran");
	expect(listener.refused && strstr(listener.why, "revoked") != NULL, "a revoked device",
		listener.why);
	(void)printf("session: a revoked device: %s\n", listener.why);
	(void)snprintf(payload, sizeof(payload),
		"{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\",\"revoked_at\":null}",
		DEV_A, text);
	third_says(b, DEV_A, 2u, "device.upsert", payload);
	expect(session(&caller, &listener), "a device made whole again", "the session was refused");
	/* a soft-deleted device is out of the directory too */
	(void)snprintf(payload, sizeof(payload), "{\"id\":\"%s\"}", DEV_A);
	third_says(b, DEV_A, 3u, "device.delete", payload);
	expect(!session(&caller, &listener), "a deleted device", "the session ran");
	expect(listener.refused && strstr(listener.why, "no directory") != NULL,
		"a deleted device", listener.why);
	(void)printf("session: a deleted device: %s\n", listener.why);
	(void)snprintf(payload, sizeof(payload),
		"{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\"}", DEV_A, text);
	third_says(b, DEV_A, 4u, "device.upsert", payload);
	expect(session(&caller, &listener), "a deleted device restored", "the session was refused");

	/* one side restored from an old bundle knows the other, the other does
	 * not: both screens still show the same safety number and confirm */
	hc_store *old_b = b;
	char open_err[256] = "";
	b = NULL;
	if(!hc_store_open(&b, NULL, DEV_B, open_err, sizeof(open_err))) {
		fail("hc_store_open", open_err);
		return;
	}
	store_identity(b, &id_b);
	own_record(b, &id_b);
	expect(pair(1, true, &caller, &listener), "a pairing after a restore",
		"the pairing session failed");
	expect(caller.paired && listener.paired, "a pairing after a restore",
		"not paired on both sides");
	expect(auth_a.safety[0] != '\0' && strcmp(auth_a.safety, auth_b.safety) == 0,
		"a pairing after a restore", "the two screens did not show the same safety number");
	hc_store_close(old_b);
}

/* A phone restored from an older bundle: it holds its device's events above
 * a hole and has lost those below it. Before the ranges travelled with the
 * clock, each side kept sending the other the events above the hole and the
 * session never ended — the baseline phone and its guest looped two
 * thousand rounds (2026-12-18). */
static void test_restored(void)
{
	static const char LOG[] = "SELECT dev, seq, hlc, type, payload FROM event"
		" ORDER BY hlc, dev, seq";
	static hc_sync_event kept[8192]; /* everything but the nine hundred */
	hc_sync_event page[HC_SYNC_MAX_EVENTS];
	hc_event_head head;
	hc_arena ar;
	hc_vc taken;
	hc_sync_result caller, listener;
	hc_buf keep; /* the kept events' text, out of the pages' arena */
	size_t n, k = 0, total = 0;
	bool more = true;

	(void)hc_buf_init(&keep, 4u * 1024u * 1024u);

	/* the phone wrote a thousand, and its peer took them all */
	expect(notes(a, 1000u) == 1000u, "notes", "not written");
	expect(session(&caller, &listener), "session", "the first failed");
	expect(listener.events_in == 1000u, "the first session", "the peer did not take the thousand");
	/* the phone is restored from a bundle made at its 900th own event: it
	 * keeps its own events above that and loses the nine hundred below —
	 * and keeps everything of the other devices, as a bundle of the whole
	 * log would */
	hc_vc_init(&taken);
	for(uint32_t round = 0; more && round < 16u; round++) {
		n = hc_store_page(b, &taken, NULL, HC_SYNC_MAX_EVENTS, 1024u * 1024u, page, &more);
		for(size_t i = 0; i < n; i++) { /* an arena of its own for each, as the store does */
			(void)hc_arena_init(&ar, 8u * 1024u, 1024u * 1024u);
			if(hc_event_check(page[i].json, page[i].len, &ar, &head)) {
				total++;
				if(strcmp(head.dev, DEV_A) != 0 || head.seq > 900u) {
					if(k < 8192u) {
						kept[k].json = keep.data + keep.len;
						kept[k].len = page[i].len;
						k += (hc_buf_putb(&keep, page[i].json, page[i].len) ? 1u : 0u);
					}
				}
				(void)hc_vc_raise(&taken, head.dev, head.seq);
			}
			hc_arena_free(&ar);
		}
	}
	if(total == 0u || k != total - 900u) {
		(void)printf("  the old bundle: the pages hold %zu, kept %zu\n", total, k);
	}
	expect(k == total - 900u, "the old bundle", "not all but the phone's first nine hundred");
	hc_store_close(a);
	if(!hc_store_open(&a, NULL, DEV_A, NULL, 0)) {
		fail("hc_store_open", "refused");
		return;
	}
	store_identity(a, &id_a);
	const size_t read = hc_store_apply(a, kept, k);
	if(read != k) {
		(void)printf("  the restore: apply gave %zu of %zu: %s\n", read, k, hc_store_error(a));
	}
	expect(read == k, "the restore", "the bundle was not read");

	/* the session: the phone's first message says it holds its 901st up, so
	 * the peer sends the nine hundred it lacks and asks for nothing: the
	 * hundred above the hole are never sent, and the session ends */
	expect(session(&caller, &listener), "session", "a session with a restored phone failed");
	expect(caller.events_in == 900u && caller.events_out == 0u && listener.events_out == 900u,
		"the restored phone", "not in 900, out 0, and 900 out on the peer");
	expect(caller.ms < 5000u, "the restored phone", "it went round and round");
	same(a, b, LOG, "the logs, after the restore");
	expect(count(a, "SELECT count(*) FROM event") == total, "the restored phone",
		"not every event back");
	hc_buf_free(&keep);
	/* and the next ones move nothing, for good */
	expect(session(&caller, &listener), "session", "the second failed");
	expect(caller.events_in == 0 && caller.events_out == 0 && listener.events_in == 0
		&& listener.events_out == 0 && caller.ms < 1000u, "after the restore",
		"a session still sends what both hold above the hole");
}

int main(int argc, char *argv[])
{
	static const char LOG[] = "SELECT dev, seq, hlc, type, payload FROM event"
		" ORDER BY hlc, dev, seq";
	static const char NOTES[] = "SELECT id, text, deleted_at FROM note ORDER BY id";
	hc_sync_result caller, listener;
	size_t ea = 0, oa = 0, fa = 0, eb = 0, ob = 0, fb = 0;
	unsigned char seed[HC_IDENTITY_SEED];
	char err[256];

	if(argc != 2) {
		(void)fprintf(stderr, "usage: test_session <dir>\n");
		return 2;
	}
	err[0] = '\0';
	if(!hc_seal_init() || !tls_init() || !tls_identity(argv[1], DEV_A, err, sizeof(err))) {
		(void)printf("FAIL the TLS identity: %s\n", err);
		return 1;
	}
	randombytes_buf(seed, sizeof(seed));
	(void)hc_identity_from_seed(&id_a, DEV_A, seed);
	randombytes_buf(seed, sizeof(seed));
	(void)hc_identity_from_seed(&id_b, DEV_B, seed);
	randombytes_buf(seed, sizeof(seed));
	(void)hc_identity_from_seed(&id_c, DEV_C, seed);
	randombytes_buf(household.bytes, HC_SEAL_KEY_BYTES);
	auth_a.id = &id_a;
	auth_a.answer = &answer_a;
	auth_a.household = &household_b; /* the asking side receives it */
	auth_b.id = &id_b;
	auth_b.answer = &answer_b;
	auth_b.household = &household; /* the offering side hands it over */

	if(!hc_store_open(&a, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_open(&b, NULL, DEV_B, err, sizeof(err))) {
		(void)printf("FAIL hc_store_open: %s\n", err);
		return 1;
	}
	store_identity(a, &id_a);
	store_identity(b, &id_b);
	own_record(a, &id_a);
	own_record(b, &id_b);
	test_pairing();

	/* a clock difference beyond 30 minutes is refused on both sides, with
	 * the offset each needs for its warning and recovery */
	auth_b.wall_offset_ms = (int64_t)HC_CLOCK_SKEW_MS + 60000;
	memset(&caller, 0, sizeof(caller));
	memset(&listener, 0, sizeof(listener));
	expect(!session(&caller, &listener), "clock skew", "a session with skewed clocks ran");
	expect(caller.refused && listener.refused && caller.skew && listener.skew,
		"clock skew", "not refused for skew on both sides");
	expect(caller.skew_ms > 0 && listener.skew_ms < 0
		&& caller.skew_ms == -listener.skew_ms, "clock skew",
		"the two sides disagree on the offset or direction");
	expect(strstr(caller.why, "clock") != NULL && strstr(listener.why, "clock") != NULL,
		"clock skew", listener.why);
	auth_b.wall_offset_ms = 0;

	/* nothing to exchange */
	memset(&caller, 0, sizeof(caller));
	memset(&listener, 0, sizeof(listener));
	expect(session(&caller, &listener), "session", "an empty session failed");
	expect(caller.ok && listener.ok && caller.events_in == 0 && caller.events_out == 0
		&& listener.events_in == 0 && listener.events_out == 0, "empty session",
		"an empty session moved something, or ended badly");

	/* one side holds a group */
	expect(notes(a, 10) == 10, "notes", "not written");
	expect(session(&caller, &listener), "session", "a session with one side holding failed");
	expect(caller.events_out == 10 && listener.events_in == 10, "one side holding",
		"the group did not travel whole");
	expect(count(b, "SELECT count(*) FROM note") == 10, "the fold", "the notes were not folded on arrival");
	same(a, b, LOG, "the logs");
	same(a, b, NOTES, "the folds");

	/* both hold; a second session moves nothing */
	expect(notes(b, 7) == 7, "notes", "not written");
	expect(notes(a, 3) == 3, "notes", "not written");
	expect(session(&caller, &listener), "session", "a session with both holding failed");
	expect(caller.events_out == 3 && caller.events_in == 7 && listener.events_out == 7
		&& listener.events_in == 3, "both holding", "not each took the other's");
	same(a, b, LOG, "the logs, both holding");
	same(a, b, NOTES, "the folds, both holding");
	expect(session(&caller, &listener), "session", "the second session failed");
	expect(caller.events_in == 0 && caller.events_out == 0 && listener.events_in == 0
		&& listener.events_out == 0, "second session", "a second session moved something");

	/* several pages: five groups of seven hundred, past the byte budget of a page */
	size_t written = 0;
	for(unsigned g = 0; g < 5u; g++) {
		written += notes(b, 700u);
	}
	expect(written == 3500u, "notes", "not written");
	const uint64_t t0 = plat_mono_ms();
	expect(session(&caller, &listener), "session", "a session of several pages failed");
	const uint64_t ms = plat_mono_ms() - t0;
	expect(listener.events_out == 3500u && caller.events_in == 3500u, "several pages",
		"a log past the page budget did not travel whole");
	same(a, b, LOG, "the logs, several pages");
	same(a, b, NOTES, "the folds, several pages");

	stats(a, &ea, &oa, &fa);
	stats(b, &eb, &ob, &fb);
	/* the notes, the two devices' records and the third device's two events */
	expect(ea == eb && ea == 3526u && fa == 0 && fb == 0, "the stores",
		"not 3,526 events on both, or some not folded");
	(void)printf("session: %zu events in %llu ms over TLS on the loopback, %llu us an event\n",
		listener.events_out, (unsigned long long)ms,
		(unsigned long long)(ms * 1000ull / 3500u));

	test_restored();
	hc_store_close(a);
	hc_store_close(b);
	if(failures == 0) {
		(void)printf("session: TLS, handshake, pairing, empty, one side, both sides, several pages — all pass\n");
		return 0;
	}
	(void)printf("session: %d failure(s)\n", failures);
	return 1;
}
