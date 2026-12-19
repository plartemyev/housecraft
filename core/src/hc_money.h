/* hc_money.h — currency conversion through the fx_rate table, the one
 * rounding rule, and the preferred currency (04 §2.4). The rate of a date
 * is the latest record for the pair on or before it; when only the inverse
 * pair exists it is inverted. Amounts stay exact long long minor units. */
#ifndef HC_MONEY_H
#define HC_MONEY_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_store.h"

#define HC_MONEY_RATE_ONE 1000000ll

/* The rate of base → quote on date (YYYY-MM-DD), as micro units of quote
 * per one unit of base. rate_on gets the record's date (or date itself for
 * the identity); err says why when no record exists. */
bool hc_money_rate(hc_store *s, const char *base, const char *quote,
	const char *date, long long *rate_micro, char rate_on[11], char *err,
	size_t errsz);

/* How many minor units of the `exp_to` currency an amount in `exp_from`
 * minor units becomes at rate_micro (micro), rounded to the nearest minor
 * unit. */
long long hc_money_convert(long long amount_minor, long long exp_from,
	long long rate_micro, long long exp_to);

/* The installation's default currency (setting default_currency, else the
 * first live currency) and its exponent. */
bool hc_money_preferred(hc_store *s, char out[8], long long *exponent,
	char *err, size_t errsz);

/* A currency's minor-unit exponent, false when unknown. */
bool hc_money_exponent(hc_store *s, const char *currency, long long *exponent);

/* Days from date from to date to (YYYY-MM-DD), negative when to is before
 * from; -1 when a date is malformed. */
long long hc_money_days_between(const char *from, const char *to);

#endif /* HC_MONEY_H */
