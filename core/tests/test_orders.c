/* test_orders.c — orders, deliveries, basket and in-transit money (07 §2–4,
 * D23): a basket writes one order with its payment into in-transit and its
 * delivery out of it; a late order is paid first and delivered later in
 * parts; a cancelled order refuses payment and delivery. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_action.h"
#include "hc_buf.h"
#include "hc_identity.h"
#include "hc_store.h"
#include "hc_arena.h"
#include "hc_view.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define U(a, b) "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c" #a #b
#define K0 U(1, 0)
#define K1 U(1, 1)
#define K2 U(1, 2)
#define L0 U(2, 0)
#define L1 U(2, 1)
#define SUP U(3, 0)
#define CASH U(4, 0)
#define FOOD U(4, 1)
#define TRANSIT U(4, 2)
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
		(void)snprintf(why, sizeof(why), "%s: %s", type, hc_store_error(s));
		fail("emit", why);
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

	memset(seed, 4, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_set_identity(s, &id)) {
		fail("store", err);
		return NULL;
	}
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"code\":\"B-01\",\"type\":\"room\",\"is_inbox\":false}", L0);
	emit(s, 100u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"code\":\"B-02\",\"type\":\"room\",\"is_inbox\":true}", L1);
	emit(s, 101u, "location.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"bulk\"}", K0);
	emit(s, 110u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"lot\"}", K1);
	emit(s, 111u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"pc\",\"tracking\":\"unit\"}", K2);
	emit(s, 112u, "kind.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"base_unit\":\"g\",\"tracking\":\"lot\"}", K1);
	emit(s, 113u, "measure_unit.upsert",
		"{\"code\":\"g\",\"dimension\":\"mass\",\"factor\":1}");
	emit(s, 114u, "currency.upsert", "{\"code\":\"EUR\",\"exponent\":2}");
	(void)snprintf(pay, sizeof(pay), "{\"id\":\"%s\"}", SUP);
	emit(s, 120u, "supplier.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"type\":\"asset\",\"currency\":\"EUR\"}", CASH);
	emit(s, 130u, "account.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"type\":\"expense\",\"currency\":\"EUR\"}", FOOD);
	emit(s, 131u, "account.upsert", pay);
	(void)snprintf(pay, sizeof(pay),
		"{\"id\":\"%s\",\"type\":\"in_transit\",\"currency\":\"EUR\"}", TRANSIT);
	emit(s, 132u, "account.upsert", pay);
	return s;
}

static bool dump(hc_store *s, const char *sql, char *out, size_t cap)
{
	hc_buf b;
	bool ok;

	if(!hc_buf_init(&b, 1024u)) return false;
	ok = hc_store_dump(s, sql, &b) && b.len + 1u <= cap;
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

static long long balance(hc_store *s, const char *account)
{
	char sql[256], got[64];

	(void)snprintf(sql, sizeof(sql),
		"SELECT COALESCE(SUM(amount_minor), 0) FROM split WHERE account_id = '%s'",
		account);
	if(!dump(s, sql, got, sizeof(got))) return 0;
	return strtoll(got, NULL, 10);
}

static void test_basket(hc_store *s)
{
	hc_action_basket_line_t lines[2];
	char err[256];
	hc_store_stats before, after;

	memset(lines, 0, sizeof(lines));
	lines[0].kind = K0;
	lines[0].qty = 2;
	lines[0].unit_price_minor = 100;
	lines[1].kind = K1;
	lines[1].qty = 500;
	lines[1].unit_price_minor = 3;
	lines[1].batch_code = "B-1";
	hc_action_basket_t b = {
		.paying_account = CASH, .expense_account = FOOD, .supplier = SUP,
		.inbox = L1, .on = "2026-12-19", .lines = lines, .n_lines = 2
	};
	hc_store_info(s, &before);
	expect(hc_action_basket(s, 1000u, &b, err, sizeof(err)),
		"basket", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 16u, "basket events",
		"expected sixteen events");
	expect_row(s, "SELECT status, currency FROM purchase_order"
		" ORDER BY id DESC LIMIT 1", "delivered\tEUR\n", "basket order");
	expect_row(s, "SELECT count(*) FROM order_line", "2\n", "basket lines");
	expect_row(s, "SELECT count(*) FROM delivery_line", "2\n",
		"basket delivery lines");
	expect_row(s, "SELECT qty FROM stock_level WHERE kind_id = '" K0
		"' AND location_id = '" L1 "'", "2\n", "bulk stock in inbox");
	expect_row(s, "SELECT lot_id <> '' FROM stock_level WHERE kind_id = '" K1
		"' AND location_id = '" L1 "'", "1\n", "lot stock in inbox");
	expect(balance(s, CASH) == -1700, "cash pays basket", "not -1700");
	expect(balance(s, FOOD) == 1700, "food gets basket", "not 1700");
	expect(balance(s, TRANSIT) == 0, "transit clears basket", "not 0");
}

static void test_late_order(hc_store *s)
{
	hc_action_order_line_in_t lines[2];
	char err[256], oid[64], ids[128];
	hc_store_stats before, after;

	memset(lines, 0, sizeof(lines));
	lines[0].kind = K0;
	lines[0].qty = 4;
	lines[0].unit_price_minor = 50;
	lines[0].expense_account = FOOD;
	lines[1].kind = K2;
	lines[1].qty = 1;
	lines[1].unit_price_minor = 9900;
	lines[1].expense_account = FOOD;
	hc_action_order_create_t o = {
		.on = "2026-12-19", .supplier = SUP, .currency = "EUR",
		.lines = lines, .n_lines = 2
	};
	expect(hc_action_order_create(s, 2000u, &o, oid, sizeof(oid), err, sizeof(err)),
		"order create", err);
	expect(strlen(oid) == 36u, "order id returned", oid);
	char sql[256], st[64];
	(void)snprintf(sql, sizeof(sql),
		"SELECT status FROM purchase_order WHERE id = '%.36s'", oid);
	expect(dump(s, sql, st, sizeof(st)) && strcmp(st, "open\n") == 0,
		"new order open", st);
	expect_row(s, "SELECT count(*) FROM \"transaction\"", "2\n",
		"no transaction before payment");
	expect(balance(s, TRANSIT) == 0, "nothing locked yet", "not 0");
	hc_store_info(s, &before);
	expect(hc_action_order_pay(s, 2100u, oid, CASH, 0, "2026-12-19", err,
		sizeof(err)), "order pay", err);
	hc_store_info(s, &after);
	expect(after.events == before.events + 4u, "payment events", "wrong count");
	expect(balance(s, TRANSIT) == 10100, "money locked in transit", "not 10100");
	expect(balance(s, CASH) == -1700 - 10100, "cash paid", "wrong balance");
	expect(balance(s, FOOD) == 1700, "expense not booked at payment", "changed");
	hc_action_deliver_t d = {
		.on = "2026-12-25", .inbox = L1, .qty = 0
	};
	/* two outstanding lines: a partial delivery must name one */
	{
		hc_action_deliver_t part = {
			.on = "2026-12-25", .inbox = L1, .qty = 1
		};
		expect(!hc_action_order_deliver(s, 2150u, oid, &part, err, sizeof(err))
			&& strstr(err, "one order line") != NULL,
			"ambiguous partial delivery refused", err);
	}
	expect(hc_action_order_deliver(s, 2200u, oid, &d, err, sizeof(err)),
		"deliver late order", err);
	(void)snprintf(sql, sizeof(sql),
		"SELECT status FROM purchase_order WHERE id = '%.36s'", oid);
	expect(dump(s, sql, st, sizeof(st)) && strcmp(st, "delivered\n") == 0,
		"late order delivered", st);
	expect(balance(s, TRANSIT) == 0, "transit cleared on delivery", "not 0");
	expect(balance(s, FOOD) == 1700 + 10100, "expense on delivery", "wrong");
	expect_row(s, "SELECT qty FROM stock_level WHERE kind_id = '" K0
		"' AND location_id = '" L1 "'", "6\n", "delivered bulk stock");
	expect_row(s, "SELECT count(*) FROM unit WHERE kind_id = '" K2 "'", "1\n",
		"delivered unit");
	expect_row(s, "SELECT count(*) FROM \"transaction\"", "4\n",
		"payment and delivery transactions");
	(void)ids;
}

static void test_partial_and_cancel(hc_store *s)
{
	hc_action_order_line_in_t line = {
		.kind = K0, .qty = 3, .unit_price_minor = 10,
		.expense_account = FOOD
	};
	hc_action_order_create_t o = {
		.on = "2026-12-19", .currency = "EUR", .lines = &line, .n_lines = 1
	};
	char err[256], oid[64], lid[128];
	long long locked = balance(s, TRANSIT);

	memset(lid, 0, sizeof(lid));
	expect(hc_action_order_create(s, 3000u, &o, oid, sizeof(oid), err, sizeof(err)),
		"partial order", err);
	char sql[256], st[64];
	(void)snprintf(sql, sizeof(sql),
		"SELECT status FROM purchase_order WHERE id = '%.36s'", oid);
	expect(dump(s, sql, st, sizeof(st)) && strcmp(st, "open\n") == 0,
		"partial order open", st);
	/* we need the line id of this order: the newest order_line row */
	(void)snprintf(sql, sizeof(sql),
		"SELECT id FROM order_line WHERE order_id = '%.36s'", oid);
	(void)snprintf(lid, sizeof(lid), "%s", "");
	{
		/* read the id from the store */
		hc_buf b;
		hc_buf_init(&b, 256u);
		expect(hc_store_dump(s, sql, &b), "line id query", hc_store_error(s));
		size_t n = b.len < sizeof(lid) - 1 ? b.len : sizeof(lid) - 1;
		memcpy(lid, b.data, n);
		lid[n] = '\0';
		lid[strcspn(lid, "\n")] = '\0';
		hc_buf_free(&b);
	}
	expect(hc_action_order_pay(s, 3100u, oid, CASH, 0, "2026-12-19", err,
		sizeof(err)), "pay partial order", err);
	expect(balance(s, TRANSIT) == locked + 30, "locked 30", "wrong");
	hc_action_deliver_t d = {
		.order_line_id = lid, .qty = 1, .on = "2026-12-20", .inbox = L1
	};
	expect(hc_action_order_deliver(s, 3200u, oid, &d, err, sizeof(err)),
		"partial delivery", err);
	expect(balance(s, TRANSIT) == locked + 20, "locked 20 after one", "wrong");
	/* status through a direct query by order id */
	(void)snprintf(sql, sizeof(sql),
		"SELECT status FROM purchase_order WHERE id = '%.36s'", oid);
	expect(dump(s, sql, st, sizeof(st)) && strcmp(st, "partially delivered\n") == 0,
		"partially delivered status", st);
	d.qty = 0;
	expect(hc_action_order_deliver(s, 3300u, oid, &d, err, sizeof(err)),
		"rest of delivery", err);
	expect(balance(s, TRANSIT) == locked, "locked cleared", "wrong");
	expect(dump(s, sql, st, sizeof(st)) && strcmp(st, "delivered\n") == 0,
		"delivered status", st);

	hc_action_order_create_t empty_o = {
		.on = "2026-12-19", .currency = "EUR", .lines = NULL, .n_lines = 0
	};
	char oid2[64];
	expect(hc_action_order_create(s, 4000u, &empty_o, oid2, sizeof(oid2), err,
		sizeof(err)), "empty order", err);
	expect(hc_action_order_line_add(s, 4100u, oid2, &line, err, sizeof(err)),
		"line add", err);
	expect(hc_action_order_cancel(s, 4200u, oid2, err, sizeof(err)),
		"cancel order", err);
	(void)snprintf(sql, sizeof(sql),
		"SELECT status FROM purchase_order WHERE id = '%.36s'", oid2);
	expect(dump(s, sql, st, sizeof(st)) && strcmp(st, "cancelled\n") == 0,
		"cancelled status", st);
	expect(!hc_action_order_pay(s, 4300u, oid2, CASH, 0, "2026-12-19", err,
		sizeof(err)), "pay cancelled refused", "accepted");
	expect(!hc_action_order_deliver(s, 4400u, oid2, &d, err, sizeof(err)),
		"deliver cancelled refused", "accepted");

	/* one outstanding line: a partial delivery without a line id takes it */
	char oid3[64];
	hc_action_order_create_t one_o = {
		.on = "2026-12-19", .currency = "EUR", .lines = &line, .n_lines = 1
	};
	expect(hc_action_order_create(s, 5000u, &one_o, oid3, sizeof(oid3), err,
		sizeof(err)), "single-line order", err);
	expect(hc_action_order_pay(s, 5100u, oid3, CASH, 0, "2026-12-19", err,
		sizeof(err)), "pay single-line order", err);
	expect(balance(s, TRANSIT) == locked + 30, "single-line locked", "wrong");
	hc_action_deliver_t part = {
		.on = "2026-12-20", .inbox = L1, .qty = 1
	};
	expect(hc_action_order_deliver(s, 5200u, oid3, &part, err, sizeof(err)),
		"single-line partial without line id", err);
	expect(balance(s, TRANSIT) == locked + 20, "single-line locked after one",
		"wrong");
	part.qty = 0;
	expect(hc_action_order_deliver(s, 5300u, oid3, &part, err, sizeof(err)),
		"single-line rest without line id", err);
	expect(balance(s, TRANSIT) == locked, "single-line locked cleared", "wrong");

	hc_arena a;
	hc_view_query q;
	const hc_view_order_line *lr = NULL;
	size_t ln = 0, lt = 0;
	memset(&q, 0, sizeof(q));
	q.langs[0] = "en";
	q.n_langs = 1u;
	q.limit = 8u;
	if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
		expect(hc_view_order_lines(s, &q, oid3, &a, &lr, &ln, &lt)
			&& lt == 1u && ln == 1u && lr[0].qty == 3
			&& lr[0].received_qty == 3
			&& strcmp(lr[0].currency, "EUR") == 0
			&& lr[0].base_unit != NULL && lr[0].base_unit[0] != '\0'
			&& lr[0].kind_name != NULL && lr[0].kind_name[0] != '\0',
			"order lines view", "wrong row");
		hc_arena_free(&a);
	}
}

int main(void)
{
	hc_store *s = open_store();

	if(s == NULL) {
		return 1;
	}
	test_basket(s);
	test_late_order(s);
	test_partial_and_cancel(s);
	hc_store_close(s);
	if(failures != 0) {
		(void)printf("orders: %d failure(s)\n", failures);
		return 1;
	}
	(void)printf("orders: basket, late delivery, partial delivery and cancel — all pass\n");
	return 0;
}
