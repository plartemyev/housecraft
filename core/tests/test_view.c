/* test_view.c — the read side of the store (hc_view.h) and the stock entry
 * actions (hc_action.h): localized names with the fallback chain of 09 §4,
 * kind stock levels and unit counts, pages and totals, lookup by name,
 * alias and code, counts, receipts, write-offs and moves that check their
 * references and fold, where a kind is (stock levels, lots and units),
 * accounts and balances, the inbox, a one-item purchase written as one
 * group, transactions, orders, the lookup, opening and moving of lots and
 * units, the wish list, and stock transforms.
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
#define ACC0 U(4, 0)
#define ACC1 U(4, 1)
#define ACC2 U(4, 2)
#define ACC3 U(4, 3)
#define ACC4 U(4, 4)
#define ACC5 U(4, 7)
#define ACC6 U(4, 8)
#define SUP0 U(4, 5)
#define PERSON0 U(4, 6)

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

	/* Money and a supplier for purchase entry: two currencies, open
	 * accounts of both types, one closed account, and a named supplier. */
	emit(s, 2200u, "currency.upsert", "{\"code\":\"EUR\",\"exponent\":2}");
	emit(s, 2201u, "currency.upsert", "{\"code\":\"USD\",\"exponent\":2}");
	static const struct {
		const char *id, *type, *currency, *en, *ru;
		bool closed;
	} accounts[] = {
		{ ACC0, "asset", "EUR", "Cash", "Наличные", false },
		{ ACC1, "expense", "EUR", "Groceries", "Продукты", false },
		{ ACC2, "asset", "USD", "Bank, dollars", "Банк, доллары", false },
		{ ACC3, "expense", "USD", "Groceries, dollars", "Продукты, доллары", false },
		{ ACC4, "asset", "EUR", "Old cash", "Старые наличные", true },
		{ ACC5, "in_transit", "EUR", "In transit", "В пути", false },
		{ ACC6, "in_transit", "USD", "In transit, dollars", "В пути, доллары", false }
	};
	for(size_t i = 0; i < sizeof(accounts) / sizeof(accounts[0]); i++) {
		(void)snprintf(pay, sizeof(pay),
			"{\"id\":\"%s\",\"type\":\"%s\",\"currency\":\"%s\"%s}",
			accounts[i].id, accounts[i].type, accounts[i].currency,
			accounts[i].closed ? ",\"closed_on\":\"2026-01-01\"" : "");
		emit(s, 2210u + i, "account.upsert", pay);
		add_names(s, "account", accounts[i].id, accounts[i].en, accounts[i].ru);
	}
	(void)snprintf(pay, sizeof(pay), "{\"id\":\"%s\"}", SUP0);
	emit(s, 2230u, "supplier.upsert", pay);
	add_names(s, "supplier", SUP0, "The corner shop", "Магазин у дома");
	(void)snprintf(pay, sizeof(pay), "{\"id\":\"%s\"}", PERSON0);
	emit(s, 2240u, "person.upsert", pay);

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
		"{\"id\":\"%s\",\"kind_id\":\"%s\",\"qty_initial\":300,"
		"\"batch_code\":\"SUG-1\"}", LOT1, K1);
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
		expect(strcmp(r->place_name, "Входящие") == 0,
			"K0 place is named in the caller's locale", r->place_name);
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

static void expect_text(hc_store *s, const char *sql, const char *want,
	const char *what)
{
	hc_buf out;
	char seen[512];

	if(!hc_buf_init(&out, 256u)) {
		fail(what, "out of memory");
		return;
	}
	const bool ok = hc_store_dump(s, sql, &out)
		&& out.len == strlen(want) && memcmp(out.data, want, out.len) == 0;
	if(!ok) {
		size_t copy = out.len < sizeof(seen) - 1u ? out.len : sizeof(seen) - 1u;
		if(out.data != NULL) {
			memcpy(seen, out.data, copy);
		}
		seen[copy] = '\0';
		char why[1024];
		(void)snprintf(why, sizeof(why), "wanted '%s', got '%s'", want, seen);
		fail(what, why);
	}
	hc_buf_free(&out);
}

static const hc_view_account *find_account_row(const hc_view_account *rows,
	size_t n, const char *id)
{
	for(size_t i = 0; i < n; i++) {
		if(strcmp(rows[i].id, id) == 0) {
			return &rows[i];
		}
	}
	return NULL;
}

static void test_accounts(hc_store *s)
{
	hc_arena a;
	const hc_view_account *rows = NULL;
	hc_view_account acc;
	hc_view_query q = query_ru();
	size_t n = 0, total = 0;
	char id[64];

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_accounts(s, &q, &a, &rows, &n, &total),
		"hc_view_accounts", hc_store_error(s));
	expect(n == 6u && total == 6u, "open accounts", "not six open accounts");
	const hc_view_account *r = find_account_row(rows, n, ACC0);
	expect(r != NULL && strcmp(r->name, "Наличные") == 0
		&& strcmp(r->name_lang, "ru") == 0 && strcmp(r->type, "asset") == 0
		&& strcmp(r->currency, "EUR") == 0 && r->exponent == 2,
		"ACC0 row", "wrong fields");
	r = find_account_row(rows, n, ACC3);
	expect(r != NULL && strcmp(r->name, "Продукты, доллары") == 0
		&& strcmp(r->type, "expense") == 0
		&& strcmp(r->currency, "USD") == 0, "ACC3 row", "wrong fields");
	expect(find_account_row(rows, n, ACC4) == NULL,
		"a closed account is not listed", "ACC4 is in the page");
	hc_arena_free(&a);

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_find_account(s, &q, &a, "наличные", &acc)
		&& strcmp(acc.id, ACC0) == 0 && acc.exponent == 2,
		"find an account by Russian name, any case", "did not find ACC0");
	hc_arena_free(&a);
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_find_account(s, &q, &a, "bank, dollars", &acc)
		&& strcmp(acc.id, ACC2) == 0 && strcmp(acc.currency, "USD") == 0,
		"find an account by English name", "did not find ACC2");
	hc_arena_free(&a);
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_find_account(s, &q, &a, ACC1, &acc)
		&& strcmp(acc.id, ACC1) == 0, "find an account by id",
		"did not find ACC1");
	expect(!hc_view_find_account(s, &q, &a, "Old cash", &acc),
		"a closed account", "was found");
	expect(!hc_view_find_account(s, &q, &a, "no such account", &acc),
		"a missing account", "was found");
	hc_arena_free(&a);

	expect(hc_view_inbox(s, id, sizeof(id)) && strcmp(id, L1) == 0,
		"hc_view_inbox", "did not find L1");
}

static void test_purchase(hc_store *s)
{
	char err[256];
	hc_store_stats before, after;
	hc_arena a;
	const hc_view_kind *rows = NULL;
	hc_view_query q = query_ru();
	size_t n = 0, total = 0;

	hc_action_purchase_t base = {
		.kind = K0, .qty = 10, .unit_price_minor = 25,
		.paying_account = ACC0, .expense_account = ACC1,
		.supplier = SUP0, .inbox = L1, .on = "2026-12-19"
	};
	hc_action_purchase_t bad;

	hc_store_info(s, &before);
	bad = base; bad.qty = 0;
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err))
		&& err[0] != '\0', "a zero quantity purchase", "was accepted");
	bad = base; bad.unit_price_minor = -1;
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"a negative price", "was accepted");
	bad = base; bad.on = "not-a-date";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"a purchase with a bad date", "was accepted");
	bad = base; bad.kind = "no-such-kind";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"a purchase of an unknown kind", "was accepted");
	bad = base; bad.batch_code = "B-1";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"a batch on a bulk kind", "was accepted");
	bad = base; bad.kind = K2; bad.serial = "SN-2";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"two units in one line", "was accepted");
	bad = base; bad.kind = K2; bad.qty = 1; bad.unit_price_minor = 100;
	bad.paying_account = ACC1;
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"an expense account paying", "was accepted");
	bad = base; bad.expense_account = ACC0;
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"an asset account as expense", "was accepted");
	bad = base; bad.expense_account = ACC3;
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"accounts in different currencies", "was accepted");
	bad = base; bad.paying_account = ACC4;
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"a closed paying account", "was accepted");
	bad = base; bad.supplier = "no-such-supplier";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"an unknown supplier", "was accepted");
	bad = base; bad.inbox = "no-such-loc";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"an unknown inbox", "was accepted");
	bad = base; bad.kind = K1; bad.qty = 10; bad.expires_on = "bad-date";
	expect(!hc_action_purchase(s, 7000u, &bad, err, sizeof(err)),
		"a lot with a bad expiry date", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events,
		"refused purchases write nothing", "an event was kept");

	hc_store_info(s, &before);
	expect(hc_action_purchase(s, 7100u, &base, err, sizeof(err)),
		"bulk purchase", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 12u,
		"a bulk purchase is twelve events", "wrong event count");
	expect_level(s, K0, "", L1, 610, "the bulk purchase adds stock");
	expect_text(s,
		"SELECT status, currency, COALESCE(supplier_id, '') FROM purchase_order",
		"delivered\tEUR\t" SUP0 "\n", "the order row");
	expect_text(s,
		"SELECT qty, unit_price_minor, received_qty, currency FROM order_line",
		"10\t25\t10\tEUR\n", "the order line row");
	expect_text(s, "SELECT count(*) FROM \"transaction\"", "2\n",
		"payment and delivery transactions");
	expect_text(s,
		"SELECT account_id, amount_minor FROM split ORDER BY amount_minor, account_id",
		ACC0 "\t-250\n" ACC5 "\t-250\n" ACC1 "\t250\n" ACC5 "\t250\n",
		"payment into in transit and delivery out of it");
	expect_text(s, "SELECT count(*) FROM order_payment", "1\n",
		"the payment links the order");
	expect_text(s, "SELECT count(*) FROM delivery", "2\n",
		"the purchase adds a delivery");
	expect_text(s,
		"SELECT count(*) FROM event WHERE grp = (SELECT grp FROM event"
		" WHERE type = 'stock.in' ORDER BY seq DESC LIMIT 1)", "12\n",
		"the purchase shares one group");

	hc_action_purchase_t lot = base;
	lot.kind = K1;
	lot.qty = 500;
	lot.unit_price_minor = 3;
	lot.batch_code = "LOT-9";
	lot.expires_on = "2027-01-31";
	hc_store_info(s, &before);
	expect(hc_action_purchase(s, 7200u, &lot, err, sizeof(err)),
		"lot purchase", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 12u,
		"a lot purchase is twelve events", "wrong event count");
	expect_text(s,
		"SELECT qty_initial, batch_code, expires_on, unit_cost_minor, currency"
		" FROM lot WHERE id <> '" LOT1 "'",
		"500\tLOT-9\t2027-01-31\t3\tEUR\n", "the lot row");
	expect_text(s,
		"SELECT COALESCE(SUM(qty), 0) FROM stock_level"
		" WHERE kind_id = '" K1 "' AND location_id = '" L1 "'"
		" AND lot_id <> '" LOT1 "'", "500\n", "the lot stock level");

	hc_action_purchase_t unit = base;
	unit.kind = K2;
	unit.qty = 1;
	unit.unit_price_minor = 9900;
	unit.serial = "SN-2";
	hc_store_info(s, &before);
	expect(hc_action_purchase(s, 7300u, &unit, err, sizeof(err)),
		"unit purchase", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 11u,
		"a unit purchase has no stock.in", "wrong event count");
	expect_text(s,
		"SELECT serial, status, price_minor, currency, current_location_id"
		" FROM unit WHERE kind_id = '" K2 "' AND id <> '" UNIT0 "'",
		"SN-2\tok\t9900\tEUR\t" L1 "\n", "the unit row");

	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_kinds(s, &q, &a, &rows, &n, &total),
		"kinds after purchases", hc_store_error(s));
	const hc_view_kind *k = find_kind_row(rows, n, K2);
	expect(k != NULL && k->on_hand == 2 && k->places == 1u,
		"the bought unit joins the kind", "wrong count or places");
	hc_arena_free(&a);

	const hc_view_transaction *txns = NULL;
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_transactions(s, &q, &a, &txns, &n, &total),
		"hc_view_transactions", hc_store_error(s));
	expect(n == 6u && total == 6u, "six purchase transactions",
		"wrong count");
	if(n == 6u) {
		long long sum = 0;
		bool fields = true;
		for(size_t i = 0; i < n; i++) {
			sum += txns[i].amount_minor;
			if(strcmp(txns[i].on, "2026-12-19") != 0
				|| strcmp(txns[i].currency, "EUR") != 0
				|| txns[i].exponent != 2
				|| strcmp(txns[i].payee_id, SUP0) != 0
				|| strcmp(txns[i].payee_name, "Магазин у дома") != 0
				|| strcmp(txns[i].payee_name_lang, "ru") != 0) {
				fields = false;
			}
		}
		expect(sum == 2ll * 11650ll, "purchase transaction totals",
			"wrong total");
		expect(fields, "purchase transaction fields", "wrong fields");
	}
	hc_arena_free(&a);

	const hc_view_account *accounts = NULL;
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_accounts(s, &q, &a, &accounts, &n, &total),
		"accounts after purchases", hc_store_error(s));
	const hc_view_account *acc = find_account_row(accounts, n, ACC0);
	expect(acc != NULL && acc->balance_minor == -11650,
		"the paying account balance", "not -11650");
	acc = find_account_row(accounts, n, ACC1);
	expect(acc != NULL && acc->balance_minor == 11650,
		"the expense account balance", "not 11650");
	acc = find_account_row(accounts, n, ACC2);
	expect(acc != NULL && acc->balance_minor == 0,
		"an untouched account balance", "not zero");
	acc = find_account_row(accounts, n, ACC5);
	expect(acc != NULL && acc->balance_minor == 0,
		"in-transit cleared by the delivery", "not zero");
	hc_arena_free(&a);

	const hc_view_order *orders = NULL;
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_orders(s, &q, &a, &orders, &n, &total),
		"hc_view_orders", hc_store_error(s));
	expect(n == 3u && total == 3u, "three orders", "wrong count");
	if(n == 3u) {
		expect(orders[0].total_minor == 9900
			&& orders[1].total_minor == 1500
			&& orders[2].total_minor == 250, "newest orders first",
			"wrong order or totals");
		expect(strcmp(orders[0].on, "2026-12-19") == 0
			&& strcmp(orders[0].status, "delivered") == 0
			&& strcmp(orders[0].currency, "EUR") == 0
			&& orders[0].exponent == 2
			&& strcmp(orders[0].supplier_id, SUP0) == 0
			&& strcmp(orders[0].supplier_name, "Магазин у дома") == 0
			&& orders[0].supplier_name_lang[0] != '\0'
			&& orders[0].received_minor == 9900 && orders[0].lines == 1u,
			"order fields", "wrong fields");
	}
	hc_arena_free(&a);
}

static void test_lot_unit_actions(hc_store *s)
{
	char err[256], id[64], sn2[64];
	hc_store_stats before, after;

	expect(hc_view_find_lot(s, K1, "sug-1", id, sizeof(id))
		&& strcmp(id, LOT1) == 0, "find a lot by batch code, any case",
		"did not find LOT1");
	expect(hc_view_find_lot(s, K1, LOT1, id, sizeof(id))
		&& strcmp(id, LOT1) == 0, "find a lot by id", "did not find LOT1");
	expect(!hc_view_find_lot(s, K0, "SUG-1", id, sizeof(id)),
		"a lot of another kind", "was found");
	expect(!hc_view_find_lot(s, K1, "no-such-lot", id, sizeof(id)),
		"a missing lot", "was found");
	expect(hc_view_find_unit(s, K2, "sn-1", id, sizeof(id))
		&& strcmp(id, UNIT0) == 0, "find a unit by serial, any case",
		"did not find UNIT0");
	expect(hc_view_find_unit(s, K2, UNIT0, id, sizeof(id))
		&& strcmp(id, UNIT0) == 0, "find a unit by id", "did not find UNIT0");
	expect(!hc_view_find_unit(s, K1, "SN-1", id, sizeof(id)),
		"a unit of another kind", "was found");
	expect(!hc_view_find_unit(s, K2, "no-such-unit", id, sizeof(id)),
		"a missing unit", "was found");

	hc_store_info(s, &before);
	expect(!hc_action_lot_open(s, 7400u, "no-such-lot", "2026-12-20",
		err, sizeof(err)), "opening an unknown lot", "was accepted");
	expect(!hc_action_lot_open(s, 7400u, LOT1, "not-a-date",
		err, sizeof(err)), "opening a lot with a bad date", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events, "refused lot openings write nothing",
		"an event was kept");
	expect(hc_action_lot_open(s, 7401u, LOT1, "2026-12-20", err, sizeof(err)),
		"hc_action_lot_open", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 1u, "a lot opening is one event",
		"wrong event count");
	expect_text(s, "SELECT opened_on FROM lot WHERE id = '" LOT1 "'",
		"2026-12-20\n", "the lot is opened");

	hc_store_info(s, &before);
	expect(!hc_action_unit_move(s, 7410u, "no-such-unit", L0, NULL, NULL,
		err, sizeof(err)), "moving an unknown unit", "was accepted");
	expect(!hc_action_unit_move(s, 7410u, UNIT0, "no-such-loc", NULL, NULL,
		err, sizeof(err)), "moving a unit to an unknown place", "was accepted");
	expect(!hc_action_unit_move(s, 7410u, UNIT0, L0, "no-such-person", NULL,
		err, sizeof(err)), "moving a unit to an unknown holder", "was accepted");
	expect(!hc_action_unit_move(s, 7410u, UNIT0, L0, NULL, "nonsense",
		err, sizeof(err)), "moving a unit with a bad status", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events, "refused unit moves write nothing",
		"an event was kept");
	expect(hc_action_unit_move(s, 7411u, UNIT0, L0, PERSON0, "needs-service",
		err, sizeof(err)), "hc_action_unit_move", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 1u, "a unit move is one event",
		"wrong event count");
	expect_text(s,
		"SELECT current_location_id, holder_person_id, status FROM unit"
		" WHERE id = '" UNIT0 "'",
		L0 "\t" PERSON0 "\tneeds-service\n", "the unit is moved");

	expect(hc_view_find_unit(s, K2, "sn-2", sn2, sizeof(sn2)),
		"find the bought unit by serial", "did not find SN-2");
	expect(hc_action_unit_move(s, 7412u, sn2, L2, NULL, NULL, err,
		sizeof(err)), "moving the bought unit", err);
	char sql[256];
	(void)snprintf(sql, sizeof(sql),
		"SELECT current_location_id, COALESCE(holder_person_id, ''), status"
		" FROM unit WHERE id = '%s'", sn2);
	expect_text(s, sql, L2 "\t\tok\n", "the bought unit is put away");
}

static void test_wishes(hc_store *s)
{
	char err[256], id0[64];
	hc_store_stats before, after;
	hc_arena a;
	const hc_view_wish *rows = NULL;
	size_t n = 0, total = 0;
	hc_view_query q = query_ru();

	hc_store_info(s, &before);
	expect(!hc_action_wish_add(s, 7500u, "no-such-kind", 5, NULL,
		err, sizeof(err)), "a wish for an unknown kind", "was accepted");
	expect(!hc_action_wish_add(s, 7500u, K0, 0, NULL, err, sizeof(err)),
		"a wish of zero quantity", "was accepted");
	expect(!hc_action_wish_add(s, 7500u, K0, 5, "not-a-date",
		err, sizeof(err)), "a wish with a bad date", "was accepted");
	expect(!hc_action_wish_status(s, 7500u, "no-such-wish", "ordered",
		err, sizeof(err)), "a status for an unknown wish", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events, "refused wish actions write nothing",
		"an event was kept");

	expect(hc_action_wish_add(s, 7501u, K0, 5, "2026-12-25",
		err, sizeof(err)), "wish add with a date", err);
	expect(hc_action_wish_add(s, 7502u, K1, 2, NULL, err, sizeof(err)),
		"wish add without a date", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 2u, "each wish add is one event",
		"wrong event count");
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	q.limit = 10;
	expect(hc_view_wishes(s, &q, &a, &rows, &n, &total),
		"hc_view_wishes", hc_store_error(s));
	expect(n == 2u && total == 2u, "two wishes", "wrong count");
	if(n == 2u) {
		expect(strcmp(rows[0].kind_id, K0) == 0
			&& strcmp(rows[0].kind_name, "Мука") == 0
			&& strcmp(rows[0].kind_name_lang, "ru") == 0
			&& rows[0].qty == 5 && strcmp(rows[0].status, "wanted") == 0
			&& strcmp(rows[0].needed_by, "2026-12-25") == 0
			&& strcmp(rows[0].source, "manual") == 0
			&& strcmp(rows[0].base_unit, "g") == 0,
			"wish with a date first", "wrong row");
		expect(strcmp(rows[1].kind_id, K1) == 0
			&& strcmp(rows[1].kind_name, "Sugar") == 0
			&& rows[1].qty == 2 && strcmp(rows[1].status, "wanted") == 0
			&& rows[1].needed_by[0] == '\0'
			&& strcmp(rows[1].source, "manual") == 0,
			"wish without a date second", "wrong row");
		(void)snprintf(id0, sizeof(id0), "%s", rows[0].id);
	}
	hc_arena_free(&a);

	expect(!hc_action_wish_status(s, 7503u, id0, "done", err, sizeof(err)),
		"a wish with an unknown status", "was accepted");
	expect(!hc_action_wish_status(s, 7503u, "no-such-wish", "ordered",
		err, sizeof(err)), "a status for a missing wish", "was accepted");
	expect(hc_action_wish_status(s, 7504u, id0, "ordered", err, sizeof(err)),
		"wish status ordered", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 3u, "a status is one event",
		"wrong event count");
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_wishes(s, &q, &a, &rows, &n, &total),
		"wishes after ordering", hc_store_error(s));
	expect(n == 2u && strcmp(rows[0].kind_id, K1) == 0
		&& strcmp(rows[1].status, "ordered") == 0
		&& strcmp(rows[1].needed_by, "2026-12-25") == 0
		&& strcmp(rows[1].source, "manual") == 0 && rows[1].qty == 5,
		"wanted before ordered, fields kept", "wrong order or fields");
	hc_arena_free(&a);

	expect(hc_action_wish_status(s, 7505u, id0, "cancelled", err, sizeof(err)),
		"wish status cancelled", err);
	(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
	expect(hc_view_wishes(s, &q, &a, &rows, &n, &total),
		"wishes after cancelling", hc_store_error(s));
	expect(n == 2u && strcmp(rows[0].status, "wanted") == 0
		&& strcmp(rows[1].status, "cancelled") == 0,
		"cancelled last", "wrong order");
	hc_arena_free(&a);
}

static void test_transform(hc_store *s)
{
	char err[256];
	hc_store_stats before, after;
	hc_action_transform_in_t in = { K0, NULL, L0, 100 };
	hc_action_transform_out_t out = {
		K1, L1, 80, "JAM-1", "2027-12-31"
	};
	hc_action_transform_in_t bad_in = in;
	hc_action_transform_out_t bad_out = out;

	hc_store_info(s, &before);
	expect(!hc_action_transform(s, 7600u, &in, 0u, &out, 1u,
		err, sizeof(err)), "a transform with no inputs", "was accepted");
	expect(!hc_action_transform(s, 7600u, &in, 1u, &out, 0u,
		err, sizeof(err)), "a transform with no outputs", "was accepted");
	bad_in = in; bad_in.qty = 0;
	expect(!hc_action_transform(s, 7600u, &bad_in, 1u, &out, 1u,
		err, sizeof(err)), "a zero input quantity", "was accepted");
	bad_in = in; bad_in.kind = "no-such-kind";
	expect(!hc_action_transform(s, 7600u, &bad_in, 1u, &out, 1u,
		err, sizeof(err)), "an input of an unknown kind", "was accepted");
	bad_out = out; bad_out.kind = K2;
	expect(!hc_action_transform(s, 7600u, &in, 1u, &bad_out, 1u,
		err, sizeof(err)), "a unit output of a transform", "was accepted");
	bad_out = out; bad_out.kind = K0;
	expect(!hc_action_transform(s, 7600u, &in, 1u, &bad_out, 1u,
		err, sizeof(err)), "a batch on a bulk output", "was accepted");
	bad_out = out; bad_out.expires_on = "not-a-date";
	expect(!hc_action_transform(s, 7600u, &in, 1u, &bad_out, 1u,
		err, sizeof(err)), "a bad expiry date", "was accepted");
	bad_out = out; bad_out.loc = "no-such-loc";
	expect(!hc_action_transform(s, 7600u, &in, 1u, &bad_out, 1u,
		err, sizeof(err)), "an unknown output location", "was accepted");
	hc_store_info(s, &after);
	expect(after.events == before.events,
		"refused transforms write nothing", "an event was kept");

	hc_store_info(s, &before);
	expect(hc_action_transform(s, 7601u, &in, 1u, &out, 1u, err,
		sizeof(err)), "lot output transform", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 2u,
		"a lot transform is a lot and a transform", "wrong event count");
	expect_level(s, K0, "", L0, 450, "the transform takes the input");
	expect_text(s,
		"SELECT qty_initial, batch_code, expires_on FROM lot"
		" WHERE kind_id = '" K1 "' AND batch_code = 'JAM-1'",
		"80\tJAM-1\t2027-12-31\n", "the output lot");
	expect_text(s,
		"SELECT sl.qty FROM stock_level sl JOIN lot l ON l.id = sl.lot_id"
		" WHERE l.kind_id = '" K1 "' AND l.batch_code = 'JAM-1'"
		" AND sl.location_id = '" L1 "'", "80\n", "the output stock level");
	expect_text(s,
		"SELECT count(*) FROM event WHERE grp = (SELECT grp FROM event"
		" WHERE type = 'stock.transform' ORDER BY seq DESC LIMIT 1)",
		"2\n", "the transform shares one group");

	hc_action_transform_in_t lot_in = { K1, LOT1, L0, 10 };
	hc_action_transform_out_t bulk_out = { K0, L1, 5, NULL, NULL };
	hc_store_info(s, &before);
	expect(hc_action_transform(s, 7602u, &lot_in, 1u, &bulk_out, 1u, err,
		sizeof(err)), "lot input to bulk output", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 1u,
		"a bulk transform is one event", "wrong event count");
	expect_level(s, K1, LOT1, L0, 90, "the lot input leaves L0");
	expect_level(s, K0, "", L1, 615, "the bulk output arrives at L1");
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
		test_accounts(s);
		test_purchase(s);
		test_lot_unit_actions(s);
		test_wishes(s);
		test_transform(s);
		hc_store_close(s);
	}
	if(failures == 0) {
		(void)printf("view: names, lookup, actions, places, purchases, lots, units, money, orders, wishes and transforms — all pass\n");
		return 0;
	}
	(void)printf("view: %d failure(s)\n", failures);
	return 1;
}
