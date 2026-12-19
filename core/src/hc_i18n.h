/* hc_i18n.h — message catalogs and locale rules (09, D55).
 *
 * The catalogs are data (the JSON files in core/catalogs, compiled to
 * gen/hc_catalogs.c by defgen); a caller has an ordered list of locales
 * (e.g. "ru", "en") and lookup falls back along it, then to English, then
 * to any shipped catalog, then to the key itself (09 §4). Plurals follow
 * CLDR through ICU4C (D55); numbers, money, dates, case folding and
 * collation are ICU4C's too. The core holds no UI strings.
 */
#ifndef HC_I18N_H
#define HC_I18N_H

#include <stdbool.h>
#include <stddef.h>

#define HC_I18N_LOCALES_MAX 8u
#define HC_I18N_LOCALE_MAX 32u

typedef struct {
	char locales[HC_I18N_LOCALES_MAX][HC_I18N_LOCALE_MAX];
	size_t n;
} hc_i18n;

/* The order: the caller's locales, best first. */
void hc_i18n_init(hc_i18n *i, const char *const *locales, size_t n);

/* The language that catalog lookup would use first: a shipped language
 * code, or "" when no catalog exists. */
const char *hc_i18n_lang(const hc_i18n *i);

/* A catalog string (plain keys pick their whole text; for a plural key
 * tr returns its "other" form, trn picks by the CLDR category of count). */
const char *hc_i18n_tr(const hc_i18n *i, const char *key);
const char *hc_i18n_trn(const hc_i18n *i, const char *key, long long count);

/* Replace {name} placeholders in text with the matching value. An unknown
 * placeholder is left as it is. False when the output does not fit. */
typedef struct {
	const char *name;
	const char *value;
} hc_i18n_arg;

bool hc_i18n_format_text(char *out, size_t cap, const char *text,
	const hc_i18n_arg *args, size_t n_args);
bool hc_i18n_format_key(const hc_i18n *i, char *out, size_t cap,
	const char *key, const hc_i18n_arg *args, size_t n_args);

/* Locale formats (ICU4C): money in its currency and exponent, a number
 * with the locale's grouping and decimal separator, an ISO date in the
 * locale's short date format. False when the value or the output is bad. */
bool hc_i18n_format_money(const hc_i18n *i, char *out, size_t cap,
	long long amount_minor, const char *currency, long long exponent);
bool hc_i18n_format_number(const hc_i18n *i, char *out, size_t cap,
	long long value);
bool hc_i18n_format_date(const hc_i18n *i, char *out, size_t cap,
	const char *iso_date);

/* Unicode NFKC case folding for search and lookup (09 §5); and locale
 * collation: negative, zero or positive. */
bool hc_i18n_fold(const hc_i18n *i, const char *in, char *out, size_t cap);
int hc_i18n_compare(const hc_i18n *i, const char *a, const char *b);

#endif /* HC_I18N_H */
