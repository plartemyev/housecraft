/* test_bundle.c — the bundle (spike 3, 12 §13.3): the log in a file under a
 * passphrase, taken back whole, and refused when the passphrase, a byte or
 * the end is wrong.
 *
 *   - a phone's log into a bundle, and a wiped phone's store back from it:
 *     the same log, the same fold, the same clock, the device's sequence
 *     going on where the old one stopped; a second import adds nothing;
 *   - the file gives nothing away: no text of an event in it;
 *   - refused, and nothing applied: another passphrase, an empty one, a
 *     truncated file, a changed byte, something after the end, a file that
 *     is no bundle;
 *   - sizes around a block's boundary, that the final tag is never lost;
 *   - the floor of a device's own sequence.
 *
 * The directory for the files comes as the argument.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sodium.h>

#include "hc_buf.h"
#include "hc_bundle.h"
#include "hc_id.h"
#include "hc_identity.h"
#include "hc_seal.h"
#include "hc_store.h"
#include "hc_sync.h"
#include "hc_vc.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define DEV_B "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cb0"
#define DEV_C "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cc0"
#define PASS "a passphrase of the household"
#define MS 1797500000000ull
#define NOW (MS + 1000000ull)

static const char LOG[] = "SELECT dev, seq, hlc, type, payload FROM event ORDER BY hlc, dev, seq";
static unsigned char file[4u * 1024u * 1024u]; /* a bundle, read back */
static int failures;
static hc_identity ID_A, ID_B, ID_C;

static void init_ids(void)
{
	static const char *const devs[3] = { DEV_A, DEV_B, DEV_C };
	hc_identity *ids[3] = { &ID_A, &ID_B, &ID_C };
	for(size_t i = 0; i < 3u; i++) {
		unsigned char seed[HC_IDENTITY_SEED];
		memset(seed, (int)(31u + i), sizeof(seed));
		(void)hc_identity_from_seed(ids[i], devs[i], seed);
	}
}

static const hc_identity *id_for(const char *dev)
{
	if(strcmp(dev, DEV_A) == 0) return &ID_A;
	if(strcmp(dev, DEV_B) == 0) return &ID_B;
	if(strcmp(dev, DEV_C) == 0) return &ID_C;
	return NULL;
}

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

static hc_store *open_mem(const char *dev)
{
	hc_store *s = NULL;
	char err[256];

	if(!hc_store_open(&s, NULL, dev, err, sizeof(err))) {
		char why[400];
		(void)snprintf(why, sizeof(why), "refused: %s", err);
		fail("hc_store_open", why);
		return NULL;
	}
	const hc_identity *own = id_for(dev);
	if(own != NULL) {
		(void)hc_store_set_identity(s, own);
	}
	hc_identity *all[3] = { &ID_A, &ID_B, &ID_C };
	for(size_t i = 0; i < 3u; i++) {
		char text[HC_IDENTITY_PK_TEXT];
		hc_identity_public_text(all[i], text);
		(void)hc_store_trust_device(s, all[i]->dev, text);
	}
	return s;
}

/* count notes of one group, written to s. */
static size_t notes(hc_store *s, unsigned count, uint64_t t0)
{
	char grp[HC_ID_TEXT], id[HC_ID_TEXT], payload[256];
	(void)hc_id_uuid7(t0, grp);
	size_t n = 0;
	for(unsigned i = 0; i < count; i++) {
		(void)hc_id_uuid7(t0 + i, id);
		(void)snprintf(payload, sizeof(payload),
			"{\"id\":\"%s\",\"text\":\"bundle note %u\",\"entity\":null,\"entity_id\":null}",
			id, i);
		if(hc_store_emit(s, t0 + i, grp, "note.upsert", 1, payload, strlen(payload))) {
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

static size_t events_of(hc_store *s)
{
	return count(s, "SELECT count(*) FROM event");
}

static bool same_log(hc_store *a, hc_store *b)
{
	hc_buf x, y;
	bool same = false;

	(void)hc_buf_init(&x, 256u * 1024u);
	(void)hc_buf_init(&y, 256u * 1024u);
	if(hc_store_dump(a, LOG, &x) && hc_store_dump(b, LOG, &y)) {
		same = (x.len == y.len) && (memcmp(x.data, y.data, x.len) == 0);
	}
	hc_buf_free(&x);
	hc_buf_free(&y);
	return same;
}

static bool vc_same(const hc_vc *a, const hc_vc *b)
{
	if(a->n != b->n) {
		return false;
	}
	for(size_t i = 0; i < a->n; i++) {
		const hc_vc_pair *p = hc_vc_get(b, a->v[i].dev);
		if(p == NULL || p->seq != a->v[i].seq) {
			return false;
		}
	}
	return true;
}

static double ms_since(clock_t t0)
{
	return (double)(clock() - t0) * 1000.0 / (double)CLOCKS_PER_SEC;
}

/* The file's bytes, or SIZE_MAX when it is not there or too large. */
static size_t file_read(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(f == NULL) {
		return SIZE_MAX;
	}
	const size_t n = fread(file, 1, sizeof(file), f);
	const bool more = (fgetc(f) != EOF);
	(void)fclose(f);
	return more ? SIZE_MAX : n;
}

static bool file_write(const char *path, const unsigned char *data, size_t len)
{
	FILE *f = fopen(path, "wb");
	if(f == NULL) {
		return false;
	}
	const bool ok = fwrite(data, 1, len, f) == len;
	return fclose(f) == 0 && ok;
}

static bool contains(const unsigned char *hay, size_t n, const char *needle)
{
	const size_t m = strlen(needle);

	for(size_t i = 0; i + m <= n; i++) {
		if(memcmp(hay + i, needle, m) == 0) {
			return true;
		}
	}
	return false;
}

static void test_round_trip(const char *path)
{
	hc_bundle_info info;
	hc_sync_event page[HC_SYNC_MAX_EVENTS];
	hc_vc none, va, v;
	hc_store_stats st;
	char err[256];
	bool ok;
	bool more = false;
	size_t n, len;

	hc_store *a = open_mem(DEV_A), *b = open_mem(DEV_B);
	if(a == NULL || b == NULL) {
		return;
	}
	expect(notes(a, 1000u, MS) == 1000u, "notes", "not written on the first phone");
	expect(notes(b, 200u, MS + 100000u) == 200u, "notes", "not written on the second");
	hc_vc_init(&none);
	n = hc_store_page(b, &none, NULL, HC_SYNC_MAX_EVENTS, 192u * 1024u, page, &more);
	expect(n == 200 && !more && hc_store_apply(a, page, n) == 200, "hc_store_page",
		"the second phone's events did not reach the first");
	hc_store_vc(a, &va);

	/* out */
	clock_t t0 = clock();
	ok = hc_bundle_export(a, path, PASS, strlen(PASS), &info, err, sizeof(err));
	(void)printf("bundle: 1,200 events written in %.0f ms of processor time\n", ms_since(t0));
	expect(ok && info.events == 1200u && vc_same(&info.vc, &va), "hc_bundle_export",
		ok ? "the head does not say what was written" : err);
	/* and giving nothing away */
	len = file_read(path);
	expect(len != SIZE_MAX && len > HC_BUNDLE_HEAD_BYTES, "the file", "not there, or too large");
	if(len != SIZE_MAX) {
		expect(!contains(file, len, "bundle note 7") && !contains(file, len, DEV_A),
			"the file", "carries clear text of the household");
		(void)printf("bundle: %zu bytes for 1,200 events (%zu bytes an event)\n", len,
			len / 1200u);
	}

	/* a wiped phone takes everything back */
	hc_store *c = open_mem(DEV_A);
	if(c == NULL) {
		return;
	}
	t0 = clock();
	ok = hc_bundle_import(c, path, PASS, strlen(PASS), NOW, &info, err, sizeof(err));
	(void)printf("bundle: 1,200 events read back in %.0f ms of processor time\n", ms_since(t0));
	expect(ok && info.events == 1200u && vc_same(&info.vc, &va), "hc_bundle_import",
		ok ? "the head is not the one written" : err);
	expect(events_of(c) == 1200u && count(c, "SELECT count(*) FROM note") == 1200u,
		"the restored store", "not 1,200 events and 1,200 notes");
	expect(same_log(a, c), "the restored log", "differs from the original");
	hc_store_vc(c, &v);
	expect(vc_same(&v, &va), "the restored clock", "differs from the original");
	expect(hc_store_own_seq(c) == hc_store_own_seq(a), "the restored sequence",
		"the device's own sequence was not taken back");

	/* again: nothing new */
	ok = hc_bundle_import(c, path, PASS, strlen(PASS), NOW, &info, err, sizeof(err));
	hc_store_info(c, &st);
	expect(ok && events_of(c) == 1200u && st.failed == 0 && st.refused == 0,
		"a second import", ok ? "it added or refused something" : err);

	/* the restored phone writes on where the old one stopped */
	const uint64_t own = hc_store_own_seq(a);
	expect(notes(c, 1u, MS + 200000u) == 1u && hc_store_own_seq(c) == own + 1u,
		"after a restore", "the device's sequence did not go on");
	hc_store_close(a);
	hc_store_close(b);
	hc_store_close(c);
}

/* Each refused, and nothing applied. */
static void refused(const char *what, const char *path, const char *pass, size_t pass_len)
{
	hc_bundle_info info;
	char err[256];
	hc_store *t = open_mem(DEV_C);

	if(t == NULL) {
		return;
	}
	const bool ok = hc_bundle_import(t, path, pass, pass_len, NOW, &info, err, sizeof(err));
	expect(!ok && err[0] != '\0' && events_of(t) == 0, what,
		ok ? "it was accepted" : (*err != '\0' ? err : "without a word"));
	(void)printf("bundle: refused — %s: %s\n", what, err);
	hc_store_close(t);
}

static void test_refusals(const char *path, const char *other, const char *dir)
{
	char text[600];
	size_t len = file_read(path);

	if(len == SIZE_MAX || len < 200u) {
		fail("the file", "not there to be refused");
		return;
	}
	refused("another passphrase", path, "another phrase", strlen("another phrase"));
	refused("an empty passphrase", path, "", 0);
	{
		hc_store *future = open_mem(DEV_C);
		if(future != NULL) {
			hc_bundle_info info;
			char err[256];
			const bool ok = hc_bundle_import(future, path, PASS, strlen(PASS),
				MS - HC_CLOCK_SKEW_MS - 1000ull, &info, err, sizeof(err));
			expect(!ok && events_of(future) == 0 && strstr(err, "clock") != NULL,
				"a future-stamped bundle", ok ? "it was accepted" : err);
			hc_store_close(future);
		}
	}

	const unsigned char byte = file[200];
	file[200] = (unsigned char)(byte ^ 0x5au);
	expect(file_write(other, file, len), "a changed bundle", "not written");
	file[200] = byte; /* the rest works from the bundle as it was written */
	refused("a changed byte", other, PASS, strlen(PASS));

	expect(file_write(other, file, len - 40u), "a truncated bundle", "not written");
	refused("a truncated file", other, PASS, strlen(PASS));

	memcpy(file + len, "more!", 5u);
	expect(file_write(other, file, len + 5u), "a bundle with something after its end", "not written");
	refused("something after the end", other, PASS, strlen(PASS));

	(void)snprintf(text, sizeof(text), "%s/no-bundle.txt", dir);
	expect(file_write(text, (const unsigned char *)"this is not a bundle at all", 28u),
		"no bundle", "not written");
	refused("a file that is no bundle", text, PASS, strlen(PASS));

	(void)snprintf(text, sizeof(text), "%s/missing.bundle", dir);
	refused("a file that is not there", text, PASS, strlen(PASS));
}

/* Around a block's boundary (64 KiB of clear text, about 340 lines): the
 * final tag must not be lost when the lines fill blocks exactly. */
static void test_sizes(const char *dir)
{
	static const unsigned sizes[] = { 1, 2, 50, 336, 337, 338, 339, 340, 341, 342, 343,
		344, 345, 346, 700 };
	char path[600];
	hc_bundle_info info;
	char err[256];

	for(size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		(void)snprintf(path, sizeof(path), "%s/size-%zu.bundle", dir, i);
		hc_store *a = open_mem(DEV_A), *c = open_mem(DEV_C);
		if(a == NULL || c == NULL) {
			return;
		}
		expect(notes(a, sizes[i], MS) == sizes[i], "notes", "not written");
		bool ok = hc_bundle_export(a, path, PASS, strlen(PASS), &info, err, sizeof(err));
		if(ok) {
			ok = hc_bundle_import(c, path, PASS, strlen(PASS), NOW, &info, err, sizeof(err));
		}
		expect(ok && events_of(c) == sizes[i] && count(c, "SELECT count(*) FROM note") == sizes[i],
			"hc_bundle_export", ok ? "not the same count back" : err);
		(void)remove(path);
		hc_store_close(a);
		hc_store_close(c);
	}
}

/* A validly encrypted bundle with one good and one malformed event: the
 * import must refuse the whole thing and leave nothing applied. */
static void test_malformed_event(const char *dir)
{
	char path[600], clear[2048];
	unsigned char magic[8] = { 'H', 'C', 'B', 'U', 'N', 'D', 'L', 'E' };
	unsigned char salt[crypto_pwhash_SALTBYTES];
	unsigned char key[crypto_secretstream_xchacha20poly1305_KEYBYTES];
	unsigned char header[crypto_secretstream_xchacha20poly1305_HEADERBYTES];
	unsigned char cipher[sizeof(clear) + crypto_secretstream_xchacha20poly1305_ABYTES];
	crypto_secretstream_xchacha20poly1305_state st;
	unsigned long long cipher_len = 0;
	hc_event_head head;
	hc_buf env;
	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", DEV_A);
	head.seq = 1;
	(void)snprintf(head.hlc, sizeof(head.hlc), "%s", "0194d5a2e1b87d10");
	(void)snprintf(head.type, sizeof(head.type), "%s", "note.upsert");
	head.version = 1;
	head.payload = "{\"id\":\"0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1e01\","
		"\"text\":\"kept?\",\"entity\":null,\"entity_id\":null}";
	head.payload_len = strlen(head.payload);
	(void)hc_buf_init(&env, 1024u);
	if(!hc_event_sign(&head, &ID_A) || !hc_event_build(&env, &head)
		|| env.len + 1u > sizeof(clear)) {
		fail("test_malformed_event", "could not build the signed event");
		return;
	}
	char good[1024];
	memcpy(good, env.data, env.len);
	good[env.len] = '\0';
	hc_buf_free(&env);
	const char *bad = "{\"dev\":\"not-a-uuid\",\"seq\":2,\"hlc\":\"0194d5a2e1b87d11\","
		"\"grp\":null,\"t\":\"note.upsert\",\"v\":1,\"p\":{}}";
	const int n = (int)snprintf(clear, sizeof(clear),
		"{\"v\":2,\"events\":2,\"vc\":{}}\n%s\n%s\n", good, bad);
	hc_bundle_info info;
	char err[256];

	if(n <= 0 || (size_t)n >= sizeof(clear)) {
		fail("test_malformed_event", "clear text too large");
		return;
	}
	randombytes_buf(salt, sizeof(salt));
	if(crypto_pwhash(key, sizeof(key), PASS, strlen(PASS), salt,
			crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
			crypto_pwhash_ALG_ARGON2ID13) != 0
		|| crypto_secretstream_xchacha20poly1305_init_push(&st, header, key) != 0
		|| crypto_secretstream_xchacha20poly1305_push(&st, cipher, &cipher_len,
			(const unsigned char *)clear, (unsigned long long)n, NULL, 0,
			crypto_secretstream_xchacha20poly1305_tag_final()) != 0) {
		fail("test_malformed_event", "could not build the bundle");
		return;
	}
	(void)snprintf(path, sizeof(path), "%s/malformed.bundle", dir);
	FILE *f = fopen(path, "wb");
	bool written = f != NULL
		&& fwrite(magic, 1, sizeof(magic), f) == sizeof(magic)
		&& fputc(2, f) != EOF
		&& fwrite(salt, 1, sizeof(salt), f) == sizeof(salt)
		&& fwrite(header, 1, sizeof(header), f) == sizeof(header)
		&& fwrite(cipher, 1, (size_t)cipher_len, f) == (size_t)cipher_len;
	if(f != NULL && fclose(f) != 0) {
		written = false;
	}
	expect(written, "test_malformed_event", "the bundle was not written");
	hc_store *t = open_mem(DEV_C);
	if(t != NULL) {
		const bool ok = hc_bundle_import(t, path, PASS, strlen(PASS), NOW, &info, err, sizeof(err));
		expect(!ok && events_of(t) == 0 && count(t, "SELECT count(*) FROM note") == 0,
			"hc_bundle_import", ok ? "accepted a bundle with a bad event"
				: "the good event remained after the refusal");
		(void)printf("bundle: malformed event refused whole — %s\n", err);
		hc_store_close(t);
	}
	(void)remove(path);
}

/* A phone that lost its log must not write under a sequence its peers hold. */
static void test_floor(void)
{
	hc_store *d = open_mem(DEV_A);
	hc_sync_event ev;
	hc_event_head head;
	hc_arena a;

	if(d == NULL) {
		return;
	}
	hc_store_own_floor(d, 5000u);
	expect(notes(d, 1u, MS) == 1u, "notes", "not written");
	(void)hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
	expect(hc_store_walk_start(d) && hc_store_walk_next(d, &ev) == 1
		&& hc_event_check(ev.json, ev.len, &a, &head) && head.seq == 5001u,
		"hc_store_own_floor", "the event was not numbered above the floor");
	hc_arena_free(&a);
	hc_store_walk_end(d);
	hc_store_own_floor(d, 3u);
	expect(hc_store_own_seq(d) == 5001u, "hc_store_own_floor", "a lower floor lowered it");
	hc_store_close(d);
}

int main(int argc, char *argv[])
{
	char path[600], other[600];

	if(argc != 2) {
		(void)fprintf(stderr, "usage: test_bundle <dir>\n");
		return 2;
	}
	if(!hc_seal_init()) {
		(void)printf("FAIL hc_seal_init: libsodium did not initialise\n");
		return 1;
	}
	init_ids();
	(void)snprintf(path, sizeof(path), "%s/b.bundle", argv[1]);
	(void)snprintf(other, sizeof(other), "%s/other.bundle", argv[1]);
	(void)remove(path);
	(void)remove(other);
	test_round_trip(path);
	test_refusals(path, other, argv[1]);
	test_sizes(argv[1]);
	test_malformed_event(argv[1]);
	test_floor();
	if(failures == 0) {
		(void)printf("bundle: out, back, opaque, refused — all pass\n");
		return 0;
	}
	(void)printf("bundle: %d failure(s)\n", failures);
	return 1;
}
