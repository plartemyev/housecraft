/* hc_whatif.h — the what-if preview (04 §5, D16): one extra expense
 * stream expanded once, daily, weekly or monthly over the default horizons
 * (1, 3, 6, 12, 24, 36, 60, 120 months), folded into the baseline of the
 * same projection function. The amount stays in its own currency and is
 * converted to the installation's preferred currency at today's rate (or
 * an explicit rate); inflation comes from the assumption
 * `inflation.annual_ppm` when present. The budget on the baseline phone is
 * 150 ms (01 §4); the work is a few hundred bounded steps.
 */
#ifndef HC_WHATIF_H
#define HC_WHATIF_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_store.h"

#define HC_WHATIF_HORIZONS_MAX 8u
#define HC_WHATIF_MONTHS_MAX 120

typedef enum {
	HC_WHATIF_ONCE = 0,
	HC_WHATIF_DAILY,
	HC_WHATIF_WEEKLY,
	HC_WHATIF_MONTHLY
} hc_whatif_every;

typedef struct {
	long long amount_minor; /* one occurrence, in currency's minor units */
	const char *currency;
	hc_whatif_every every;
	unsigned weekdays; /* weekly mask: bit 0 Monday .. bit 6 Sunday; 0 = on's weekday */
	const char *on;    /* YYYY-MM-DD: today/start and rate date */
	long long preferred_rate_micro; /* 0 = the stored rate on that date */
} hc_whatif_input;

typedef struct {
	int month; /* horizon in months */
	long long extra_first_month_minor;
	long long extra_year_minor; /* next 12 months from today */
	long long extra_horizon_minor;
	long long baseline_expense_month_minor;
	long long expense_month_minor;
	long long baseline_balance_minor;
	long long balance_minor;
} hc_whatif_row;

typedef struct {
	char preferred_currency[8];
	long long preferred_exponent;
	long long start_balance_minor;
	long long reserve_floor_minor;
	int baseline_floor_month; /* first month the floor is crossed, 0 = never */
	int floor_month;
	size_t n_rows;
	hc_whatif_row rows[HC_WHATIF_HORIZONS_MAX];
} hc_whatif_result;

bool hc_whatif_preview(hc_store *s, const hc_whatif_input *in,
	hc_whatif_result *out, char *err, size_t errsz);

#endif /* HC_WHATIF_H */
