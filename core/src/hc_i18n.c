/* hc_i18n.c — see hc_i18n.h. */

#include "hc_i18n.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <unicode/ucal.h>
#include <unicode/ucol.h>
#include <unicode/udat.h>
#include <unicode/unorm2.h>
#include <unicode/unum.h>
#include <unicode/upluralrules.h>
#include <unicode/ustring.h>
#include <unicode/utypes.h>

#include "hc_catalogs.h"
#include "hc_valid.h"

#define I18N_UCHAR_BUF 256

static int ascii_lower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

/* Compare a locale ("ru-RU", "ru_RU") with a catalog language by its
 * primary subtag, ignoring ASCII case. */
static bool tag_match(const char *locale, const char *lang)
{
	size_t i = 0;

	if(locale == NULL || lang == NULL) {
		return false;
	}
	while(locale[i] != '\0' && locale[i] != '-' && locale[i] != '_') {
		if(ascii_lower((unsigned char)locale[i])
			!= ascii_lower((unsigned char)lang[i])) {
			return false;
		}
		i++;
	}
	return lang[i] == '\0' && (locale[i] == '\0' || locale[i] == '-'
		|| locale[i] == '_') && i > 0;
}

static int lang_index(const char *lang)
{
	for(size_t i = 0; i < hc_catalog_langs_n; i++) {
		if(strcmp(hc_catalog_langs[i], lang) == 0) {
			return (int)i;
		}
	}
	return -1;
}

static int resolve_lang(const hc_i18n *i, const char *key)
{
	/* the caller's locales, best first, when that catalog has the key */
	for(size_t l = 0; i != NULL && l < i->n; l++) {
		for(size_t c = 0; c < hc_catalog_langs_n; c++) {
			if(!tag_match(i->locales[l], hc_catalog_langs[c])) {
				continue;
			}
			for(size_t e = 0; e < hc_catalog_entries_n; e++) {
				if(strcmp(hc_catalog_entries[e].key, key) == 0
					&& strcmp(hc_catalog_entries[e].lang, hc_catalog_langs[c]) == 0) {
					return (int)c;
				}
			}
		}
	}
	/* then English, then any shipped catalog */
	int en = lang_index("en");
	for(int pass = 0; pass < 2; pass++) {
		const int c = (pass == 0) ? en : -1;
		if(pass == 0 && c < 0) {
			continue;
		}
		for(size_t ci = 0; ci < (pass == 0 ? 1u : hc_catalog_langs_n); ci++) {
			const size_t idx = (pass == 0) ? (size_t)c : ci;
			for(size_t e = 0; e < hc_catalog_entries_n; e++) {
				if(strcmp(hc_catalog_entries[e].key, key) == 0
					&& strcmp(hc_catalog_entries[e].lang, hc_catalog_langs[idx]) == 0) {
					return (int)idx;
				}
			}
		}
	}
	return -1;
}

/* The text of key in catalog language c; plural empty for plain, or one of
 * the CLDR categories; falls back to "other" within the language. */
static const char *find_text(int c, const char *key, const char *plural)
{
	(void)c;
	const char *other = NULL;

	if(c < 0) {
		return NULL;
	}
	for(size_t e = 0; e < hc_catalog_entries_n; e++) {
		const hc_catalog_entry *en = &hc_catalog_entries[e];
		if(strcmp(en->key, key) != 0
			|| strcmp(en->lang, hc_catalog_langs[c]) != 0) {
			continue;
		}
		if(plural == NULL) {
			if(en->plural[0] == '\0') {
				return en->text;
			}
			if(strcmp(en->plural, "other") == 0) {
				other = en->text;
			}
			continue;
		}
		if(plural[0] == '\0') {
			continue; /* a plain string is its own plural form */
		}
		if(strcmp(en->plural, plural) == 0) {
			return en->text;
		}
		if(strcmp(en->plural, "other") == 0) {
			other = en->text;
		}
	}
	return other;
}

/* The plural template for a key, or the key's plain text when it has no
 * forms. */
static const char *plural_text(const hc_i18n *i, const char *key,
	long long count, int c)
{
	UErrorCode status = U_ZERO_ERROR;
	(void)i;
	UChar keyword[32];
	int32_t kw_len = 0;
	char cat[32];

	if(c < 0) {
		return NULL;
	}
	/* a plain string entry answers as it is */
	for(size_t e = 0; e < hc_catalog_entries_n; e++) {
		const hc_catalog_entry *en = &hc_catalog_entries[e];
		if(strcmp(en->key, key) == 0
			&& strcmp(en->lang, hc_catalog_langs[c]) == 0) {
			if(en->plural[0] == '\0') {
				return en->text;
			}
			break;
		}
	}
	UPluralRules *rules = uplrules_open(hc_catalog_langs[c], &status);
	if(U_FAILURE(status) || rules == NULL) {
		return find_text(c, key, "other");
	}
	status = U_ZERO_ERROR;
	uplrules_select(rules, (double)count, keyword, 32, &status);
	uplrules_close(rules);
	if(U_FAILURE(status)) {
		return find_text(c, key, "other");
	}
	status = U_ZERO_ERROR;
	for(int32_t k = 0; k < 32 && keyword[k] != 0; k++) {
		kw_len = k + 1;
	}
	if(kw_len <= 0 || kw_len >= (int32_t)sizeof(cat)) {
		return find_text(c, key, "other");
	}
	/* the keyword is ASCII */
	for(int32_t k = 0; k < kw_len; k++) {
		cat[k] = (char)keyword[k];
	}
	cat[kw_len] = '\0';
	return find_text(c, key, cat);
}

void hc_i18n_init(hc_i18n *i, const char *const *locales, size_t n)
{
	assert(i != NULL);

	memset(i, 0, sizeof(*i));
	for(size_t l = 0; l < n && l < HC_I18N_LOCALES_MAX; l++) {
		if(locales[l] == NULL || locales[l][0] == '\0') {
			continue;
		}
		(void)snprintf(i->locales[i->n], sizeof(i->locales[i->n]), "%s",
			locales[l]);
		i->n++;
	}
	if(i->n == 0) {
		(void)snprintf(i->locales[0], sizeof(i->locales[0]), "en");
		i->n = 1;
	}
}

const char *hc_i18n_lang(const hc_i18n *i)
{
	for(size_t l = 0; i != NULL && l < i->n; l++) {
		for(size_t c = 0; c < hc_catalog_langs_n; c++) {
			if(tag_match(i->locales[l], hc_catalog_langs[c])) {
				return hc_catalog_langs[c];
			}
		}
	}
	if(lang_index("en") >= 0) {
		return "en";
	}
	return hc_catalog_langs_n > 0 ? hc_catalog_langs[0] : "";
}

const char *hc_i18n_tr(const hc_i18n *i, const char *key)
{
	if(key == NULL) {
		return "";
	}
	const int c = resolve_lang(i, key);
	const char *t = find_text(c, key, NULL);
	if(t != NULL) {
		return t;
	}
	/* a plural-only entry has no plain row; use its other form */
	t = find_text(c, key, "other");
	return t != NULL ? t : key;
}

const char *hc_i18n_trn(const hc_i18n *i, const char *key, long long count)
{
	if(key == NULL) {
		return "";
	}
	const int c = resolve_lang(i, key);
	const char *t = plural_text(i, key, count, c);
	if(t != NULL) {
		return t;
	}
	return hc_i18n_tr(i, key);
}

static bool placeholder_ok(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
		|| (c >= '0' && c <= '9') || c == '_';
}

bool hc_i18n_format_text(char *out, size_t cap, const char *text,
	const hc_i18n_arg *args, size_t n_args)
{
	size_t used = 0;

	assert(out != NULL || cap == 0);
	if(cap == 0) {
		return false;
	}
	if(text == NULL) {
		text = "";
	}
	for(size_t p = 0; text[p] != '\0'; ) {
		if(text[p] == '{') {
			size_t q = p + 1u;
			while(text[q] != '\0' && text[q] != '}' && placeholder_ok(text[q])) {
				q++;
			}
			if(text[q] == '}' && q > p + 1u) {
				const size_t len = q - p - 1u;
				const char *val = NULL;
				for(size_t a = 0; a < n_args; a++) {
					if(args[a].name != NULL && strlen(args[a].name) == len
						&& memcmp(args[a].name, text + p + 1u, len) == 0) {
						val = args[a].value != NULL ? args[a].value : "";
						break;
					}
				}
				if(val != NULL) {
					const size_t vl = strlen(val);
					if(used + vl + 1u > cap) {
						return false;
					}
					memcpy(out + used, val, vl);
					used += vl;
					p = q + 1u;
					continue;
				}
			}
		}
		if(used + 2u > cap) {
			return false;
		}
		out[used++] = text[p++];
	}
	out[used] = '\0';
	return true;
}

bool hc_i18n_format_key(const hc_i18n *i, char *out, size_t cap,
	const char *key, const hc_i18n_arg *args, size_t n_args)
{
	return hc_i18n_format_text(out, cap, hc_i18n_tr(i, key), args, n_args);
}

/* UTF-8 → UChar, a fixed buffer for the small format results. */
static bool to_uchar(const char *s, UChar *out, int32_t cap, int32_t *len)
{
	UErrorCode status = U_ZERO_ERROR;
	UErrorCode pre = U_ZERO_ERROR;
	int32_t need = 0;

	if(s == NULL) {
		s = "";
	}
	u_strFromUTF8(NULL, 0, &need, s, -1, &pre);
	if(need < 0 || need > cap) {
		return false;
	}
	u_strFromUTF8(out, cap, len, s, -1, &status);
	return U_SUCCESS(status);
}

static bool from_uchar(const UChar *s, int32_t len, char *out, size_t cap)
{
	UErrorCode status = U_ZERO_ERROR;
	int32_t need = 0;

	u_strToUTF8(NULL, 0, &need, s, len, &status);
	status = U_ZERO_ERROR;
	if(need < 0 || (size_t)need + 1u > cap) {
		return false;
	}
	int32_t got = 0;
	u_strToUTF8(out, (int32_t)cap, &got, s, len, &status);
	if(U_FAILURE(status)) {
		return false;
	}
	out[got] = '\0';
	return true;
}

static const char *locale_of(const hc_i18n *i, char *buf, size_t cap)
{
	const char *lang = hc_i18n_lang(i);

	(void)snprintf(buf, cap, "%s", lang != NULL && lang[0] != '\0' ? lang : "en");
	return buf;
}

static bool format_decimal(const char *locale, unsigned long long mag,
	int exp, char *out, size_t cap)
{
	char dec[64];
	size_t n = 0;
	unsigned long long whole = mag, frac = 0, p = 1;

	if(exp < 0) {
		exp = 0;
	}
	if(exp > 18) {
		return false;
	}
	for(int k = 0; k < exp; k++) {
		p *= 10u;
	}
	frac = mag % p;
	whole = mag / p;
	(void)snprintf(dec, sizeof(dec), "%llu", whole);
	n = strlen(dec);
	if(exp > 0) {
		char f[24];
		(void)snprintf(f, sizeof(f), "%0*llu", exp, frac);
		dec[n++] = '.';
		memcpy(dec + n, f, (size_t)exp);
		n += (size_t)exp;
	}
	dec[n] = '\0';
	UErrorCode status = U_ZERO_ERROR;
	UNumberFormat *nf = unum_open(UNUM_DECIMAL, NULL, 0, locale, NULL, &status);
	if(U_FAILURE(status) || nf == NULL) {
		return false;
	}
	unum_setAttribute(nf, UNUM_FRACTION_DIGITS, exp);
	unum_setAttribute(nf, UNUM_MAX_FRACTION_DIGITS, exp);
	unum_setAttribute(nf, UNUM_MIN_FRACTION_DIGITS, exp);
	unum_setAttribute(nf, UNUM_GROUPING_USED, 1);
	UChar ubuf[I18N_UCHAR_BUF];
	int32_t ulen = unum_formatDecimal(nf, dec, (int32_t)n, ubuf,
		I18N_UCHAR_BUF, NULL, &status);
	unum_close(nf);
	if(U_FAILURE(status) || ulen < 0 || ulen >= I18N_UCHAR_BUF) {
		return false;
	}
	return from_uchar(ubuf, ulen, out, cap);
}

bool hc_i18n_format_number(const hc_i18n *i, char *out, size_t cap,
	long long value)
{
	char locale[HC_I18N_LOCALE_MAX];

	assert(out != NULL);
	if(cap == 0) {
		return false;
	}
	locale_of(i, locale, sizeof(locale));
	const unsigned long long mag = value < 0
		? (unsigned long long)(-(value + 1)) + 1u : (unsigned long long)value;
	char mag_out[128];
	if(!format_decimal(locale, mag, 0, mag_out, sizeof(mag_out))) {
		return false;
	}
	const int w = snprintf(out, cap, "%s%s", value < 0 ? "-" : "", mag_out);
	return w > 0 && (size_t)w < cap;
}

bool hc_i18n_format_money(const hc_i18n *i, char *out, size_t cap,
	long long amount_minor, const char *currency, long long exponent)
{
	char locale[HC_I18N_LOCALE_MAX];
	char locbuf[HC_I18N_LOCALE_MAX];
	UErrorCode status = U_ZERO_ERROR;
	UChar ubuf[I18N_UCHAR_BUF];
	UChar code[8];

	assert(out != NULL);
	assert(currency != NULL);
	if(cap == 0 || exponent < 0 || exponent > 6 || strlen(currency) > 7u) {
		return false;
	}
	locale_of(i, locale, sizeof(locale));
	(void)snprintf(locbuf, sizeof(locbuf), "%s", locale);
	UNumberFormat *nf = unum_open(UNUM_CURRENCY_ISO, NULL, 0, locbuf, NULL,
		&status);
	if(U_FAILURE(status) || nf == NULL) {
		return false;
	}
	int32_t clen = 0;
	if(!to_uchar(currency, code, 8, &clen)) {
		unum_close(nf);
		return false;
	}
	unum_setTextAttribute(nf, UNUM_CURRENCY_CODE, code, clen, &status);
	unum_setAttribute(nf, UNUM_FRACTION_DIGITS, (int32_t)exponent);
	unum_setAttribute(nf, UNUM_MAX_FRACTION_DIGITS, (int32_t)exponent);
	unum_setAttribute(nf, UNUM_MIN_FRACTION_DIGITS, (int32_t)exponent);
	if(U_FAILURE(status)) {
		unum_close(nf);
		return false;
	}
	/* exact decimal text of the major amount */
	const bool neg = amount_minor < 0;
	const unsigned long long mag = neg
		? (unsigned long long)(-(amount_minor + 1)) + 1u
		: (unsigned long long)amount_minor;
	unsigned long long p = 1, frac, whole;
	for(long long k = 0; k < exponent; k++) {
		p *= 10u;
	}
	whole = mag / p;
	frac = mag % p;
	char dec[64];
	size_t n = 0;
	const int w = snprintf(dec, sizeof(dec), "%s%llu", neg ? "-" : "", whole);
	if(w < 0 || (size_t)w >= sizeof(dec)) {
		unum_close(nf);
		return false;
	}
	n = (size_t)w;
	if(exponent > 0) {
		char f[24];
		(void)snprintf(f, sizeof(f), "%0*llu", (int)exponent, frac);
		dec[n++] = '.';
		memcpy(dec + n, f, (size_t)exponent);
		n += (size_t)exponent;
	}
	dec[n] = '\0';
	int32_t ulen = unum_formatDecimal(nf, dec, (int32_t)n, ubuf,
		I18N_UCHAR_BUF, NULL, &status);
	unum_close(nf);
	if(U_FAILURE(status) || ulen < 0 || ulen >= I18N_UCHAR_BUF) {
		return false;
	}
	return from_uchar(ubuf, ulen, out, cap);
}

bool hc_i18n_format_date(const hc_i18n *i, char *out, size_t cap,
	const char *iso_date)
{
	char locale[HC_I18N_LOCALE_MAX];
	int y = 0, mo = 0, d = 0;
	UErrorCode status = U_ZERO_ERROR;
	UChar ubuf[I18N_UCHAR_BUF];

	assert(out != NULL);
	if(cap == 0 || iso_date == NULL || !hc_valid_date(iso_date)) {
		return false;
	}
	if(sscanf(iso_date, "%4d-%2d-%2d", &y, &mo, &d) != 3) {
		return false;
	}
	locale_of(i, locale, sizeof(locale));
	UDateFormat *df = udat_open(UDAT_SHORT, UDAT_SHORT, locale, NULL, 0, NULL,
		0, &status);
	if(U_FAILURE(status) || df == NULL) {
		return false;
	}
	UCalendar *cal = ucal_open(NULL, 0, locale, UCAL_DEFAULT, &status);
	if(U_FAILURE(status) || cal == NULL) {
		udat_close(df);
		return false;
	}
	UChar uzone[4];
	int32_t zlen = 0;
	if(!to_uchar("UTC", uzone, 4, &zlen)) {
		ucal_close(cal);
		udat_close(df);
		return false;
	}
	ucal_setTimeZone(cal, uzone, zlen, &status);
	ucal_clear(cal);
	ucal_set(cal, UCAL_YEAR, y);
	ucal_set(cal, UCAL_MONTH, mo - 1);
	ucal_set(cal, UCAL_DATE, d);
	UDate t = ucal_getMillis(cal, &status);
	ucal_close(cal);
	if(U_FAILURE(status)) {
		udat_close(df);
		return false;
	}
	int32_t ulen = udat_format(df, t, ubuf, I18N_UCHAR_BUF, NULL, &status);
	udat_close(df);
	if(U_FAILURE(status) || ulen < 0 || ulen >= I18N_UCHAR_BUF) {
		return false;
	}
	return from_uchar(ubuf, ulen, out, cap);
}

bool hc_i18n_fold(const hc_i18n *i, const char *in, char *out, size_t cap)
{
	UErrorCode status = U_ZERO_ERROR;
	UChar src[512], dst[512];
	int32_t slen = 0;

	assert(out != NULL);
	if(cap == 0 || in == NULL) {
		return false;
	}
	(void)i;
	if(!to_uchar(in, src, 512, &slen)) {
		return false;
	}
	const UNormalizer2 *nf = unorm2_getNFKCCasefoldInstance(&status);
	if(U_FAILURE(status) || nf == NULL) {
		return false;
	}
	int32_t dlen = unorm2_normalize(nf, src, slen, dst, 512, &status);
	if(U_FAILURE(status) || dlen < 0) {
		return false;
	}
	return from_uchar(dst, dlen, out, cap);
}

int hc_i18n_compare(const hc_i18n *i, const char *a, const char *b)
{
	char locale[HC_I18N_LOCALE_MAX];
	UErrorCode status = U_ZERO_ERROR;

	if(a == NULL) {
		a = "";
	}
	if(b == NULL) {
		b = "";
	}
	locale_of(i, locale, sizeof(locale));
	UCollator *c = ucol_open(locale, &status);
	if(U_FAILURE(status) || c == NULL) {
		const int r = strcmp(a, b);
		return (r < 0) ? -1 : (r > 0) ? 1 : 0;
	}
	UCollationResult r = ucol_strcollUTF8(c, a, -1, b, -1, &status);
	ucol_close(c);
	if(U_FAILURE(status)) {
		const int s = strcmp(a, b);
		return (s < 0) ? -1 : (s > 0) ? 1 : 0;
	}
	return (r == UCOL_LESS) ? -1 : (r == UCOL_GREATER) ? 1 : 0;
}
