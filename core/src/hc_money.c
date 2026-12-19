/* hc_money.c — see hc_money.h. */

#include "hc_money.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hc_valid.h"

typedef struct {
	long long rate_micro;
	char on[11];
	char id[HC_ID_TEXT];
	bool found;
} rate_row;

static bool rate_row_cb(void *v, hc_stmt *st)
{
	rate_row *r = v;
	const char *on = hc_stmt_text(st, 1);
	const char *id = hc_stmt_text(st, 2);

	if(on != NULL && id != NULL && strlen(on) < sizeof(r->on)
		&& strlen(id) < sizeof(r->id)) {
		r->rate_micro = hc_stmt_int(st, 0);
		memcpy(r->on, on, strlen(on) + 1u);
		memcpy(r->id, id, strlen(id) + 1u);
		r->found = true;
	}
	return true;
}

static bool rate_query(hc_store *s, const char *base, const char *quote,
	const char *date, rate_row *out)
{
	static const char SQL[] =
		"SELECT rate_micro, \"on\", id FROM fx_rate"
		" WHERE base_currency = ?1 AND quote_currency = ?2"
		"   AND deleted_at IS NULL AND \"on\" <= ?3"
		" ORDER BY \"on\" DESC, id DESC LIMIT 1";
	const char *args[3] = { base, quote, date };

	memset(out, 0, sizeof(*out));
	return hc_store_read(s, SQL, args, 3u, rate_row_cb, out);
}

bool hc_money_rate(hc_store *s, const char *base, const char *quote,
	const char *date, long long *rate_micro, char rate_on[11], char *err,
	size_t errsz)
{
	rate_row r, inv;

	assert(s != NULL);
	assert(base != NULL);
	assert(quote != NULL);
	assert(date != NULL);
	assert(rate_micro != NULL);
	assert(rate_on != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(strcmp(base, quote) == 0) {
		*rate_micro = HC_MONEY_RATE_ONE;
		memcpy(rate_on, date, 11u);
		return true;
	}
	if(!hc_valid_date(date)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "the rate date is not a valid date");
		}
		return false;
	}
	if(!rate_query(s, base, quote, date, &r)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "cannot read the exchange rates");
		}
		return false;
	}
	if(r.found && r.rate_micro > 0) {
		*rate_micro = r.rate_micro;
		memcpy(rate_on, r.on, 11u);
		return true;
	}
	if(!rate_query(s, quote, base, date, &inv)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "cannot read the exchange rates");
		}
		return false;
	}
	if(inv.found && inv.rate_micro > 0) {
		*rate_micro = (HC_MONEY_RATE_ONE * HC_MONEY_RATE_ONE)
			/ inv.rate_micro;
		memcpy(rate_on, inv.on, 11u);
		return true;
	}
	if(err != NULL) {
		(void)snprintf(err, errsz, "no exchange rate from %.7s to %.7s on %.10s",
			base, quote, date);
	}
	return false;
}

long long hc_money_convert(long long amount_minor, long long exp_from,
	long long rate_micro, long long exp_to)
{
	if(exp_from < 0) exp_from = 0;
	if(exp_to < 0) exp_to = 0;
	if(exp_from > 9) exp_from = 9;
	if(exp_to > 9) exp_to = 9;
	const long double scale = powl(10.0L, (long double)(exp_to - exp_from));
	const long double v = (long double)amount_minor * (long double)rate_micro
		/ (long double)HC_MONEY_RATE_ONE * scale;
	if(v > 9.0e18L) return (long long)9.0e18L;
	if(v < -9.0e18L) return (long long)-9.0e18L;
	return (long long)llroundl(v);
}

typedef struct {
	char code[8];
	bool found;
} code_row;

static bool code_row_cb(void *v, hc_stmt *st)
{
	code_row *c = v;
	const char *code = hc_stmt_text(st, 0);

	if(code != NULL && strlen(code) < sizeof(c->code)) {
		memcpy(c->code, code, strlen(code) + 1u);
		c->found = true;
	}
	return true;
}

typedef struct {
	long long exponent;
	bool found;
} exp_row;

static bool exp_cb(void *v, hc_stmt *st)
{
	exp_row *r = v;
	r->exponent = hc_stmt_int(st, 0);
	r->found = true;
	return true;
}

bool hc_money_exponent(hc_store *s, const char *currency, long long *exponent)
{
	static const char SQL[] =
		"SELECT exponent FROM currency WHERE code = ?1 AND deleted_at IS NULL";
	const char *args[1] = { currency };
	exp_row r;

	memset(&r, 0, sizeof(r));
	if(!hc_store_read(s, SQL, args, 1u, exp_cb, &r) || !r.found) {
		return false;
	}
	*exponent = r.exponent;
	return true;
}

bool hc_money_preferred(hc_store *s, char out[8], long long *exponent,
	char *err, size_t errsz)
{
	static const char SET_SQL[] =
		"SELECT json_extract(value, '$') FROM setting WHERE key = 'default_currency'";
	static const char FIRST_SQL[] =
		"SELECT code FROM currency WHERE deleted_at IS NULL ORDER BY code LIMIT 1";
	code_row c;

	assert(s != NULL);
	assert(out != NULL);
	assert(exponent != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	memset(&c, 0, sizeof(c));
	if(!hc_store_read(s, SET_SQL, NULL, 0, code_row_cb, &c) || !c.found) {
		memset(&c, 0, sizeof(c));
		if(!hc_store_read(s, FIRST_SQL, NULL, 0, code_row_cb, &c) || !c.found) {
			if(err != NULL) {
				(void)snprintf(err, errsz, "the installation has no currency");
			}
			return false;
		}
	}
	if(!hc_money_exponent(s, c.code, exponent)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "the preferred currency has no exponent");
		}
		return false;
	}
	memcpy(out, c.code, strlen(c.code) + 1u);
	return true;
}

long long hc_money_days_between(const char *from, const char *to)
{
	int y1, m1, d1, y2, m2, d2;

	if(from == NULL || to == NULL || !hc_valid_date(from) || !hc_valid_date(to)
		|| sscanf(from, "%4d-%2d-%2d", &y1, &m1, &d1) != 3
		|| sscanf(to, "%4d-%2d-%2d", &y2, &m2, &d2) != 3) {
		return -1;
	}
	/* days from the civil epoch, Howard Hinnant's algorithm */
	long long a1 = (14 - m1) / 12, a2 = (14 - m2) / 12;
	long long yy1 = y1 + 4800 - a1, yy2 = y2 + 4800 - a2;
	long long mm1 = m1 + 12 * a1 - 3, mm2 = m2 + 12 * a2 - 3;
	long long j1 = d1 + (153 * mm1 + 2) / 5 + 365 * yy1 + yy1 / 4 - yy1 / 100
		+ yy1 / 400 - 32045;
	long long j2 = d2 + (153 * mm2 + 2) / 5 + 365 * yy2 + yy2 / 4 - yy2 / 100
		+ yy2 / 400 - 32045;
	return j2 - j1;
}
