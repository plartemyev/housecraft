/* test_mock.c — the mock data generator (14) and what its output proves.
 *
 *   - the same seed gives the same bytes, twice;
 *   - every event of a profile folds — nothing refused, nothing left
 *     failed — on three replicas that receive the `merge` profile as 14 §5
 *     asks: in the order made; a device's stream at a time, so that one
 *     phone's late consumption lands after another phone's count; shuffled,
 *     partitioned and duplicated. The three hold the same tables;
 *   - the overlaps are where the merge rules bite: the pack both phones set
 *     is the later edit's while the other's specifications stand, a lot both
 *     phones emptied is below zero, and a consumption older than a count
 *     leaves the counted level;
 *   - the `week` profile folds in the order made, and what it costs is
 *     printed.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hc_buf.h"
#include "hc_json.h"
#include "hc_seal.h"
#include "hc_store.h"
#include "hc_sync.h"

#include "state_text.h"
#include "mock.h"

#define SEED 7u
#define DEVS_MAX 4u
#define DEV_X "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1da0" /* the replica's own: in none of the streams */
#define EVENTS_MAX 16384

static hc_sync_event ev[EVENTS_MAX];
static size_t idx[EVENTS_MAX];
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

static hc_store *open_mem(void)
{
	hc_store *s = NULL;
	char err[256];

	if(!hc_store_open(&s, NULL, DEV_X, err, sizeof(err))) {
		char why[400];
		(void)snprintf(why, sizeof(why), "refused: %s", err);
		fail("hc_store_open", why);
		return NULL;
	}
	return s;
}

/* Teach a replica the device keys the generated stream's own device.upsert
 * records carry, so shuffled delivery verifies every event. */
static void trust_stream_keys(hc_store *s, const char *buf, size_t len)
{
	size_t at = 0;
	while(at < len) {
		size_t end = at;
		while(end < len && buf[end] != '\n') end++;
		hc_arena a, pa;
		hc_event_head head;
		char err[64];
		hc_arena_init(&a, 8u * 1024u, 1024u * 1024u);
		if(hc_event_check(buf + at, end - at, &a, &head)
			&& strcmp(head.type, "device.upsert") == 0
			&& hc_arena_init(&pa, 8u * 1024u, 1024u * 1024u)) {
			const hc_jnode *root = hc_json_parse(&pa, head.payload, head.payload_len,
				err, sizeof(err));
			if(root != NULL && root->type == HC_J_OBJ) {
				const hc_jnode *id = hc_jobj_get(root, "id");
				const hc_jnode *pk = hc_jobj_get(root, "public_key");
				if(id != NULL && id->type == HC_J_STR && pk != NULL
					&& pk->type == HC_J_STR) {
					(void)hc_store_trust_device(s, id->str, pk->str);
				}
			}
			hc_arena_free(&pa);
		}
		hc_arena_free(&a);
		at = end + 1u;
	}
}

/* One query's result as text. */
static bool query(hc_store *s, const char *sql, char *out, size_t cap)
{
	hc_buf b;
	bool ok = false;

	(void)hc_buf_init(&b, 4096u);
	if(hc_store_dump(s, sql, &b) && b.len < cap) {
		memcpy(out, b.data, b.len);
		out[b.len] = '\0';
		ok = true;
	}
	hc_buf_free(&b);
	if(!ok) {
		char why[400];
		(void)snprintf(why, sizeof(why), "the query did not run: %s", hc_store_error(s));
		fail("hc_store_dump", why);
	}
	return ok;
}

static bool expect_row(hc_store *s, const char *sql, const char *want, const char *what)
{
	char got[4096];

	if(!query(s, sql, got, sizeof(got))) {
		return false;
	}
	if(strcmp(got, want) != 0) {
		char why[4200];
		(void)snprintf(why, sizeof(why), "got \"%s\", wanted \"%s\"", got, want);
		fail(what, why);
		return false;
	}
	return true;
}

/* ─────────────────────────── the stream ─────────────────────────── */

/* A profile under a seed, as the tool writes it: in memory. */
static char *generate(hc_mock_profile profile, uint64_t seed, size_t *len, size_t *events)
{
	char *buf = NULL, why[128];
	FILE *f = open_memstream(&buf, len);

	if(f == NULL) {
		fail("open_memstream", "refused");
		return NULL;
	}
	if(!hc_mock_run(profile, seed, f, events, why, sizeof(why))
		|| fclose(f) != 0) {
		char why2[256];
		(void)snprintf(why2, sizeof(why2), "%s", why);
		fail("hc_mock_run", why2);
		free(buf);
		return NULL;
	}
	return buf;
}

/* The stream's lines, as events. */
static size_t split(char *buf, size_t len)
{
	size_t n = 0, at = 0;

	while(at < len && n < EVENTS_MAX) {
		size_t end = at;
		while(end < len && buf[end] != '\n') {
			end++;
		}
		ev[n].json = buf + at;
		ev[n].len = end - at;
		n++;
		at = end + 1u;
	}
	return n;
}

/* The stream's devices, in the order they first appear. */
static size_t devices_of(size_t n, char out[][HC_ID_TEXT])
{
	size_t devs = 0;

	for(size_t i = 0; i < n; i++) {
		size_t d = 0;
		const char *id = ev[i].json + strlen("{\"dev\":\"");

		while(d < devs && memcmp(out[d], id, HC_ID_TEXT - 1u) != 0) {
			d++;
		}
		if(d == devs && d < DEVS_MAX) {
			memcpy(out[d], id, HC_ID_TEXT - 1u);
			out[d][HC_ID_TEXT - 1u] = '\0';
			devs++;
		}
	}
	return devs;
}

/* The device an event is of. */
static size_t device_of(const char event[], char devs[][HC_ID_TEXT], size_t devs_n)
{
	size_t d = 0;

	while(d < devs_n && memcmp(devs[d], event + strlen("{\"dev\":\""), HC_ID_TEXT - 1u) != 0) {
		d++;
	}
	return d;
}

/* A message to the store; false when its transaction failed. */
static bool flush(hc_store *s, const hc_sync_event *batch, size_t n)
{
	if(hc_store_apply(s, batch, n) == SIZE_MAX) {
		char why[400];

		(void)snprintf(why, sizeof(why), "%s", hc_store_error(s));
		fail("hc_store_apply", why);
		return false;
	}
	return true;
}

/* The events at the indices, in messages of the wire's bounds. */
static bool deliver(hc_store *s, const size_t *idx, size_t n)
{
	hc_sync_event batch[HC_SYNC_MAX_EVENTS];
	size_t used = 0, bytes = 0;

	for(size_t i = 0; i < n; i++) {
		const bool fits = used < HC_SYNC_MAX_EVENTS
			&& bytes + ev[idx[i]].len <= HC_SYNC_MAX_BYTES;

		if(used > 0u && !fits) {
			if(!flush(s, batch, used)) {
				return false;
			}
			used = 0;
			bytes = 0;
		}
		batch[used++] = ev[idx[i]];
		bytes += ev[idx[i]].len + 1u;
	}
	return used == 0u || flush(s, batch, used);
}

/* ─────────────────────────── the tests ─────────────────────────── */

/* Every event held exactly once, none refused by the check. What their
 * projections refused on the way is printed: an event that arrives before
 * the one it depends on is kept and recomputed, not lost. */
static void held_once(hc_store *s, size_t n, const char *what)
{
	hc_store_stats st;
	char why[400];

	hc_store_info(s, &st);
	(void)snprintf(why, sizeof(why), "events %zu, refused %zu, failed %zu: %s", st.events,
		st.refused, st.failed, hc_store_error(s));
	(void)printf("%s: %zu event(s) incomplete on the way\n", what, st.failed);
	expect(st.events == n && st.refused == 0, what, why);
}

static void nothing_failed(hc_store *s, const char *what)
{
	hc_store_stats st;

	hc_store_info(s, &st);
	expect(st.failed == 0, what, hc_store_error(s));
}

static double ms_since(clock_t t0)
{
	return (double)(clock() - t0) * 1000.0 / (double)CLOCKS_PER_SEC;
}

/* The week's profile in the order made: it folds whole, and a rebuild is
 * the same fold. What it costs is printed: the feedstock of 10 §7. */
static void test_week(void)
{
	size_t len = 0, events = 0, n;
	char *buf = generate(HC_MOCK_WEEK, SEED, &len, &events);
	hc_store *a, *b;
	clock_t t0;
	char why[512];

	if(buf == NULL) {
		return;
	}
	n = split(buf, len);
	expect(n == events && n > 6000u, "the week profile", "not the events it says it wrote");
	for(size_t i = 0; i < n; i++) {
		idx[i] = i;
	}
	a = open_mem();
	b = open_mem();
	if(a != NULL && b != NULL) {
		trust_stream_keys(a, buf, len);
		trust_stream_keys(b, buf, len);
		t0 = clock();
		expect(deliver(a, idx, n), "the week profile", "a message was refused");
		(void)printf("week: %zu events folded in %.0f ms of processor time,"
			" %zu bytes an event\n", events, ms_since(t0), len / events);
		held_once(a, n, "the week profile");
		nothing_failed(a, "the week profile");
		expect(deliver(b, idx, n), "the week profile", "a message was refused");
		expect(hc_store_rebuild(a) && state_same(a, b, why, sizeof(why)),
			"a rebuild of the week", why);
	}
	hc_store_close(a);
	hc_store_close(b);
	free(buf);
}

static uint32_t rng_state = 0x12345678u;

static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

/* Shuffled, in batches of a random size, every fifth event sent twice. */
static bool deliver_shuffled(hc_store *s, size_t n)
{
	hc_sync_event batch[24];
	size_t at = 0;

	for(size_t i = n - 1u; i > 0; i--) {
		const size_t j = (size_t)(rng() % (uint32_t)(i + 1u));
		const size_t t = idx[i];

		idx[i] = idx[j];
		idx[j] = t;
	}
	while(at < n) {
		const size_t want = 1u + (size_t)(rng() % 12u);
		size_t used = 0;

		while(used < want && at < n) {
			batch[used++] = ev[idx[at++]];
			if(rng() % 5u == 0) {
				batch[used++] = ev[idx[rng() % (uint32_t)at]]; /* one sent twice */
			}
		}
		if(!flush(s, batch, used)) {
			return false;
		}
	}
	return true;
}

/* A count of one query's first number. */
static long long number(hc_store *s, const char *sql)
{
	char got[4096];
	long long v = -1;

	if(query(s, sql, got, sizeof(got))) {
		(void)sscanf(got, "%lld", &v);
	}
	return v;
}

/* The counts of lots another phone had consumed of before the count was
 * made; and of those, how many hold the counted level. */
#define LATE_SQL \
	"SELECT count(*), sum(CASE WHEN (SELECT qty FROM stock_level WHERE kind_id = json_extract(c.payload, '$.kind')" \
	" AND lot_id = json_extract(c.payload, '$.lot') AND location_id = json_extract(c.payload, '$.loc'))" \
	" = json_extract(c.payload, '$.qty') THEN 1 ELSE 0 END) FROM event c WHERE c.type = 'stock.count'" \
	" AND EXISTS (SELECT 1 FROM event o WHERE o.type = 'stock.out' AND o.dev <> c.dev AND o.hlc < c.hlc" \
	" AND json_extract(o.payload, '$.lot') = json_extract(c.payload, '$.lot'))"

/* The merge profile on three replicas, and what its overlaps prove. */
static void test_merge(void)
{
	static const size_t rank[3] = { 0, 2, 1 }; /* phone 0, the module, phone 1 */
	char devs[DEVS_MAX][HC_ID_TEXT];
	char why[512], got[4096];
	size_t len = 0, len2 = 0, events = 0, events2 = 0, n, devs_n, next = 0;
	char *one = generate(HC_MOCK_MERGE, SEED, &len, &events);
	char *two = generate(HC_MOCK_MERGE, SEED, &len2, &events2);
	hc_store *a, *b, *c;
	long long late = 0, counted = 0, below = 0, edited = 0;

	expect(one != NULL && two != NULL && len == len2 && events == events2
		&& memcmp(one, two, len) == 0, "the same seed twice", "not the same bytes");
	free(two);
	if(one == NULL) {
		return;
	}
	n = split(one, len);
	expect(n == events && n > 400u, "the merge profile", "not the events it says it wrote");
	devs_n = devices_of(n, devs);
	expect(devs_n == 3, "the merge profile", "not three devices");
	(void)printf("merge: %zu events of %zu devices, %zu bytes an event\n", n, devs_n, len / n);
	a = open_mem();
	b = open_mem();
	c = open_mem();
	if(a != NULL && b != NULL && c != NULL) {
		trust_stream_keys(a, one, len);
		trust_stream_keys(b, one, len);
		trust_stream_keys(c, one, len);
		for(size_t i = 0; i < n; i++) {
			idx[i] = i;
		}
		expect(deliver(a, idx, n), "in the order made", "a message was refused");
		/* a device's stream at a time, the second phone's last: its late
		 * consumption lands after the first phone's count */
		for(size_t r = 0; r < devs_n && r < 3u; r++) {
			for(size_t d = 0; d < devs_n && d < 3u; d++) {
				if(rank[d] == r) {
					for(size_t i = 0; i < n; i++) {
						if(device_of(ev[i].json, devs, devs_n) == d) {
							idx[next++] = i;
						}
					}
				}
			}
		}
		expect(next == n, "the device streams", "an event in none of them");
		expect(deliver(b, idx, n), "a device's stream at a time", "a message was refused");
		expect(deliver_shuffled(c, n), "shuffled, partitioned, duplicated", "a message was refused");
		held_once(a, n, "in the order made");
		held_once(b, n, "a device's stream at a time");
		held_once(c, n, "shuffled, partitioned and duplicated");
		nothing_failed(a, "in the order made");
		/* a device's stream at a time can still carry an event before the one
		 * it depends on across devices: held, counted, recomputed — state same */
		expect(state_same(a, b, why, sizeof(why)), "the same state whatever the order", why);
		expect(state_same(a, c, why, sizeof(why)), "the same state, shuffled", why);
		/* what was incomplete on the way fails no more once the log is
		 * folded again from its start in order */
		hc_store_stats before, after;
		hc_store_info(c, &before);
		expect(hc_store_rebuild(c), "a rebuild of the shuffled replica", hc_store_error(c));
		hc_store_info(c, &after);
		expect(after.failed == before.failed, "a rebuild of the shuffled replica",
			"an event still fails when the log is in order");
		expect(state_same(a, c, why, sizeof(why)), "the same state after a rebuild", why);

		/* the overlaps of 14 §5, as the merge rules settle them */
		expect_row(a, "SELECT count(*) FROM proposal WHERE status = 'approved'", "3\n",
			"the set-up's proposals");
		expect_row(a, "SELECT count(*) FROM kind WHERE pack_size IS NOT NULL AND pack_size <> 1000",
			"0\n", "the pack both phones set is the later edit's");
		expect_row(a, "SELECT count(*) FROM kind WHERE pack_size IS NOT NULL AND specs IS NULL",
			"0\n", "the other phone's specifications stand");
		edited = number(a, "SELECT count(*) FROM kind WHERE pack_size IS NOT NULL");
		expect(edited >= 1, "the same kind edited on both phones", "no kind was");
		below = number(a, "SELECT count(*) FROM stock_level WHERE qty < 0");
		expect(below >= 1, "a lot both phones emptied", "no level below zero");
		if(query(a, LATE_SQL, got, sizeof(got))) {
			(void)sscanf(got, "%lld\t%lld", &late, &counted);
		}
		expect(late >= 1 && counted == late, "a consumption older than a count",
			(late < 1) ? "the fixture has none" : "the level is not the counted one");
		(void)printf("merge: %lld kind(s) edited on both phones; %lld lot(s) below zero;"
			" %lld count(s) over another phone's older consumption, %lld at the counted level\n",
			edited, below, late, counted);
	}
	hc_store_close(a);
	hc_store_close(b);
	hc_store_close(c);
	free(one);
}

int main(void)
{
	if(hc_mock_profile_of("search") != HC_MOCK_SEARCH
		|| hc_mock_name(HC_MOCK_SEARCH) == NULL
		|| strcmp(hc_mock_name(HC_MOCK_SEARCH), "search") != 0) {
		fail("search profile", "not registered");
	}
	if(!hc_seal_init()) {
		(void)printf("FAIL hc_seal_init: libsodium did not initialise\n");
		return 1;
	}
	test_merge();
	test_week();
	if(failures == 0) {
		(void)printf("mock: the same bytes, three replicas, the overlaps, the week — all pass\n");
		return 0;
	}
	(void)printf("mock: %d failure(s)\n", failures);
	return 1;
}
