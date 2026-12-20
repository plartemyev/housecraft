/* test_i18n.c — message catalogs and locale rules (09, D55). */
#include <stdio.h>
#include <string.h>

#include "hc_catalogs.h"
#include "hc_i18n.h"

static int failures;

static void expect(bool ok, const char *what, const char *why)
{
	if(!ok) {
		failures++;
		(void)printf("FAIL %s: %s\n", what, why);
	}
}

int main(void)
{
	hc_i18n ru, en, fallback, empty;
	static const char *const ru_loc[] = { "ru-RU", "en" };
	static const char *const en_loc[] = { "en" };
	static const char *const de_loc[] = { "de" };
	static const char *const none[] = { NULL };
	char out[128];

	hc_i18n_init(&ru, ru_loc, 2);
	hc_i18n_init(&en, en_loc, 1);
	hc_i18n_init(&fallback, de_loc, 1);
	hc_i18n_init(&empty, none, 1);

	expect(strcmp(hc_i18n_lang(&ru), "ru") == 0, "lang ru", hc_i18n_lang(&ru));
	expect(strcmp(hc_i18n_lang(&en), "en") == 0, "lang en", hc_i18n_lang(&en));
	expect(strcmp(hc_i18n_lang(&fallback), "en") == 0, "fallback lang", "expected en");
	expect(strcmp(hc_i18n_tr(&ru, "tab.stock"), "Склад") == 0, "ru tr",
		hc_i18n_tr(&ru, "tab.stock"));
	expect(strcmp(hc_i18n_tr(&en, "tab.stock"), "Stock") == 0, "en tr",
		hc_i18n_tr(&en, "tab.stock"));
	expect(strcmp(hc_i18n_tr(&fallback, "tab.stock"), "Stock") == 0, "fallback tr",
		hc_i18n_tr(&fallback, "tab.stock"));
	expect(strcmp(hc_i18n_tr(&ru, "no.such.key"), "no.such.key") == 0,
		"missing key", hc_i18n_tr(&ru, "no.such.key"));
	expect(strcmp(hc_i18n_tr(&empty, "tab.entry"), "Entry") == 0, "empty locale", "");

	const hc_i18n_arg args[] = {
		{ "n", "42" },
		{ "why", "boom" }
	};
	expect(hc_i18n_format_key(&ru, out, sizeof(out), "stock.more", args, 1)
		&& strcmp(out, "… ещё 42") == 0, "placeholder ru", out);
	expect(hc_i18n_format_key(&en, out, sizeof(out), "stock.more", args, 1)
		&& strcmp(out, "… 42 more") == 0, "placeholder en", out);
	expect(hc_i18n_format_key(&ru, out, sizeof(out), "form.not_recorded", args, 2)
		&& strcmp(out, "Не записано: boom") == 0, "two placeholders", out);

	/* Russian plural categories come from ICU4C: one, few, many, other */
	expect(strcmp(hc_i18n_trn(&ru, "sync.address_count", 1), "Адрес ({n})") == 0,
		"plural ru 1", hc_i18n_trn(&ru, "sync.address_count", 1));
	expect(strcmp(hc_i18n_trn(&ru, "sync.address_count", 2), "Адреса ({n})") == 0,
		"plural ru 2", hc_i18n_trn(&ru, "sync.address_count", 2));
	expect(strcmp(hc_i18n_trn(&ru, "sync.address_count", 5), "Адресов ({n})") == 0,
		"plural ru 5", hc_i18n_trn(&ru, "sync.address_count", 5));
	expect(strcmp(hc_i18n_trn(&en, "sync.address_count", 1), "Address ({n})") == 0,
		"plural en 1", hc_i18n_trn(&en, "sync.address_count", 1));
	expect(strcmp(hc_i18n_trn(&en, "sync.address_count", 2), "Addresses ({n})") == 0,
		"plural en 2", hc_i18n_trn(&en, "sync.address_count", 2));

	/* formats: decimal comma in Russian, dot in English */
	expect(hc_i18n_format_number(&ru, out, sizeof(out), 12345)
		&& strstr(out, "12") != NULL, "number ru", out);
	expect(hc_i18n_format_money(&ru, out, sizeof(out), 1250, "EUR", 2)
		&& strstr(out, "12,50") != NULL, "money ru", out);
	expect(hc_i18n_format_money(&en, out, sizeof(out), 1250, "EUR", 2)
		&& strstr(out, "12.50") != NULL, "money en", out);
	expect(hc_i18n_format_date(&ru, out, sizeof(out), "2026-12-19")
		&& strlen(out) > 0 && strchr(out, ':') == NULL, "date ru", out);
	expect(hc_i18n_format_date(&en, out, sizeof(out), "2026-12-19")
		&& strlen(out) > 0, "date en", out);
	expect(!hc_i18n_format_date(&en, out, sizeof(out), "not-a-date"),
		"bad date", "expected false");

	/* full Unicode case folding (09 §5): Cyrillic Ё, Latin accents */
	expect(hc_i18n_fold(&en, "Ёлка", out, sizeof(out))
		&& strcmp(out, "ёлка") == 0, "fold yo", out);
	expect(hc_i18n_fold(&en, "Crème", out, sizeof(out))
		&& strcmp(out, "crème") == 0, "fold accent", out);
	expect(hc_i18n_compare(&ru, "ёлка", "елка") != 0, "collate differs", "");

	expect(hc_catalog_langs_n == 2u, "two catalogs", "expected en and ru");
	expect(hc_catalog_keys_n > 50u, "catalog keys", "too few keys");

	(void)hc_catalog_entries_n;
	return failures == 0 ? 0 : 1;
}
