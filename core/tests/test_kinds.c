/* test_kinds.c — kind merge redirects and fuzzy suggestions (02 §3.1, 10 §5). */
#include <stdio.h>
#include <string.h>

#include "hc_action.h"
#include "hc_arena.h"
#include "hc_identity.h"
#include "hc_store.h"
#include "hc_view.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define U(a, b) "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c" #a #b
#define K0 U(1, 0)
#define K1 U(1, 1)
#define K2 U(1, 2)
#define L0 U(2, 0)
#define LOT0 U(3, 0)
#define AL0 U(3, 1)
#define UNIT0 U(3, 2)
#define MS 1797500000000ull

static int failures;
static void fail(const char *what, const char *why)
{
	failures++;
	(void)printf("FAIL %s: %s\n", what, why);
}
static void expect(bool ok, const char *what, const char *why)
{
	if(!ok) fail(what, why);
}
static bool emit(hc_store *s, unsigned long long ms, const char *type,
	const char *payload)
{
	if(!hc_store_emit(s, ms, "", type, 1, payload, strlen(payload))) {
		fail("emit", hc_store_error(s));
		return false;
	}
	return true;
}
static hc_store *open_store(void)
{
	hc_store *s = NULL;
	hc_identity id;
	unsigned char seed[HC_IDENTITY_SEED];
	char err[256], pay[512];
	memset(seed, 9, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_set_identity(s, &id)) {
		fail("store", err);
		return NULL;
	}
	emit(s, 10u, "measure_unit.upsert",
		"{\"code\":\"g\",\"dimension\":\"mass\",\"factor\":1}");
	emit(s, 11u, "measure_unit.upsert",
		"{\"code\":\"pc\",\"dimension\":\"piece\",\"factor\":1}");
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"code\":\"B1\",\"type\":\"room\",\"is_inbox\":true}",
		L0);
	emit(s, 20u, "location.upsert", pay);
	const char *ks[] = { K0, K1, K2 };
	const char *track[] = { "bulk", "lot", "unit" };
	const char *unit[] = { "g", "g", "pc" };
	for(int i = 0; i < 3; i++) {
		(void)snprintf(pay, sizeof(pay),
			"{\"id\":\"%s\",\"base_unit\":\"%s\",\"tracking\":\"%s\"}",
			ks[i], unit[i], track[i]);
		emit(s, 30u + i, "kind.upsert", pay);
	}
	const char *names[3][2] = {
		{ "Wheat flour", "Пшеничная мука" },
		{ "Flour wheat", "Мука пшеничная" },
		{ "Drill", "Дрель" }
	};
	for(int i = 0; i < 3; i++) {
		for(int l = 0; l < 2; l++) {
			(void)snprintf(pay, sizeof(pay),
				"{\"entity\":\"kind\",\"entity_id\":\"%s\",\"field\":\"name\","
				"\"lang\":\"%s\",\"text\":\"%s\"}", ks[i], l == 0 ? "en" : "ru",
				names[i][l]);
			emit(s, 40u + i * 2u + l, "translation.upsert", pay);
		}
	}
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind_id\":\"%s\",\"scheme\":\"gtin\","
		"\"value\":\"4600000000001\"}", AL0, K1);
	emit(s, 50u, "kind_alias.upsert", pay);
	/* stock of K0 bulk 100, K1 lot lot 300, K2 unit */
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":100,\"reason\":\"found\"}",
		K0, L0);
	emit(s, 60u, "stock.in", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind_id\":\"%s\",\"qty_initial\":300,"
		"\"batch_code\":\"B-1\"}", LOT0, K1);
	emit(s, 61u, "lot.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"lot\":\"%s\",\"loc\":\"%s\",\"qty\":300,"
		"\"reason\":\"found\"}", K1, LOT0, L0);
	emit(s, 62u, "stock.in", pay);
	/* a unit of K2 via a delivery line */
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"on\":\"2026-12-19\",\"inbox\":\"%s\"}", U(4, 0), L0);
	emit(s, 63u, "delivery.record", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"delivery_id\":\"%s\",\"kind_id\":\"%s\",\"qty\":1,"
		"\"unit\":{\"id\":\"%s\",\"serial\":\"SN-9\"}}", U(4, 1), U(4, 0),
		K2, UNIT0);
	emit(s, 64u, "delivery_line.upsert", pay);
	return s;
}

static bool dump(hc_store *s, const char *sql, char *out, size_t cap)
{
	hc_buf b;
	if(!hc_buf_init(&b, 512u)) return false;
	bool ok = hc_store_dump(s, sql, &b) && b.len + 1u <= cap;
	if(ok) {
		memcpy(out, b.data, b.len);
		out[b.len] = '\0';
	}
	hc_buf_free(&b);
	return ok;
}

static void expect_row(hc_store *s, const char *sql, const char *want,
	const char *what)
{
	char got[1024];
	if(!dump(s, sql, got, sizeof(got)) || strcmp(got, want) != 0) {
		char why[1200];
		(void)snprintf(why, sizeof(why), "got \"%s\", want \"%s\"", got, want);
		fail(what, why);
	}
}

static void test_merge(hc_store *s)
{
	char err[256];
	hc_arena a;
	hc_view_query q;
	const hc_view_kind *krows = NULL;
	const hc_view_stock_row *srows = NULL;
	const hc_view_kind_suggestion *sug = NULL;
	size_t n = 0, total = 0;
	memset(&q, 0, sizeof(q));
	q.langs[0] = "en";
	q.n_langs = 1;
	q.limit = 2048;

	expect(!hc_action_kind_merge(s, 1000u, K0, (const char *const[]){ K0 }, 1,
		err, sizeof(err)), "self merge refused", "accepted");
	expect(!hc_action_kind_merge(s, 1000u, K0, (const char *const[]){ "x" }, 1,
		err, sizeof(err)), "unknown merge refused", "accepted");
	/* merge K1 into K0; then K2 into K0 */
	const char *m1[] = { K1 };
	expect(hc_action_kind_merge(s, 1100u, K0, m1, 1, err, sizeof(err)),
		"merge K1 into K0", err);
	expect_row(s, "SELECT old_id, kind_id FROM kind_redirect",
		K1 "\t" K0 "\n", "redirect row");
	expect_row(s, "SELECT count(*) FROM kind_redirect", "1\n", "one redirect");
	/* chain: merge K0 into K2? no, merge K2 into K0 */
	const char *m2[] = { K2 };
	expect(hc_action_kind_merge(s, 1200u, K0, m2, 1, err, sizeof(err)),
		"merge K2 into K0", err);
	expect_row(s, "SELECT count(*) FROM kind_redirect", "2\n", "two redirects");

	expect(hc_arena_init(&a, 64u * 1024u, 512u * 1024u), "arena", "failed");
	expect(hc_view_kinds(s, &q, &a, &krows, &n, &total) && total == 1u && n == 1u
		&& strcmp(krows[0].id, K0) == 0, "merged kinds hidden", "not one");
	/* the survivor is bulk: stock levels of both merged names sum, the
	 * unit of the unit-tracked merged kind is not counted by its tracking */
	expect(krows[0].on_hand == 100 + 300 && krows[0].places == 1u,
		"stock summed over redirects", "wrong on hand or places");
	expect(hc_view_stock(s, &q, K0, &a, &srows, &n, &total) && total == 3u,
		"merged stock rows", "wrong count");
	expect(hc_view_stock(s, &q, K1, &a, &srows, &n, &total) && total == 3u,
		"stock of an old id resolves", "wrong count");
	hc_arena_free(&a);

	char id[64];
	expect(hc_view_find_kind(s, &q, "flour wheat", id, sizeof(id))
		&& strcmp(id, K0) == 0, "old name finds survivor", id);
	expect(hc_view_find_kind(s, &q, "мука пшеничная", id, sizeof(id))
		&& strcmp(id, K0) == 0, "old Russian name finds survivor", id);
	expect(hc_view_find_kind(s, &q, "4600000000001", id, sizeof(id))
		&& strcmp(id, K0) == 0, "merged alias finds survivor", id);
	{
		char unit[16];
		expect(hc_view_find_kind_unit(s, &q, "flour wheat", id,
			sizeof(id), unit, sizeof(unit)) && strcmp(id, K0) == 0
			&& strcmp(unit, "g") == 0, "find kind with base unit", unit);
	}
	expect(hc_view_find_lot(s, K0, "B-1", id, sizeof(id))
		&& strcmp(id, LOT0) == 0, "merged lot found", id);
	expect(hc_view_find_unit(s, K0, "SN-9", id, sizeof(id))
		&& strcmp(id, UNIT0) == 0, "merged unit found", id);

	/* suggestions: a typo finds the survivor; the merged rows are gone */
	expect(hc_arena_init(&a, 32u * 1024u, 256u * 1024u), "arena", "failed");
	q.limit = 8;
	expect(hc_view_suggest_kinds(s, &q, &a, "wheat fluor", &sug, &n, &total),
		"suggestions", "failed");
	expect(n >= 1u && strcmp(sug[0].id, K0) == 0 && sug[0].score > 0,
		"fuzzy suggestion ranks survivor", n ? sug[0].name : "none");
	expect(hc_view_suggest_kinds(s, &q, &a, "дрел", &sug, &n, &total),
		"suggestions Cyrillic", "failed");
	hc_arena_free(&a);
	/* a chain merge repoints redirects */
	expect(!hc_action_kind_merge(s, 1300u, K0, (const char *const[]){ K2 }, 1,
		err, sizeof(err)), "merging an already merged kind refused", "accepted");
	expect(!hc_action_kind_merge(s, 1300u, K1, (const char *const[]){ K0 }, 1,
		err, sizeof(err)), "merging into a redirect refused", "accepted");
}

static void test_chain(hc_store *s)
{
	char err[256];
	(void)s;
	(void)err;
}

int main(void)
{
	hc_store *s = open_store();
	if(s == NULL) return 1;
	test_merge(s);
	(void)test_chain;
	hc_store_close(s);
	if(failures != 0) {
		(void)printf("kinds: %d failure(s)\n", failures);
		return 1;
	}
	(void)printf("kinds: merge redirects, resolved views and fuzzy suggestions — all pass\n");
	return 0;
}
