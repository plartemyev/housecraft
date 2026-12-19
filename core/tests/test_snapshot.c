/* test_snapshot.c — snapshots, pruning and conflict records (13 §4, 10 §6,
 * D52, D54): a snapshot written from the state tables, the log pruned at
 * its clock, later events folding over the snapshot baseline, adoption by
 * a phone that fell behind with its own events folded on top, and a
 * sequence collision recorded as a conflict until conflict.resolve. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_buf.h"
#include "hc_action.h"
#include "hc_arena.h"
#include "hc_view.h"
#include "hc_identity.h"
#include "hc_store.h"
#include "state_text.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define DEV_B "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cb0"
#define U(a, b) "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c" #a #b
#define K0 U(1, 0)
#define K1 U(1, 1)
#define K2 U(1, 2)
#define L0 U(2, 0)
#define L1 U(2, 1)
#define LOT1 U(3, 0)
#define D0 U(3, 1)
#define DL0 U(3, 2)
#define UNIT0 U(3, 3)
#define O0 U(4, 0)
#define P0 U(4, 1)
#define N0 U(4, 2)
#define C0 U(4, 3)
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

static bool emit(hc_store *s, unsigned long long ms, const char *type,
	const char *payload)
{
	char why[512];

	if(!hc_store_emit(s, ms, "", type, 1, payload, strlen(payload))) {
		(void)snprintf(why, sizeof(why), "%s was not written: %s", type,
			hc_store_error(s));
		fail("hc_store_emit", why);
		return false;
	}
	return true;
}

static hc_store *open_store(const char *dev, unsigned char seed_byte, bool identity)
{
	hc_store *s = NULL;
	hc_identity id;
	char err[256];
	unsigned char seed[HC_IDENTITY_SEED];

	memset(seed, seed_byte, sizeof(seed));
	if(!hc_store_open(&s, NULL, dev, err, sizeof(err))) {
		fail("hc_store_open", err);
		return NULL;
	}
	if(identity) {
		if(!hc_identity_from_seed(&id, dev, seed) || !hc_store_set_identity(s, &id)) {
			fail("hc_store_set_identity", "failed");
			hc_store_close(s);
			return NULL;
		}
	}
	return s;
}

static bool dump(hc_store *s, const char *sql, char *out, size_t cap)
{
	hc_buf b;

	if(!hc_buf_init(&b, 1024u)) {
		return false;
	}
	bool ok = hc_store_dump(s, sql, &b);
	if(ok && b.len + 1u <= cap) {
		memcpy(out, b.data, b.len);
		out[b.len] = '\0';
	}
	else {
		ok = false;
	}
	hc_buf_free(&b);
	return ok;
}

static void expect_row(hc_store *s, const char *sql, const char *want,
	const char *what)
{
	char got[2048];

	if(!dump(s, sql, got, sizeof(got)) || strcmp(got, want) != 0) {
		char why[2200];
		(void)snprintf(why, sizeof(why), "got \"%s\", want \"%s\"", got, want);
		fail(what, why);
	}
}

static bool setup(hc_store *s)
{
	char pay[512];

	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"code\":\"B-01\",\"type\":\"room\",\"is_inbox\":false}",
		L0);
	emit(s, 1000u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"code\":\"B-02\",\"type\":\"room\",\"is_inbox\":true}",
		L1);
	emit(s, 1001u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"bulk\"}", K0);
	emit(s, 1100u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"lot\"}", K1);
	emit(s, 1101u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"pc\",\"tracking\":\"unit\"}", K2);
	emit(s, 1102u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"bulk\","
		"\"pack_size\":500,\"pack_unit\":\"g\"}", K0);
	emit(s, 1103u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"entity\":\"kind\",\"entity_id\":\"%s\",\"field\":\"name\","
		"\"lang\":\"en\",\"text\":\"Flour\"}", K0);
	emit(s, 1104u, "translation.upsert", pay);

	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":1000,\"reason\":\"found\"}",
		K0, L0);
	emit(s, 2000u, "stock.in", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":250,\"reason\":\"consumed\"}",
		K0, L0);
	emit(s, 2001u, "stock.out", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":800,\"counted_on\":\"2026-12-01\"}",
		K0, L0);
	emit(s, 2002u, "stock.count", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":500,\"reason\":\"found\"}",
		K0, L1);
	emit(s, 2003u, "stock.in", pay);

	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind_id\":\"%s\",\"qty_initial\":300,"
		"\"batch_code\":\"SUG-1\"}", LOT1, K1);
	emit(s, 2100u, "lot.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"lot\":\"%s\",\"loc\":\"%s\",\"qty\":300,"
		"\"reason\":\"production\"}", K1, LOT1, L0);
	emit(s, 2101u, "stock.in", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"on\":\"2026-12-01\",\"inbox\":\"%s\"}", D0, L1);
	emit(s, 2200u, "delivery.record", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"delivery_id\":\"%s\",\"kind_id\":\"%s\",\"qty\":1,"
		"\"unit\":{\"id\":\"%s\",\"serial\":\"SN-1\"}}", DL0, D0, K2, UNIT0);
	emit(s, 2201u, "delivery_line.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"unit\":\"%s\",\"to\":\"%s\",\"status\":\"ok\"}", UNIT0, L0);
	emit(s, 2202u, "unit.move", pay);

	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"on\":\"2026-12-01\",\"status\":\"open\","
		"\"currency\":\"EUR\"}", O0);
	emit(s, 2300u, "order.create", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind\":\"note\",\"title\":\"Setup\",\"items\":[]}", P0);
	emit(s, 2310u, "proposal.create", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"conflict\":\"%s\",\"choice\":\"keep\"}", C0);
	emit(s, 2320u, "conflict.resolve", pay);
	return true;
}

static void test_snapshot_roundtrip(const char *dir)
{
	char err[512], snap[512];
	hc_store *s = open_store(DEV_A, 1, true);
	if(s == NULL) {
		return;
	}
	setup(s);
	(void)snprintf(snap, sizeof(snap), "%s/snap-before.hcs", dir);
	hc_buf before;
	hc_buf_init(&before, 65536u);
	state_text(s, &before);
	hc_vc vc0;
	hc_store_vc(s, &vc0);
	uint64_t seq0 = hc_store_own_seq(s);
	uint64_t bytes = 0;

	expect(hc_store_snapshot_write(s, snap, err, sizeof(err)),
		"snapshot_write", err);
	FILE *f = fopen(snap, "rb");
	char head[16];
	bool magic_ok = f != NULL && fread(head, 1u, 8u, f) == 8u
		&& memcmp(head, "HCSNAP01", 8u) == 0;
	if(f != NULL) {
		(void)fclose(f);
	}
	expect(magic_ok, "snapshot magic", "not HCSNAP01");
	expect(hc_store_snapshot_prune(s, snap, err, sizeof(err)),
		"snapshot_prune", err);
	expect(hc_store_has_snapshot(s), "has_snapshot", "no boundary");

	hc_store_stats st;
	hc_store_info(s, &st);
	expect(st.events == 0, "prune empties the log", "events remain");
	expect(hc_store_own_seq(s) == seq0, "own seq after prune", "sequence dropped");
	hc_vc vc1;
	hc_store_vc(s, &vc1);
	bool same = vc1.n == vc0.n;
	for(size_t i = 0; same && i < vc1.n; i++) {
		const hc_vc_pair *p = hc_vc_get(&vc0, vc1.v[i].dev);
		same = p != NULL && p->seq == vc1.v[i].seq;
	}
	expect(same, "clock after prune", "boundary clock changed");
	expect(hc_store_db_bytes(s, &bytes) && bytes > 0, "db bytes", "zero");
	hc_buf after;
	hc_buf_init(&after, 65536u);
	state_text(s, &after);
	expect(before.len == after.len && memcmp(before.data, after.data, before.len) == 0,
		"state unchanged by prune", "state tables moved");

	/* later events fold over the snapshot baseline */
	char pay[512];
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":100,\"reason\":\"found\"}",
		K0, L0);
	emit(s, MS, "stock.in", pay);
	expect_row(s, "SELECT qty FROM stock_level WHERE kind_id = '" K0 "' AND location_id = '" L0 "'",
		"900\n", "delta over baseline");
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":700,\"counted_on\":\"2026-12-02\"}",
		K0, L0);
	emit(s, MS + 10u, "stock.count", pay);
	expect_row(s, "SELECT qty FROM stock_level WHERE kind_id = '" K0 "' AND location_id = '" L0 "'",
		"700\n", "count over baseline");
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"bulk\","
		"\"pack_size\":250,\"pack_unit\":null}", K0);
	emit(s, MS + 20u, "kind.upsert", pay);
	expect_row(s, "SELECT pack_size, COALESCE(pack_unit, '\\N') FROM kind WHERE id = '" K0 "'",
		"250\t\\N\n", "record fields over baseline");
	(void)snprintf(pay, sizeof(pay), "{\"lot\":\"%s\",\"on\":\"2026-12-03\"}", LOT1);
	emit(s, MS + 30u, "lot.open", pay);
	expect_row(s, "SELECT qty_initial, batch_code, opened_on FROM lot WHERE id = '" LOT1 "'",
		"300\tSUG-1\t2026-12-03\n", "lot over baseline");
	(void)snprintf(pay, sizeof(pay),
		"{\"unit\":\"%s\",\"to\":\"%s\",\"status\":\"needs-service\"}", UNIT0, L1);
	emit(s, MS + 40u, "unit.move", pay);
	expect_row(s, "SELECT serial, status, current_location_id FROM unit WHERE id = '" UNIT0 "'",
		"SN-1\tneeds-service\t" L1 "\n", "unit over baseline");
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"status\":\"partially delivered\"}", O0);
	emit(s, MS + 50u, "order.update", pay);
	expect_row(s, "SELECT \"on\", status, currency FROM purchase_order WHERE id = '" O0 "'",
		"2026-12-01\tpartially delivered\tEUR\n", "order over baseline");
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"decision\":\"reject\",\"note\":\"no\"}", P0);
	emit(s, MS + 60u, "proposal.decide", pay);
	expect_row(s, "SELECT status, title FROM proposal WHERE id = '" P0 "'",
		"rejected\tSetup\n", "proposal over baseline");
	expect_row(s, "SELECT state, choice FROM conflict WHERE id = '" C0 "'",
		"resolved\tkeep\n", "conflict.resolve");

	hc_buf_free(&before);
	hc_buf_free(&after);
	hc_store_close(s);
}

static void test_adopt(const char *dir)
{
	char snap[512], err[256];
	hc_store *a = open_store(DEV_A, 1, true);
	hc_store *b = open_store(DEV_B, 2, true);
	if(a == NULL || b == NULL) {
		return;
	}
	setup(a);
	/* a snapshot row longer than the 64 KiB compressed chunk and holding a
	 * string longer than a small arena chunk: a proposal's item list, a long
	 * note (found by the week profile's set-up proposal in the growth run) */
	{
		const size_t big = 70000u;
		char *text = malloc(big + 128u);
		char *pay = malloc(big + 256u);
		if(text != NULL && pay != NULL) {
			memset(text, 'a', big);
			text[big] = '\0';
			(void)snprintf(pay, big + 256u,
				"{\"id\":\"%s\",\"text\":\"%s\"}", N0, text);
			emit(a, 1500u, "note.upsert", pay);
		}
		free(text);
		free(pay);
	}
	(void)snprintf(snap, sizeof(snap), "%s/snap-adopt.hcs", dir);
	expect(hc_store_snapshot_write(a, snap, err, sizeof(err)), "snapshot_write",
		err);
	/* b has an event of its own, not covered by a's snapshot clock */
	char pay[256];
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":100,\"reason\":\"consumed\"}",
		K0, L0);
	emit(b, MS + 100u, "stock.out", pay);
	expect(hc_store_snapshot_adopt(b, snap, 0, err, sizeof(err)),
		"snapshot_adopt", err);
	expect_row(b, "SELECT qty FROM stock_level WHERE kind_id = '" K0 "' AND location_id = '" L0 "'",
		"700\n", "adopted baseline plus local event");
	expect_row(b, "SELECT batch_code FROM lot WHERE id = '" LOT1 "'",
		"SUG-1\n", "adopted lot");
	expect_row(b, "SELECT length(text) FROM note WHERE id = '" N0 "'",
		"70000\n", "adopted long row");
	expect_row(b, "SELECT count(*) FROM event", "1\n", "local event kept");
	expect(hc_store_has_snapshot(b), "adopt sets boundary", "no boundary");
	hc_vc vc;
	hc_store_vc(b, &vc);
	expect(hc_vc_get(&vc, DEV_A) != NULL && hc_vc_get(&vc, DEV_A)->seq > 0,
		"adopted clock", "no prefix for a");
	expect(hc_vc_get(&vc, DEV_B) != NULL && hc_vc_get(&vc, DEV_B)->seq == 1,
		"retained local prefix", "no prefix for b");
	/* a bad file refuses and changes nothing */
	char bad[512];
	(void)snprintf(bad, sizeof(bad), "%s/snap-bad.hcs", dir);
	FILE *f = fopen(bad, "wb");
	if(f != NULL) {
		(void)fwrite("not a snapshot", 1u, 14u, f);
		(void)fclose(f);
	}
	expect(!hc_store_snapshot_adopt(b, bad, 0, err, sizeof(err)),
		"bad snapshot refused", "accepted");
	expect_row(b, "SELECT qty FROM stock_level WHERE kind_id = '" K0 "' AND location_id = '" L0 "'",
		"700\n", "bad file left state alone");
	hc_store_close(a);
	hc_store_close(b);
}

static void test_collision(const char *dir)
{
	char err[256], snap[512];
	hc_store *a = open_store(DEV_A, 1, true);
	hc_store *b = open_store(DEV_A, 1, true);
	hc_store *c = open_store(DEV_A, 1, true);
	if(a == NULL || b == NULL || c == NULL) {
		return;
	}
	char pay1[256], pay2[256];
	(void)snprintf(pay1, sizeof(pay1),
		"{\"id\":\"%s\",\"entity\":\"kind\",\"entity_id\":\"%s\",\"text\":\"one\"}",
		N0, K0);
	(void)snprintf(pay2, sizeof(pay2),
		"{\"id\":\"%s\",\"entity\":\"kind\",\"entity_id\":\"%s\",\"text\":\"two\"}",
		N0, K0);
	emit(a, MS, "note.upsert", pay1);
	emit(b, MS + 5u, "note.upsert", pay2);
	hc_sync_event ev;
	char env[1024];
	expect(hc_store_walk_start(b) && hc_store_walk_next(b, &ev) == 1,
		"walk b", "no event");
	(void)snprintf(env, sizeof(env), "%.*s", (int)ev.len, ev.json);
	ev.json = env;
	ev.len = strlen(env);
	hc_store_walk_end(b);
	expect(hc_store_apply(a, &ev, 1) == 0, "collision apply", "kept as new");
	expect_row(a, "SELECT count(*) FROM conflict", "1\n", "collision recorded");
	expect_row(a, "SELECT kind, state FROM conflict", "sequence_collision\topen\n",
		"collision row");
	expect_row(a, "SELECT text FROM note WHERE id = '" N0 "'", "one\n",
		"original event kept");
	hc_arena ar;
	hc_view_query q;
	const hc_view_conflict *rows = NULL;
	size_t n = 0, total = 0;
	memset(&q, 0, sizeof(q));
	expect(hc_arena_init(&ar, 64u * 1024u, 256u * 1024u)
		&& hc_view_conflicts(a, &q, &ar, &rows, &n, &total) && total == 1
		&& n == 1 && strcmp(rows[0].kind, "sequence_collision") == 0
		&& strcmp(rows[0].state, "open") == 0, "conflict view", "missing row");
	char cid[64];
	expect(n == 1 && strcmp(rows[0].id, "") != 0, "conflict id", "empty");
	if(n == 1) {
		(void)snprintf(cid, sizeof(cid), "%s", rows[0].id);
	}
	else {
		cid[0] = '\0';
	}
	hc_arena_free(&ar);
	char err2[256];
	expect(hc_action_conflict_resolve(a, MS + 100u, cid, "recount", "checked",
		err2, sizeof(err2)), "conflict.resolve action", err2);
	expect_row(a, "SELECT state, choice, note FROM conflict",
		"resolved\trecount\tchecked\n", "collision resolved");
	/* snapshot carries the conflict row too */
	(void)snprintf(snap, sizeof(snap), "%s/snap-conflict.hcs", dir);
	expect(hc_store_snapshot_write(a, snap, err, sizeof(err)),
		"snapshot conflict", err);
	expect(hc_store_snapshot_adopt(c, snap, 0, err, sizeof(err)),
		"adopt conflict snapshot", err);
	expect_row(c, "SELECT state, choice FROM conflict",
		"resolved\trecount\n", "conflict through snapshot");
	hc_store_close(a);
	hc_store_close(b);
	hc_store_close(c);
}

int main(int argc, char **argv)
{
	const char *dir = (argc > 1) ? argv[1] : ".";

	test_snapshot_roundtrip(dir);
	test_adopt(dir);
	test_collision(dir);
	if(failures != 0) {
		(void)printf("snapshot: %d failure(s)\n", failures);
		return 1;
	}
	(void)state_same;
	(void)printf("snapshot: write, prune, fold over baseline, adopt, collision — all pass\n");
	return 0;
}
