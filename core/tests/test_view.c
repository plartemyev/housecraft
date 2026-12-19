/* test_view.c — the read side of the store (hc_view.h) and the stock entry
 * actions (hc_action.h): localized names with the fallback chain of 09 §4,
 * kind stock levels and unit counts, pages and totals, lookup by name,
 * alias and code, counts, receipts, write-offs and moves that check their
 * references and fold, and where a kind is (stock levels, lots and units).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_action.h"
#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_identity.h"
#include "hc_seal.h"
#include "hc_store.h"
#include "hc_view.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define U(a, b) "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c" #a #b
#define K0 U(1, 0)
#define K1 U(1, 1)
#define K2 U(1, 2)
#define K3 U(1, 3)
#define K4 U(1, 4)
#define L0 U(2, 0)
#define L1 U(2, 1)
#define L2 U(2, 2)
#define L3 U(2, 3)
#define LOT1 U(3, 0)
#define D0 U(3, 1)
#define DL0 U(3, 2)
#define UNIT0 U(3, 3)
#define ALIAS0 U(3, 4)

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

static hc_store *open_store(void)
{
	hc_store *s = NULL;
	hc_identity id;
	char err[256];
	unsigned char seed[HC_IDENTITY_SEED];

	memset(seed, 7, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))) {
		fail("the store", err);
		return NULL;
	}
	if(!hc_store_set_identity(s, &id)) {
		fail("hc_store_set_identity", hc_store_error(s));
		hc_store_close(s);
		return NULL;
	}
	return s;
}

static void add_names(hc_store *s, const char *entity, const char *id,
	const char *en, const char *ru)
{
	char pay[512];

	(void)snprintf(pay, sizeof(pay),
		"{\"entity\":\"%s\",\"entity_id\":\"%s\",\"field\":\"name\","
		"\"lang\":\"en\",\"text\":\"%s\"}", entity, id, en);
	if(en != NULL) emit(s, 100u, "translation.upsert", pay);
	if(ru != NULL) {
		(void)snprintf(pay, sizeof(pay),
			"{\"entity\":\"%s\",\"entity_id\":\"%s\",\"field\":\"name\","
			"\"lang\":\"ru\",\"text\":\"%s\"}", entity, id, ru);
		emit(s, 101u, "translation.upsert", pay);
	}
}

static bool setup(hc_store *s)
{
	char pay[512];
	static const char loc_insert[] =
		"{\"id\":\"%s\",\"code\":\"%s\",\"type\":\"room\",\"is_inbox\":%s}";
	static const char kind_insert[] =
		"{\"id\":\"%s\",\"base_unit\":\"%s\",\"tracking\":\"%s\"}";

	(void)snprintf(pay, sizeof(pay), loc_insert, L0, "B-02", "false");
	emit(s, 1000u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay), loc_insert, L1, "B-01", "true");
	emit(s, 1001u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay), loc_insert, L2, "B-03", "false");
	emit(s, 1002u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay), loc_insert, L3, "B-04", "false");
	emit(s, 1003u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay), "{\"id\":\"%s\"}", L3);
	emit(s, 1004u, "location.delete", pay);
	add_names(s, "location", L1, "Inbox", "Входящие");
	/* L0 and L2 deliberately have no translation. */

	(void)snprintf(pay, sizeof(pay), kind_insert, K0, "g", "bulk");
	emit(s, 2000u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay), kind_insert, K1, "g", "lot");
	emit(s, 2001u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay), kind_insert, K2, "pc", "unit");
	emit(s, 2002u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay), kind_insert, K3, "ml", "bulk");
	emit(s, 2003u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay), kind_insert, K4, "g", "bulk");
	emit(s, 2004u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay), "{\"id\":\"%s\"}", K4);
	emit(s, 2005u, "kind.delete", pay);
	add_names(s, "kind", K0, "Flour", "Мука");
	add_names(s, "kind", K1, "Sugar", NULL);
	add_names(s, "kind", K2, "Drill", "Дрель");
	/* K3 deliberately has no translation; K4 is deleted. */
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind_id\":\"%s\",\"scheme\":\"gtin\","
		"\"value\":\"4600000000001\"}", ALIAS0, K0);
	emit(s, 2100u, "kind_alias.upsert", pay);

	/* K0: 1000 in at L0, 250 out, 500 in at L1 -> 1250 over two places. */
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":1000,\"reason\":\"found\"}",
		K0, L0);
	emit(s, 3000u, "stock.in", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":250,\"reason\":\"consumed\"}",
		K0, L0);
	emit(s, 3001u, "stock.out", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"loc\":\"%s\",\"qty\":500,\"reason\":\"found\"}",
		K0, L1);
	emit(s, 3002u, "stock.in", pay);
	/* K1: a lot of 300 at L2. */
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"kind_id\":\"%s\",\"qty_initial\":300}", LOT1, K1);
	emit(s, 3100u, "lot.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"kind\":\"%s\",\"lot\":\"%s\",\"loc\":\"%s\",\"qty\":300,"
		"\"reason\":\"production\"}", K1, LOT1, L2);
	emit(s, 3101u, "stock.in", pay);
	/* K2: one delivered unit, in the inbox until it is moved. */
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"on\":\"2026-12-17\",\"inbox\":\"%s\"}", D0, L1);
	emit(s, 3200u, "delivery.record", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"delivery_id\":\"%s\",\"kind_id\":\"%s\",\"qty\":1,"
		"\"unit\":{\"id\":\"%s\",\"serial\":\"SN-1\"}}", DL0, D0, K2, UNIT0);
	emit(s, 3201u, "delivery_line.upsert", pay);
	return true;
}

static hc_view_query query_ru(void)
{
	hc_view_query q;

	memset(&q, 0, sizeof(q));
	q.langs[0] = "ru";
	q.langs[1] = "en";
	q.n_langs = 2;
	return q;
}

static const hc_view_kind *find_kind_row(const hc_view_kind *rows, size_t n,
	const char *id)
{
	for(size_t i = 0; i < n; i++) {
		if(strcmp(rows[i].id, id) == 0) {
			return &rows[i];
		}
	}
	return NULL;
}

static void test_kinds(hc_store *s)
{
	hc_arena a;
	const hc_view_kind *rows = NULL;
	size_t n = 0, total = 0;
	hc_view_query q = query_ru();

	(void)hc_arena_init(&a, 16u * 1024u, 512u * 1024u);
	q.limit = 0;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total), "hc_view_kinds",
		hc_store_error(s));
	expect(total == 4u && n == 4u, "kinds page", "not four live kinds");
	const hc_view_kind *r = find_kind_row(rows, n, K0);
	expect(r != NULL, "K0 in the page", "missing");
	if(r != NULL) {
		expect(strcmp(r->name, "Мука") == 0 && strcmp(r->name_lang, "ru") == 0,
			"K0 name in Russian", r->name);
		expect(r->on_hand == 1250 && r->places == 2u, "K0 on hand",
			"not 1250 over two places");
		expect(strcmp(r->base_unit, "g") == 0 && strcmp(r->tracking, "bulk") == 0,
			"K0 unit and tracking", "wrong");
	}
	r = find_kind_row(rows, n, K1);
	expect(r != NULL && strcmp(r->name, "Sugar") == 0
		&& strcmp(r->name_lang, "en") == 0 && r->on_hand == 300,
		"K1 falls back to English", "wrong name or stock");
	r = find_kind_row(rows, n, K2);
	expect(r != NULL && strcmp(r->name, "Дрель") == 0 && r->on_hand == 1
		&& r->places == 1u, "K2 unit kind counts its units",
		"wrong name, count or places");
	r = find_kind_row(rows, n, K3);
	expect(r != NULL && strcmp(r->name, K3) == 0 && r->name_lang[0] == '\0',
		"K3 without a translation shows its id", "wrong fallback");
	expect(find_kind_row(rows, n, K4) == NULL, "a deleted kind is not listed",
		"K4 is in the page");
	hc_arena_free(&a);

	/* English preferred, then a locale with no translation at all. */
	(void)hc_arena_init(&a, 16u * 1024u, 512u * 1024u);
	q = query_ru();
	q.langs[0] = "en";
	q.langs[1] = "ru";
	q.n_langs = 2;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total), "kinds in English",
		hc_store_error(s));
	r = find_kind_row(rows, n, K0);
	expect(r != NULL && strcmp(r->name, "Flour") == 0
		&& strcmp(r->name_lang, "en") == 0, "K0 name in English", "wrong name");
	hc_arena_free(&a);

	(void)hc_arena_init(&a, 16u * 1024u, 512u * 1024u);
	memset(&q, 0, sizeof(q));
	q.langs[0] = "de";
	q.n_langs = 1;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total), "kinds falling back",
		hc_store_error(s));
	r = find_kind_row(rows, n, K0);
	expect(r != NULL && strcmp(r->name, "Flour") == 0,
		"a language with no translation falls back to English", "wrong name");
	hc_arena_free(&a);

	/* Pages: two at a time, ordered by the name the locale picks: the
	 * untranslated K3 (its id), then Sugar, Дрель and Мука. */
	(void)hc_arena_init(&a, 16u * 1024u, 512u * 1024u);
	q = query_ru();
	q.limit = 2;
	q.offset = 0;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total), "kinds page one",
		hc_store_error(s));
	expect(n == 2u && total == 4u && strcmp(rows[0].id, K3) == 0
		&& strcmp(rows[1].id, K1) == 0, "kinds page one rows", "wrong page");
	hc_arena_free(&a);

	(void)hc_arena_init(&a, 16u * 1024u, 512u * 1024u);
	q.offset = 2;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total), "kinds page two",
		hc_store_error(s));
	expect(n == 2u && total == 4u && strcmp(rows[0].id, K2) == 0
		&& strcmp(rows[1].id, K0) == 0, "kinds page two rows", "wrong page");
	hc_arena_free(&a);
}

static void test_locations(hc_store *s)
{
	hc_arena a;
	const hc_view_location *rows = NULL;
	size_t n = 0, total = 0;
	hc_view_query q = query_ru();

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_locations(s, &q, &a, &rows, &n, &total), "hc_view_locations",
		hc_store_error(s));
	expect(n == 3u && total == 3u, "locations page", "not three live locations");
	if(n == 3u) {
		expect(strcmp(rows[0].code, "B-01") == 0 && rows[0].is_inbox
			&& strcmp(rows[0].name, "Входящие") == 0,
			"loc B-01 first, inbox, Russian name", "wrong row");
		expect(strcmp(rows[1].id, L0) == 0 && strcmp(rows[1].name, L0) == 0
			&& rows[1].name_lang[0] == '\0',
			"loc L0 without a translation shows its id", "wrong fallback");
		expect(strcmp(rows[2].id, L2) == 0 && strcmp(rows[2].code, "B-03") == 0,
			"loc L2 third", "wrong order");
	}
	hc_arena_free(&a);
}

static void test_find(hc_store *s)
{
	hc_arena a;
	hc_view_query q = query_ru();
	char id[64];

	(void)hc_arena_init(&a, 4096u, 64u * 1024u);
	expect(hc_view_find_kind(s, &q, "мука", id, sizeof(id))
		&& strcmp(id, K0) == 0, "find a kind by Russian name, any case",
		"did not find K0");
	expect(hc_view_find_kind(s, &q, "SUGAR", id, sizeof(id))
		&& strcmp(id, K1) == 0, "find a kind by English name, any case",
		"did not find K1");
	expect(hc_view_find_kind(s, &q, "4600000000001", id, sizeof(id))
		&& strcmp(id, K0) == 0, "find a kind by alias", "did not find K0");
	expect(!hc_view_find_kind(s, &q, "nothing of that name", id, sizeof(id)),
		"a missing kind", "was found");
	expect(hc_view_find_location(s, "b-01", id, sizeof(id))
		&& strcmp(id, L1) == 0, "find a location by code, any case",
		"did not find L1");
	expect(hc_view_find_location(s, "кладовая", id, sizeof(id)) == false,
		"a missing location", "was found");
	expect(hc_view_find_location(s, "входящие", id, sizeof(id))
		&& strcmp(id, L1) == 0, "find a location by Russian name",
		"did not find L1");
	expect(!hc_view_find_location(s, "b-04", id, sizeof(id)),
		"a deleted location", "was found");
	hc_arena_free(&a);
}

static void expect_level(hc_store *s, const char *kind, const char *lot,
	const char *loc, long long want, const char *what)
{
	char sql[512], expect_text[32];
	hc_buf out;

	(void)snprintf(sql, sizeof(sql),
		"SELECT qty FROM stock_level WHERE kind_id = '%s'"
		" AND lot_id = '%s' AND location_id = '%s'", kind, lot, loc);
	const int w = snprintf(expect_text, sizeof(expect_text), "%lld\n", want);
	if(!hc_buf_init(&out, 256u)) {
		fail(what, "out of memory");
		return;
	}
	const bool ok = hc_store_dump(s, sql, &out) && w > 0
		&& out.len == (size_t)w && memcmp(out.data, expect_text, (size_t)w) == 0;
	if(!ok) {
		char seen[128];
		size_t copy = out.len < sizeof(seen) - 1u ? out.len : sizeof(seen) - 1u;
		if(out.data != NULL) {
			memcpy(seen, out.data, copy);
		}
		seen[copy] = '\0';
		char why[256];
		(void)snprintf(why, sizeof(why), "wanted %lld, got '%s'", want, seen);
		fail(what, why);
	}
	hc_buf_free(&out);
}

static void test_count_action(hc_store *s)
{
	char err[256];
	hc_store_stats before, after;
	hc_arena a;
	const hc_view_kind *rows = NULL;
	size_t n = 0, total = 0;
	hc_view_query q = query_ru();

	hc_store_info(s, &before);
	expect(!hc_action_count(s, 5000u, K0, NULL, L0, 42, "not-a-date",
		err, sizeof(err)) && err[0] != '\0', "a count with a bad date",
		"was accepted");
	expect(!hc_action_count(s, 5000u, "no-such-kind", NULL, L0, 42,
		"2026-12-19", err, sizeof(err)) && err[0] != '\0',
		"a count of an unknown kind", "was accepted");
	expect(!hc_action_count(s, 5000u, K0, LOT1, L0, 42, "2026-12-19",
		err, sizeof(err)) && err[0] != '\0',
		"a count whose lot belongs to another kind", "was accepted");
	expect(!hc_action_count(s, 5000u, K0, NULL, L0, -1, "2026-12-19",
		err, sizeof(err)) && err[0] != '\0',
		"a negative count", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events, "refused counts write nothing", "an event was kept");

	expect(hc_action_count(s, 5000u, K0, NULL, L0, 700, "2026-12-19",
		err, sizeof(err)), "hc_action_count", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 1u, "a count is one event", "wrong count");
	expect_level(s, K0, "", L0, 700, "the count folds to the level");
	/* (700 at L0, 500 at L1) */
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total), "kinds after a count",
		hc_store_error(s));
	const hc_view_kind *r = find_kind_row(rows, n, K0);
	expect(r != NULL && r->on_hand == 1200, "on hand after the count",
		"not 1200");
	hc_arena_free(&a);
}

static void test_stock_actions(hc_store *s)
{
	char err[256];
	hc_store_stats before, after;
	hc_arena a;
	const hc_view_kind *rows = NULL;
	size_t n = 0, total = 0;
	hc_view_query q = query_ru();

	hc_store_info(s, &before);
	expect(!hc_action_stock_in(s, 6000u, K0, NULL, L0, 10, "consumed",
		err, sizeof(err)) && err[0] != '\0', "an in with an out reason",
		"was accepted");
	expect(!hc_action_stock_in(s, 6000u, K0, NULL, L0, 0, "found",
		err, sizeof(err)) && err[0] != '\0', "a zero stock.in",
		"was accepted");
	expect(!hc_action_stock_in(s, 6000u, K0, NULL, "no-such-loc", 10, "found",
		err, sizeof(err)) && err[0] != '\0', "an in at an unknown location",
		"was accepted");
	expect(!hc_action_stock_out(s, 6000u, K0, LOT1, L0, 10, "consumed",
		err, sizeof(err)) && err[0] != '\0', "an out with another kind's lot",
		"was accepted");
	expect(!hc_action_stock_out(s, 6000u, K0, NULL, L0, -5, "consumed",
		err, sizeof(err)) && err[0] != '\0', "a negative stock.out",
		"was accepted");
	expect(!hc_action_move(s, 6000u, K0, NULL, L0, L0, 10,
		err, sizeof(err)) && err[0] != '\0', "a move to the same location",
		"was accepted");
	expect(!hc_action_move(s, 6000u, K0, NULL, L0, "no-such-loc", 10,
		err, sizeof(err)) && err[0] != '\0', "a move to an unknown location",
		"was accepted");
	expect(!hc_action_move(s, 6000u, K0, NULL, L0, L1, 0,
		err, sizeof(err)) && err[0] != '\0', "a zero move", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events, "refused stock actions write nothing",
		"an event was kept");

	expect(hc_action_move(s, 6001u, K0, NULL, L0, L1, 200, err, sizeof(err)),
		"hc_action_move", err);
	expect(hc_action_stock_out(s, 6002u, K0, NULL, L1, 100, "consumed",
		err, sizeof(err)), "hc_action_stock_out", err);
	expect(hc_action_stock_in(s, 6003u, K0, NULL, L0, 50, "found",
		err, sizeof(err)), "hc_action_stock_in", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 3u,
		"each stock change is one event", "wrong event count");
	expect_level(s, K0, "", L0, 550, "the move, out and in at L0");
	expect_level(s, K0, "", L1, 600, "the move and out at L1");

	expect(hc_action_move(s, 6004u, K1, LOT1, L2, L0, 100, err, sizeof(err)),
		"a move of a lot", err);
	expect_level(s, K1, LOT1, L2, 200, "the lot leaves L2");
	expect_level(s, K1, LOT1, L0, 100, "the lot arrives at L0");

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total),
		"kinds after stock changes", hc_store_error(s));
	const hc_view_kind *r = find_kind_row(rows, n, K0);
	expect(r != NULL && r->on_hand == 1150 && r->places == 2u,
		"on hand after the stock changes", "not 1150 over two places");
	hc_arena_free(&a);
}

static void test_stock_view(hc_store *s)
{
	hc_arena a;
	const hc_view_stock_row *rows = NULL;
	size_t n = 0, total = 0;
	hc_view_query q = query_ru();

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_stock(s, &q, K0, &a, &rows, &n, &total),
		"hc_view_stock K0", hc_store_error(s));
	expect(n == 2u && total == 2u, "K0 stock rows", "not two places");
	if(n == 2u) {
		expect(strcmp(rows[0].location_id, L1) == 0
			&& strcmp(rows[0].location_code, "B-01") == 0
			&& strcmp(rows[0].location_name, "Входящие") == 0
			&& strcmp(rows[0].location_name_lang, "ru") == 0
			&& rows[0].qty == 600 && rows[0].lot_id[0] == '\0'
			&& rows[0].unit_id[0] == '\0',
			"K0 first place in code order", "wrong row");
		expect(strcmp(rows[1].location_id, L0) == 0
			&& strcmp(rows[1].location_code, "B-02") == 0
			&& strcmp(rows[1].location_name, L0) == 0
			&& rows[1].location_name_lang[0] == '\0'
			&& rows[1].qty == 550,
			"K0 second place falls back to the id", "wrong row");
	}
	hc_arena_free(&a);

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_stock(s, &q, K1, &a, &rows, &n, &total),
		"hc_view_stock K1", hc_store_error(s));
	expect(n == 2u && total == 2u, "K1 lot rows", "not two places");
	if(n == 2u) {
		expect(strcmp(rows[0].location_id, L0) == 0
			&& strcmp(rows[0].lot_id, LOT1) == 0 && rows[0].qty == 100,
			"K1 lot at L0", "wrong row");
		expect(strcmp(rows[1].location_id, L2) == 0
			&& strcmp(rows[1].lot_id, LOT1) == 0 && rows[1].qty == 200,
			"K1 lot at L2", "wrong row");
	}
	hc_arena_free(&a);

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_stock(s, &q, K2, &a, &rows, &n, &total),
		"hc_view_stock K2 units", hc_store_error(s));
	expect(n == 1u && total == 1u, "K2 unit row", "not one unit");
	if(n == 1u) {
		expect(strcmp(rows[0].unit_id, UNIT0) == 0
			&& strcmp(rows[0].lot_id, "") == 0
			&& strcmp(rows[0].location_id, L1) == 0
			&& strcmp(rows[0].location_code, "B-01") == 0
			&& strcmp(rows[0].unit_serial, "SN-1") == 0
			&& strcmp(rows[0].unit_status, "ok") == 0
			&& rows[0].qty == 1,
			"K2 unit in the inbox", "wrong row");
	}
	hc_arena_free(&a);

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_stock(s, &q, K3, &a, &rows, &n, &total),
		"hc_view_stock K3", hc_store_error(s));
	expect(n == 0u && total == 0u, "a kind with no stock",
		"rows or total not zero");
	hc_arena_free(&a);

	/* Paging: the second place of K0 alone. */
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 1;
	q.offset = 1;
	expect(hc_view_stock(s, &q, K0, &a, &rows, &n, &total),
		"hc_view_stock page two", hc_store_error(s));
	expect(n == 1u && total == 2u && strcmp(rows[0].location_id, L0) == 0
		&& rows[0].qty == 550, "K0 second page", "wrong page");
	hc_arena_free(&a);
}

int main(void)
{
	hc_store *s;

	if(!hc_seal_init()) {
		(void)printf("FAIL hc_seal_init: libsodium did not initialise\n");
		return 1;
	}
	s = open_store();
	if(s != NULL) {
		(void)setup(s);
		test_kinds(s);
		test_locations(s);
		test_find(s);
		test_count_action(s);
		test_stock_actions(s);
		test_stock_view(s);
		hc_store_close(s);
	}
	if(failures == 0) {
		(void)printf("view: names, pages, lookup, stock actions and places — all pass\n");
		return 0;
	}
	(void)printf("view: %d failure(s)\n", failures);
	return 1;
}
