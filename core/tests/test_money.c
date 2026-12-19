/* test_money.c — currencies, exchange rates, transfers, the overview with
 * locked money (04 §2.4–2.5) and the what-if preview (04 §5), including
 * its time budget. */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "hc_action.h"
#include "hc_buf.h"
#include "hc_identity.h"
#include "hc_money.h"
#include "hc_store.h"
#include "hc_view.h"
#include "hc_whatif.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define U(a, b) "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c" #a #b
#define CASH U(1, 0)
#define BANK U(1, 1)
#define BANK_USD U(1, 2)
#define TRANSIT_EUR U(1, 3)
#define TRANSIT_USD U(1, 4)
#define CLEAR_EUR U(1, 5)
#define CLEAR_USD U(1, 6)
#define INCOME_EUR U(1, 7)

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

	memset(seed, 8, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_set_identity(s, &id)) {
		fail("store", err);
		return NULL;
	}
	emit(s, 10u, "currency.upsert", "{\"code\":\"EUR\",\"exponent\":2}");
	emit(s, 11u, "currency.upsert", "{\"code\":\"USD\",\"exponent\":2}");
	struct { const char *id, *type, *cur; } accts[] = {
		{ CASH, "asset", "EUR" }, { BANK, "asset", "EUR" },
		{ BANK_USD, "asset", "USD" }, { TRANSIT_EUR, "in_transit", "EUR" },
		{ TRANSIT_USD, "in_transit", "USD" }, { CLEAR_EUR, "equity", "EUR" },
		{ CLEAR_USD, "equity", "USD" }, { INCOME_EUR, "income", "EUR" }
	};
	for(size_t i = 0; i < sizeof(accts) / sizeof(accts[0]); i++) {
		(void)snprintf(pay, sizeof(pay),
			"{\"id\":\"%s\",\"type\":\"%s\",\"currency\":\"%s\"}",
			accts[i].id, accts[i].type, accts[i].cur);
		emit(s, 20u + i, "account.upsert", pay);
	}
	emit(s, 40u, "setting.upsert", "{\"key\":\"default_currency\",\"value\":\"EUR\"}");
	emit(s, 41u, "setting.upsert",
		"{\"key\":\"projection.reserve_floor_minor\",\"value\":-100000000}");
	/* initial balances: cash 10000 EUR, bank 2000 EUR, bank_usd 5000 USD */
	const char *tx1 = U(2, 0), *tx2 = U(2, 1), *tx3 = U(2, 2), *tx4 = U(2, 3);
	char tp[256], sp[256];
	(void)snprintf(tp, sizeof(tp),
		"{\"id\":\"%s\",\"on\":\"2026-12-01\",\"currency\":\"EUR\"}", tx1);
	emit(s, 50u, "txn.post", tp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":10000}",
		U(3, 0), tx1, CASH);
	emit(s, 51u, "split.upsert", sp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":-10000}",
		U(3, 1), tx1, INCOME_EUR);
	emit(s, 52u, "split.upsert", sp);
	(void)snprintf(tp, sizeof(tp),
		"{\"id\":\"%s\",\"on\":\"2026-12-02\",\"currency\":\"EUR\"}", tx2);
	emit(s, 53u, "txn.post", tp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":2000}",
		U(3, 2), tx2, BANK);
	emit(s, 54u, "split.upsert", sp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":-2000}",
		U(3, 3), tx2, CLEAR_EUR);
	emit(s, 55u, "split.upsert", sp);
	(void)snprintf(tp, sizeof(tp),
		"{\"id\":\"%s\",\"on\":\"2026-12-03\",\"currency\":\"USD\"}", tx3);
	emit(s, 56u, "txn.post", tp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":5000}",
		U(3, 4), tx3, BANK_USD);
	emit(s, 57u, "split.upsert", sp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":-5000}",
		U(3, 5), tx3, CLEAR_USD);
	emit(s, 58u, "split.upsert", sp);
	/* locked: transit EUR 3000, transit USD 1000 */
	(void)snprintf(tp, sizeof(tp),
		"{\"id\":\"%s\",\"on\":\"2026-12-04\",\"currency\":\"EUR\"}", tx4);
	emit(s, 59u, "txn.post", tp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":3000}",
		U(3, 6), tx4, TRANSIT_EUR);
	emit(s, 60u, "split.upsert", sp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":-3000}",
		U(3, 7), tx4, CLEAR_EUR);
	emit(s, 61u, "split.upsert", sp);
	const char *tx5 = U(2, 4);
	(void)snprintf(tp, sizeof(tp),
		"{\"id\":\"%s\",\"on\":\"2026-12-05\",\"currency\":\"USD\"}", tx5);
	emit(s, 62u, "txn.post", tp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":1000}",
		U(3, 8), tx5, TRANSIT_USD);
	emit(s, 63u, "split.upsert", sp);
	(void)snprintf(sp, sizeof(sp),
		"{\"id\":\"%s\",\"transaction_id\":\"%s\",\"account_id\":\"%s\",\"amount_minor\":-1000}",
		U(3, 9), tx5, CLEAR_USD);
	emit(s, 64u, "split.upsert", sp);
	/* two open orders, one old and one recent, and one delivered */
	emit(s, 70u, "order.create",
		"{\"id\":\"" U(4, 0) "\",\"on\":\"2026-11-01\",\"status\":\"open\",\"currency\":\"EUR\"}");
	emit(s, 71u, "order.create",
		"{\"id\":\"" U(4, 1) "\",\"on\":\"2026-12-10\",\"status\":\"open\",\"currency\":\"EUR\"}");
	emit(s, 72u, "order.create",
		"{\"id\":\"" U(4, 2) "\",\"on\":\"2026-10-01\",\"status\":\"delivered\",\"currency\":\"EUR\"}");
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

static void test_rates_and_transfers(hc_store *s)
{
	char err[256];

	expect(hc_action_fx_rate_set(s, 1000u, "2026-12-10", "EUR", "USD", 1080000,
		"provider", NULL, err, sizeof(err)), "old rate", err);
	expect(hc_action_fx_rate_set(s, 1100u, "2026-12-18", "EUR", "USD", 1100000,
		"provider", NULL, err, sizeof(err)), "new rate", err);
	expect(!hc_action_fx_rate_set(s, 1200u, "bad", "EUR", "USD", 1, "provider",
		NULL, err, sizeof(err)), "bad rate date refused", "accepted");
	expect(!hc_action_fx_rate_set(s, 1200u, "2026-12-19", "EUR", "USD", 0,
		"provider", NULL, err, sizeof(err)), "zero rate refused", "accepted");
	long long rate = 0;
	char rate_on[11], e[128];
	expect(hc_money_rate(s, "EUR", "USD", "2026-12-19", &rate, rate_on, e,
		sizeof(e)) && rate == 1100000 && strcmp(rate_on, "2026-12-18") == 0,
		"latest rate", "wrong rate or date");
	expect(hc_money_rate(s, "USD", "EUR", "2026-12-19", &rate, rate_on, e,
		sizeof(e)) && rate == 909090, "inverse rate", "wrong inverse");
	expect(hc_money_convert(5000, 2, 909090, 2) == 4545, "convert USD to EUR",
		"wrong rounded amount");
	/* same-currency transfer */
	expect(hc_action_transfer(s, 1300u, "2026-12-19", CASH, BANK, 1000, 0, NULL,
		err, sizeof(err)), "same-currency transfer", err);
	expect(!hc_action_transfer(s, 1300u, "2026-12-19", CASH, BANK, 0, 0, NULL,
		err, sizeof(err)), "zero transfer refused", "accepted");
	expect(!hc_action_transfer(s, 1300u, "2026-12-19", CASH, CASH, 10, 0, NULL,
		err, sizeof(err)), "same account refused", "accepted");
	/* cross-currency at the stored rate: 1000 EUR minor -> 1100 USD minor */
	expect(hc_action_transfer(s, 1400u, "2026-12-19", CASH, BANK_USD, 1000, 0,
		NULL, err, sizeof(err)), "cross-currency transfer", err);
	/* cross-currency with a manual rate: 500 EUR -> 600 USD */
	expect(hc_action_transfer(s, 1500u, "2026-12-15", CASH, BANK_USD, 500,
		1200000, "typed", err, sizeof(err)), "manual rate transfer", err);
	expect_row(s, "SELECT count(*) FROM fx_rate", "3\n", "three rates");
	expect_row(s, "SELECT count(*) FROM transfer", "3\n", "three transfers");
	expect_row(s, "SELECT from_amount_minor, to_amount_minor,"
		" COALESCE(fx_rate_id, '') <> '' FROM transfer"
		" WHERE to_amount_minor = 1100", "1000\t1100\t0\n",
		"stored-rate transfer row");
	expect_row(s, "SELECT from_amount_minor, to_amount_minor,"
		" COALESCE(fx_rate_id, '') <> '' FROM transfer"
		" WHERE note = 'typed'", "500\t600\t1\n", "manual-rate transfer row");
	expect_row(s, "SELECT COALESCE(SUM(amount_minor), 0) FROM split"
		" WHERE account_id = '" CASH "'", "7500\n", "cash after transfers");
	expect_row(s, "SELECT COALESCE(SUM(amount_minor), 0) FROM split"
		" WHERE account_id = '" BANK "'", "3000\n", "bank after transfer");
}

static void test_overview(hc_store *s)
{
	hc_arena a;
	hc_view_query q;
	hc_view_money_summary ov;

	memset(&q, 0, sizeof(q));
	expect(hc_arena_init(&a, 16u * 1024u, 128u * 1024u), "arena", "failed");
	expect(hc_view_money_overview(s, &q, "2026-12-19", "EUR", &a, &ov),
		"money overview", "failed");
	expect(strcmp(ov.preferred_currency, "EUR") == 0 && ov.preferred_exponent == 2,
		"overview preferred", ov.preferred_currency);
	expect(ov.n_balances == 2u, "two currencies in overview", "wrong count");
	expect(ov.available_preferred_minor == 7500 + 3000 + hc_money_convert(6700,
		2, 909090, 2), "available total converted", "wrong total");
	expect(ov.locked_preferred_minor == 3000 + hc_money_convert(1000, 2,
		909090, 2), "locked total converted", "wrong locked total");
	expect(ov.rates_complete && strcmp(ov.rate_on, "2026-12-18") == 0,
		"rate date shown", ov.rate_on);
	expect(ov.open_orders == 2u && strcmp(ov.oldest_order_on, "2026-11-01") == 0,
		"open orders", "wrong count or oldest");
	expect(ov.oldest_order_days == 48 && ov.flagged_orders == 1u,
		"locked age and flag", "wrong age or flag");
	expect(hc_view_days_between("2026-12-19", "2026-12-19") == 0,
		"days same", "not zero");
	hc_arena_free(&a);
}

static void test_whatif(hc_store *s)
{
	static const char RULE[] =
		"{\"id\":\"" U(5, 1) "\",\"template\":{\"amount_minor\":500,"
		"\"currency\":\"EUR\"},\"frequency\":\"monthly\","
		"\"next_on\":\"2026-12-01\",\"indexation_ppm\":0}";
	char err[256];
	hc_whatif_result r;
	hc_whatif_input in;

	memset(&in, 0, sizeof(in));
	in.amount_minor = 1000;
	in.currency = "EUR";
	in.every = HC_WHATIF_MONTHLY;
	in.on = "2026-12-19";
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "monthly what-if",
		err);
	expect(r.start_balance_minor == 7500 + 3000 + hc_money_convert(6700, 2,
		909090, 2), "what-if starting balance", "wrong");
	expect(r.n_rows == 8u && r.rows[0].month == 1 && r.rows[7].month == 120,
		"what-if horizons", "wrong rows");
	expect(r.rows[3].month == 12 && r.rows[3].extra_horizon_minor == 12000
		&& r.rows[3].extra_year_minor == 12000, "monthly yearly total",
		"wrong total");
	expect(r.rows[3].balance_minor == r.start_balance_minor - 12000,
		"balance after a year", "wrong balance");
	expect(r.baseline_floor_month == 0 && r.floor_month == 0,
		"no floor crossing", "crossed");
	/* once */
	in.every = HC_WHATIF_ONCE;
	in.amount_minor = 5000;
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "once what-if",
		err);
	expect(r.rows[0].extra_first_month_minor == 5000
		&& r.rows[0].extra_year_minor == 5000
		&& r.rows[0].extra_horizon_minor == 5000
		&& r.rows[0].balance_minor == r.start_balance_minor - 5000,
		"once totals", "wrong once");
	/* daily from 19 Dec: 13 days in the first month, 347 in a year */
	in.every = HC_WHATIF_DAILY;
	in.amount_minor = 100;
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "daily what-if",
		err);
	expect(r.rows[0].extra_first_month_minor == 1300,
		"daily first month", "wrong first month");
	expect(r.rows[3].extra_year_minor == 34700, "daily year", "wrong year");
	/* reserve floor: starting balance minus 2500 is crossed in month 3 */
	char floor_pay[128];
	long long floor = r.start_balance_minor - 2500;
	(void)snprintf(floor_pay, sizeof(floor_pay),
		"{\"key\":\"projection.reserve_floor_minor\",\"value\":%lld}", floor);
	emit(s, 1600u, "setting.upsert", floor_pay);
	in.every = HC_WHATIF_MONTHLY;
	in.amount_minor = 1000;
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "floor what-if",
		err);
	expect(r.baseline_floor_month == 0 && r.floor_month == 3,
		"reserve floor crossing", "wrong crossing month");
	/* recurring rule baseline adds 500 a month, and inflation assumption */
	expect(emit(s, 1700u, "rule.create", RULE), "rule.create", "failed");
	expect(hc_action_fx_rate_set(s, 1800u, "2026-12-18", "EUR", "USD", 1100000,
		"provider", NULL, err, sizeof(err)), "rate again", err);
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "rule what-if", err);
	expect(r.rows[0].baseline_expense_month_minor == 500
		&& r.rows[0].expense_month_minor == 1500, "rule baseline", "wrong");
	expect(r.baseline_floor_month == 6, "baseline floor crossing",
		"wrong baseline crossing");
	/* currency conversion of the extra stream and an explicit rate */
	in.currency = "USD";
	in.amount_minor = 1100;
	in.every = HC_WHATIF_ONCE;
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "USD what-if", err);
	expect(r.rows[0].extra_first_month_minor == 1000, "USD converted to EUR",
		"wrong converted amount");
	in.preferred_rate_micro = 1000000;
	expect(hc_whatif_preview(s, &in, &r, err, sizeof(err)), "manual rate what-if",
		err);
	expect(r.rows[0].extra_first_month_minor == 1100, "manual rate conversion",
		"wrong manual amount");
	/* timing: a preview is well inside the 150 ms budget */
	clock_t t0 = clock();
	for(int i = 0; i < 100; i++) {
		(void)hc_whatif_preview(s, &in, &r, err, sizeof(err));
	}
	clock_t t1 = clock();
	const double ms = (double)(t1 - t0) * 1000.0 / (double)CLOCKS_PER_SEC / 100.0;
	(void)printf("what-if: %.3f ms a preview on this device (budget 150 ms)\n", ms);
	expect(ms < 150.0, "what-if budget", "over 150 ms");
}

int main(void)
{
	hc_store *s = open_store();
	if(s == NULL) return 1;
	test_rates_and_transfers(s);
	test_overview(s);
	test_whatif(s);
	hc_store_close(s);
	if(failures != 0) {
		(void)printf("money: %d failure(s)\n", failures);
		return 1;
	}
	(void)printf("money: rates, transfers, overview, locked money and what-if — all pass\n");
	return 0;
}
