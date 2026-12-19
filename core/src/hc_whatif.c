/* hc_whatif.c — see hc_whatif.h. */

#include "hc_whatif.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hc_money.h"
#include "hc_valid.h"

#define WHATIF_RULES_MAX 32u

static bool leap_year(int y)
{
	return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int days_in_month(int y, int m)
{
	static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

	if(m < 1 || m > 12) {
		return 30;
	}
	return (m == 2 && leap_year(y)) ? 29 : d[m - 1];
}

static long long days_from_civil(int y, int m, int d)
{
	const long long a = (14 - m) / 12;
	const long long yy = y + 4800 - a;
	const long long mm = m + 12 * a - 3;

	return d + (153 * mm + 2) / 5 + 365 * yy + yy / 4 - yy / 100 + yy / 400
		- 32045;
}

static int weekday_of(int y, int m, int d)
{
	return (int)((days_from_civil(y, m, d) + 3) % 7);
}

static bool parse_date(const char *s, int *y, int *m, int *d)
{
	return s != NULL && hc_valid_date(s)
		&& sscanf(s, "%4d-%2d-%2d", y, m, d) == 3;
}

typedef struct {
	long long value;
	bool found;
} int_row;

static bool int_cb(void *v, hc_stmt *st)
{
	int_row *r = v;
	r->value = hc_stmt_int(st, 0);
	r->found = true;
	return true;
}

static bool setting_int(hc_store *s, const char *key, long long *out)
{
	static const char SQL[] =
		"SELECT json_extract(value, '$') FROM setting WHERE key = ?1";
	const char *args[1] = { key };
	int_row r;

	memset(&r, 0, sizeof(r));
	if(!hc_store_read(s, SQL, args, 1u, int_cb, &r) || !r.found) {
		return false;
	}
	*out = r.value;
	return true;
}

typedef struct {
	long long low, high;
	bool found;
} pair_row;

static bool pair_cb(void *v, hc_stmt *st)
{
	pair_row *p = v;
	p->low = hc_stmt_int(st, 0);
	p->high = hc_stmt_int(st, 1);
	p->found = true;
	return true;
}

static long long inflation_ppm(hc_store *s)
{
	static const char SQL[] =
		"SELECT value_low_micro, value_high_micro FROM assumption"
		" WHERE key = 'inflation.annual_ppm' AND deleted_at IS NULL"
		" ORDER BY COALESCE(valid_from, ''), id DESC LIMIT 1";
	pair_row p;

	memset(&p, 0, sizeof(p));
	if(!hc_store_read(s, SQL, NULL, 0, pair_cb, &p) || !p.found) {
		return 0;
	}
	return (p.low + p.high) / 2;
}

typedef struct {
	long long amount;
	char currency[8];
	char freq[24];
	char next_on[11];
	char end_on[11];
	long long indexation_ppm;
	bool income;
	bool found;
} raw_rule;

typedef struct {
	raw_rule r[WHATIF_RULES_MAX];
	size_t n;
	bool overflow;
} raw_rules;

static bool raw_rule_cb(void *v, hc_stmt *st)
{
	raw_rules *c = v;
	const char *cur = hc_stmt_text(st, 1);
	const char *freq = hc_stmt_text(st, 3);
	const char *next = hc_stmt_text(st, 4);
	const char *end = hc_stmt_text(st, 6);

	if(c->n >= WHATIF_RULES_MAX) {
		c->overflow = true;
		return true;
	}
	if(cur == NULL || freq == NULL || next == NULL || end == NULL
		|| strlen(cur) >= sizeof(c->r[c->n].currency)
		|| strlen(freq) >= sizeof(c->r[c->n].freq)
		|| strlen(next) >= 11u || strlen(end) >= 11u) {
		c->overflow = true;
		return true;
	}
	raw_rule *r = &c->r[c->n++];
	memset(r, 0, sizeof(*r));
	r->amount = hc_stmt_int(st, 0);
	(void)snprintf(r->currency, sizeof(r->currency), "%s", cur);
	(void)snprintf(r->freq, sizeof(r->freq), "%s", freq);
	(void)snprintf(r->next_on, sizeof(r->next_on), "%s", next);
	(void)snprintf(r->end_on, sizeof(r->end_on), "%s", end);
	r->income = hc_stmt_int(st, 2) != 0;
	r->indexation_ppm = hc_stmt_int(st, 5);
	r->found = true;
	return true;
}

typedef struct {
	char currency[8];
	long long exponent;
	long long amount;
} acct_bal;

typedef struct {
	acct_bal b[64];
	size_t n;
	bool overflow;
} acct_list;

static bool acct_bal_cb(void *v, hc_stmt *st)
{
	acct_list *c = v;
	const char *cur = hc_stmt_text(st, 0);

	if(c->n >= 64u || cur == NULL || strlen(cur) >= sizeof(c->b[c->n].currency)) {
		c->overflow = true;
		return true;
	}
	acct_bal *b = &c->b[c->n++];
	b->exponent = hc_stmt_int(st, 1);
	b->amount = hc_stmt_int(st, 2);
	memcpy(b->currency, cur, strlen(cur) + 1u);
	return true;
}

static bool rate_for(hc_store *s, const char *cur, const char *pref,
	const char *on, long long override, long long *rate, char *err, size_t errsz)
{
	if(strcmp(cur, pref) == 0) {
		*rate = HC_MONEY_RATE_ONE;
		return true;
	}
	if(override > 0) {
		*rate = override;
		return true;
	}
	char rate_on[11];
	if(!hc_money_rate(s, cur, pref, on, rate, rate_on, err, errsz)) {
		return false;
	}
	return true;
}

typedef struct {
	long long amount_pref;
	long long growth_ppm;
	int ny, nm, nd;
	int ey, em, ed;
	bool end_set;
	char freq[24];
	bool income;
} rule_calc;

static int rule_month_count(const rule_calc *r, int y, int mon)
{
	const int abs_m = y * 12 + mon;
	const int next_m = r->ny * 12 + r->nm;
	if(abs_m < next_m) {
		return 0;
	}
	if(r->end_set && abs_m > r->ey * 12 + r->em) {
		return 0;
	}
	const int days = days_in_month(y, mon);
	int first = (abs_m == next_m) ? r->nd : 1;
	int last = days;
	if(r->end_set && abs_m == r->ey * 12 + r->em) {
		last = r->ed;
	}
	if(first > last) {
		return 0;
	}
	if(strcmp(r->freq, "daily") == 0) {
		return last - first + 1;
	}
	if(strcmp(r->freq, "weekly") == 0) {
		const int wd = weekday_of(r->ny, r->nm, r->nd);
		int n = 0;
		for(int d = first; d <= last; d++) {
			if(weekday_of(y, mon, d) == wd) n++;
		}
		return n;
	}
	if(strcmp(r->freq, "monthly") == 0) {
		return 1;
	}
	if(strcmp(r->freq, "quarterly") == 0) {
		return ((abs_m - next_m) % 3 == 0) ? 1 : 0;
	}
	if(strcmp(r->freq, "yearly") == 0) {
		return (mon == r->nm) ? 1 : 0;
	}
	return 0;
}

static int extra_occurrences(const hc_whatif_input *in, int y, int mon,
	int first_day, int on_wd, bool first_month)
{
	const int days = days_in_month(y, mon);
	const int from = first_month ? first_day : 1;
	if(from > days) {
		return 0;
	}
	switch(in->every) {
	case HC_WHATIF_ONCE:
		return first_month ? 1 : 0;
	case HC_WHATIF_DAILY:
		return days - from + 1;
	case HC_WHATIF_WEEKLY: {
		unsigned mask = in->weekdays;
		if(mask == 0u) {
			mask = 1u << (unsigned)on_wd;
		}
		int n = 0;
		for(int d = from; d <= days; d++) {
			if((mask & (1u << (unsigned)weekday_of(y, mon, d))) != 0u) {
				n++;
			}
		}
		return n;
	}
	case HC_WHATIF_MONTHLY:
		return 1;
	}
	return 0;
}

static int first_floor_cross(const long long *exp, const long long *inc,
	const long long *extra, int max_months, long long start, long long floor)
{
	long long bal = start;
	for(int m = 1; m <= max_months; m++) {
		bal += inc[m - 1] - exp[m - 1] - (extra != NULL ? extra[m - 1] : 0);
		if(bal < floor) {
			return m;
		}
	}
	return 0;
}

bool hc_whatif_preview(hc_store *s, const hc_whatif_input *in,
	hc_whatif_result *out, char *err, size_t errsz)
{
	static const int HORIZONS[HC_WHATIF_HORIZONS_MAX] = { 1, 3, 6, 12, 24,
		36, 60, 120 };
	long long base_exp[HC_WHATIF_MONTHS_MAX];
	long long base_inc[HC_WHATIF_MONTHS_MAX];
	long long extra[HC_WHATIF_MONTHS_MAX];
	rule_calc rules[WHATIF_RULES_MAX];
	raw_rules raw;
	acct_list accounts;
	long long rate = HC_MONEY_RATE_ONE;
	long long start_balance = 0;
	long long floor = 0;
	int y = 0, m = 0, d = 0;

	assert(s != NULL);
	assert(in != NULL);
	assert(out != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	memset(out, 0, sizeof(*out));
	memset(&raw, 0, sizeof(raw));
	memset(&accounts, 0, sizeof(accounts));
	memset(base_exp, 0, sizeof(base_exp));
	memset(base_inc, 0, sizeof(base_inc));
	memset(extra, 0, sizeof(extra));
	if(in->amount_minor <= 0 || in->currency == NULL
		|| in->currency[0] == '\0' || !parse_date(in->on, &y, &m, &d)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "the what-if input is not valid");
		}
		return false;
	}
	if(in->every != HC_WHATIF_ONCE && in->every != HC_WHATIF_DAILY
		&& in->every != HC_WHATIF_WEEKLY && in->every != HC_WHATIF_MONTHLY) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "the recurrence is not known");
		}
		return false;
	}
	if(!hc_money_preferred(s, out->preferred_currency,
		&out->preferred_exponent, err, errsz)) {
		return false;
	}
	static const char ACC_SQL[] =
		"SELECT a.currency, c.exponent, COALESCE(SUM(sp.amount_minor), 0)"
		" FROM account a JOIN currency c ON c.code = a.currency"
		" LEFT JOIN split sp ON sp.account_id = a.id AND sp.deleted_at IS NULL"
		" WHERE a.deleted_at IS NULL AND a.type IN ('asset', 'liability')"
		" GROUP BY a.id ORDER BY a.currency, a.id";
	if(!hc_store_read(s, ACC_SQL, NULL, 0, acct_bal_cb, &accounts)
		|| accounts.overflow) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "cannot read the accounts");
		}
		return false;
	}
	for(size_t i = 0; i < accounts.n; i++) {
		if(accounts.b[i].amount == 0) continue;
		if(!rate_for(s, accounts.b[i].currency, out->preferred_currency, in->on,
			0, &rate, err, errsz)) {
			return false;
		}
		start_balance += hc_money_convert(accounts.b[i].amount,
			accounts.b[i].exponent, rate, out->preferred_exponent);
	}
	if(!setting_int(s, "projection.reserve_floor_minor", &floor)) {
		floor = 0;
	}
	const long long inflation = inflation_ppm(s);
	const char *rule_sql =
		"SELECT json_extract(template, '$.amount_minor'),"
		" COALESCE(json_extract(template, '$.currency'), ''),"
		" COALESCE(json_extract(template, '$.income'), 0),"
		" frequency, next_on, indexation_ppm, COALESCE(end_on, '')"
		" FROM recurring_rule WHERE deleted_at IS NULL ORDER BY id";
	if(!hc_store_read(s, rule_sql, NULL, 0, raw_rule_cb, &raw)
		|| raw.overflow) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "cannot read the recurring rules");
		}
		return false;
	}
	for(size_t i = 0; i < raw.n; i++) {
		rule_calc *r = &rules[i];
		memset(r, 0, sizeof(*r));
		const raw_rule *q = &raw.r[i];
		if(q->amount < 0 || !parse_date(q->next_on, &r->ny, &r->nm, &r->nd)) {
			if(err != NULL) {
				(void)snprintf(err, errsz, "a recurring rule is not valid");
			}
			return false;
		}
		if(q->end_on[0] != '\0') {
			if(!parse_date(q->end_on, &r->ey, &r->em, &r->ed)) {
				if(err != NULL) {
					(void)snprintf(err, errsz, "a recurring rule has a bad end date");
				}
				return false;
			}
			r->end_set = true;
		}
		(void)snprintf(r->freq, sizeof(r->freq), "%s", q->freq);
		r->income = q->income;
		long long amount_pref = q->amount;
		if(q->currency[0] != '\0' && strcmp(q->currency, out->preferred_currency) != 0) {
			long long e = 0;
			if(!hc_money_exponent(s, q->currency, &e)
				|| !rate_for(s, q->currency, out->preferred_currency, in->on, 0,
					&rate, err, errsz)) {
				return false;
			}
			amount_pref = hc_money_convert(q->amount, e, rate,
				out->preferred_exponent);
		}
		r->amount_pref = amount_pref;
		r->growth_ppm = q->indexation_ppm != 0 ? q->indexation_ppm : inflation;
	}
	for(int i = 0; i < HC_WHATIF_MONTHS_MAX; i++) {
		const int abs_m = (y * 12 + (m - 1)) + i;
		const int yi = abs_m / 12;
		const int mi = abs_m % 12 + 1;
		for(size_t r = 0; r < raw.n; r++) {
			const int cnt = rule_month_count(&rules[r], yi, mi);
			if(cnt <= 0) continue;
			const long double g = powl(1.0L
				+ (long double)rules[r].growth_ppm / 1000000.0L,
				(long double)i / 12.0L);
			const long long amt = (long long)llroundl(
				(long double)rules[r].amount_pref * g) * cnt;
			if(rules[r].income) base_inc[i] += amt;
			else base_exp[i] += amt;
		}
	}
	long long extra_pref = in->amount_minor;
	if(strcmp(in->currency, out->preferred_currency) != 0) {
		long long e = 0;
		if(!hc_money_exponent(s, in->currency, &e)
			|| !rate_for(s, in->currency, out->preferred_currency, in->on,
				in->preferred_rate_micro, &rate, err, errsz)) {
			return false;
		}
		extra_pref = hc_money_convert(in->amount_minor, e, rate,
			out->preferred_exponent);
	}
	const int on_wd = weekday_of(y, m, d);
	for(int i = 0; i < HC_WHATIF_MONTHS_MAX; i++) {
		const int abs_m = (y * 12 + (m - 1)) + i;
		const int yi = abs_m / 12;
		const int mi = abs_m % 12 + 1;
		const int cnt = extra_occurrences(in, yi, mi, d, on_wd, i == 0);
		const long double g = powl(1.0L + (long double)inflation / 1000000.0L,
			(long double)i / 12.0L);
		extra[i] = cnt * (long long)llroundl((long double)extra_pref * g);
	}
	out->start_balance_minor = start_balance;
	out->reserve_floor_minor = floor;
	out->baseline_floor_month = first_floor_cross(base_exp, base_inc, NULL,
		HC_WHATIF_MONTHS_MAX, start_balance, floor);
	out->floor_month = first_floor_cross(base_exp, base_inc, extra,
		HC_WHATIF_MONTHS_MAX, start_balance, floor);
	{
		long long bal_b = start_balance, bal_w = start_balance;
		long long cum_b[HC_WHATIF_MONTHS_MAX + 1], cum_w[HC_WHATIF_MONTHS_MAX + 1];
		cum_b[0] = start_balance;
		cum_w[0] = start_balance;
		for(int i = 0; i < HC_WHATIF_MONTHS_MAX; i++) {
			bal_b += base_inc[i] - base_exp[i];
			bal_w += base_inc[i] - base_exp[i] - extra[i];
			cum_b[i + 1] = bal_b;
			cum_w[i + 1] = bal_w;
		}
		for(size_t h = 0; h < HC_WHATIF_HORIZONS_MAX; h++) {
			const int months = HORIZONS[h];
			hc_whatif_row *row = &out->rows[out->n_rows++];
			memset(row, 0, sizeof(*row));
			row->month = months;
			row->extra_first_month_minor = extra[0];
			for(int i = 0; i < 12; i++) row->extra_year_minor += extra[i];
			for(int i = 0; i < months; i++) row->extra_horizon_minor += extra[i];
			row->baseline_expense_month_minor = base_exp[0];
			row->expense_month_minor = base_exp[0] + extra[0];
			row->baseline_balance_minor = cum_b[months];
			row->balance_minor = cum_w[months];
		}
	}
	return true;
}
