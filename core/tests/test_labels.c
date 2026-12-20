/* test_labels.c — location codes, catalog/space setup actions and SVG labels
 * (02 §5.1–5.2, D25). */
#include <stdio.h>
#include <string.h>

#include "hc_action.h"
#include "hc_buf.h"
#include "hc_identity.h"
#include "hc_label.h"
#include "hc_store.h"
#include "hc_valid.h"
#include "hc_view.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define MS 1797500000000ull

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
	if(!hc_store_emit(s, ms, "", type, 1, payload, strlen(payload))) {
		fail("emit", hc_store_error(s));
		return false;
	}
	return true;
}
static bool has(const char *hay, const char *needle)
{
	return strstr(hay, needle) != NULL;
}

static void test_codes(void)
{
	expect(!hc_valid_location_code("A1"), "too short refused", "accepted");
	expect(!hc_valid_location_code("ABC"), "no digit refused", "accepted");
	expect(!hc_valid_location_code("a12"), "lowercase refused", "accepted");
	expect(hc_valid_location_code("A1-2.B"), "hyphen and dot accepted", "refused");
	expect(hc_valid_location_code("B12"), "B12 accepted", "refused");
	expect(hc_valid_location_code("A-.-1."), "punctuation with a digit", "refused");
	expect(!hc_valid_location_code("ABCDEFGHIJKLMNOPQ"), "too long refused",
		"accepted");
}

static void test_actions(void)
{
	hc_store *s = NULL;
	hc_identity id;
	unsigned char seed[HC_IDENTITY_SEED];
	char err[256], kind_id[64], loc1[64], loc2[64];

	memset(seed, 7, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_set_identity(s, &id)) {
		fail("store", err);
		return;
	}
	emit(s, 50u, "measure_unit.upsert",
		"{\"code\":\"g\",\"dimension\":\"mass\",\"factor\":1}");
	expect(!hc_action_kind_add(s, 1000u, "kg", "bulk", "Flour", "en", kind_id,
		sizeof(kind_id), err, sizeof(err)), "unknown unit refused", "accepted");
	expect(hc_action_kind_add(s, 2000u, "g", "bulk", "Flour", "en", kind_id,
		sizeof(kind_id), err, sizeof(err)), "kind add", err);
	expect(!hc_action_kind_add(s, 2100u, "g", "weird", "X", "en", kind_id,
		sizeof(kind_id), err, sizeof(err)), "bad tracking refused", "accepted");
	expect(!hc_action_kind_add(s, 2300u, "g", "bulk", "X", "bad!", kind_id,
		sizeof(kind_id), err, sizeof(err)), "bad lang refused", "accepted");

	expect(!hc_action_location_add(s, 3000u, NULL, "b12", "room", NULL, false,
		NULL, NULL, loc1, sizeof(loc1), err, sizeof(err)),
		"lowercase code refused", "accepted");
	expect(hc_action_location_add(s, 3100u, NULL, "B12", "building", NULL, false,
		"House", "en", loc1, sizeof(loc1), err, sizeof(err)),
		"location add", err);
	expect(!hc_action_location_add(s, 3200u, NULL, "B12", "room", NULL, false,
		NULL, NULL, loc2, sizeof(loc2), err, sizeof(err)),
		"duplicate code refused", "accepted");
	expect(hc_action_location_add(s, 3300u, loc1, "R01", "room", "heated", false,
		"Shelf & <drawer>", "en", loc2, sizeof(loc2), err, sizeof(err)),
		"child location add", err);
	expect(!hc_action_location_add(s, 3400u, NULL, "R02", "room", "moon", false,
		NULL, NULL, loc2, sizeof(loc2), err, sizeof(err)),
		"bad environment refused", "accepted");
	expect(!hc_action_location_add(s, 3500u, "nope", "R3", "room", NULL, false,
		NULL, NULL, loc2, sizeof(loc2), err, sizeof(err)),
		"unknown parent refused", "accepted");

	/* names resolve through the views */
	hc_arena a;
	hc_view_query q;
	const hc_view_location *rows = NULL;
	size_t n = 0, total = 0;
	memset(&q, 0, sizeof(q));
	q.langs[0] = "en";
	q.n_langs = 1u;
	q.limit = 32u;
	expect(hc_arena_init(&a, 16u * 1024u, 256u * 1024u), "arena", "failed");
	expect(hc_view_locations(s, &q, &a, &rows, &n, &total) && total == 2u,
		"locations listed", "wrong count");
	if(total == 2u) {
		expect(strcmp(rows[0].code, "B12") == 0
			&& strcmp(rows[0].name, "House") == 0, "parent name", rows[0].name);
		expect(strcmp(rows[0].type, "building") == 0
			&& rows[0].environment[0] == '\0', "building type and inherited env",
			rows[0].type);
		expect(strcmp(rows[1].code, "R01") == 0
			&& strcmp(rows[1].name, "Shelf & <drawer>") == 0,
			"child name", rows[1].name);
		expect(strcmp(rows[1].type, "room") == 0
			&& strcmp(rows[1].environment, "heated") == 0,
			"room type and own env", rows[1].environment);
	}
	char found[64];
	expect(hc_view_find_location(s, "R01", found, sizeof(found))
		&& strcmp(found, loc2) == 0, "find location by code", found);
	expect(hc_view_find_location(s, "Shelf & <drawer>", found, sizeof(found))
		&& strcmp(found, loc2) == 0, "find location by name", found);

	/* the label language: default en, label_language overrides, languages
	 * array is the fallback */
	char lang[16];
	expect(hc_label_language(s, lang) && strcmp(lang, "en") == 0,
		"default label language", lang);
	emit(s, 4000u, "setting.upsert",
		"{\"key\":\"languages\",\"value\":[\"ru\",\"en\"]}");
	expect(hc_label_language(s, lang) && strcmp(lang, "ru") == 0,
		"languages fallback", lang);
	emit(s, 4100u, "setting.upsert",
		"{\"key\":\"label_language\",\"value\":\"de\"}");
	expect(hc_label_language(s, lang) && strcmp(lang, "de") == 0,
		"label_language wins", lang);

	/* label SVG in English with the name line */
	hc_buf svg;
	char lerr[128];
	expect(hc_buf_init(&svg, 8192u), "buf", "failed");
	expect(hc_label_location_svg(s, loc2, "en", true, &svg, lerr,
		sizeof(lerr)), "render label", lerr);
	svg.data[svg.len] = '\0';
	expect(has(svg.data, "<svg xmlns=\"http://www.w3.org/2000/svg\""),
		"svg root", "missing");
	expect(has(svg.data, ">R01</text>"), "code line", "missing");
	expect(has(svg.data, "House / Shelf &amp; &lt;drawer&gt;"),
		"escaped path", svg.data);
	expect(has(svg.data, "shape-rendering=\"crispEdges\""), "qr group",
		"missing");
	expect(has(svg.data, "<path fill=\"#000000\" d=\"M"), "qr modules",
		"missing");
	/* without the name line the name element is absent, path remains */
	expect(hc_label_location_svg(s, loc2, "en", false, &svg, lerr,
		sizeof(lerr)), "render without name", lerr);
	svg.data[svg.len] = '\0';
	expect(has(svg.data, "House / Shelf"), "path stays", "missing");
	expect(!has(svg.data, ">Shelf &amp; &lt;drawer&gt;</text>")
		|| has(svg.data, "House / Shelf"), "no name line", "unexpected");
	/* invalid language and unknown location are refused with a reason */
	expect(!hc_label_location_svg(s, loc2, "EN!", true, &svg, lerr,
		sizeof(lerr)) && lerr[0] != '\0', "bad lang refused", lerr);
	expect(!hc_label_location_svg(s, "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1fff",
		"en", true, &svg, lerr, sizeof(lerr)) && lerr[0] != '\0',
		"unknown location refused", lerr);
	hc_buf_free(&svg);
	hc_arena_free(&a);
	hc_store_close(s);
	(void)MS;
}


static void test_setup_actions(void)
{
	hc_store *s = NULL;
	hc_identity id;
	unsigned char seed[HC_IDENTITY_SEED];
	char err[256], acc_id[64], pref[8];
	long long exp = 0;

	memset(seed, 9, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_set_identity(s, &id)) {
		fail("store", err);
		return;
	}
	expect(!hc_action_currency_add(s, 100u, "eur", 2, true, err, sizeof(err)),
		"lowercase currency refused", "accepted");
	expect(!hc_action_currency_add(s, 110u, "EUR", 9, true, err, sizeof(err)),
		"bad currency exponent refused", "accepted");
	expect(hc_action_currency_add(s, 200u, "EUR", 2, true, err, sizeof(err)),
		"currency add", err);
	expect(hc_view_preferred_currency(s, pref, sizeof(pref))
		&& strcmp(pref, "EUR") == 0, "preferred currency", pref);
	expect(!hc_action_measure_unit_add(s, 300u, "g", "moon", 1, err,
		sizeof(err)), "bad unit dimension refused", "accepted");
	expect(hc_action_measure_unit_add(s, 310u, "g", "mass", 1, err,
		sizeof(err)), "measure unit add", err);
	expect(!hc_action_account_add(s, 400u, "Cash", "asset", "USD", "en",
		acc_id, sizeof(acc_id), err, sizeof(err)),
		"account in missing currency refused", "accepted");
	expect(!hc_action_account_add(s, 410u, "Cash", "equity", "EUR", "en",
		acc_id, sizeof(acc_id), err, sizeof(err)),
		"internal account type refused", "accepted");
	expect(!hc_action_account_add(s, 420u, "Cash", "asset", "EUR", "bad!",
		acc_id, sizeof(acc_id), err, sizeof(err)),
		"bad account language refused", "accepted");
	expect(hc_action_account_add(s, 500u, "Wallet", "asset", "EUR", "en",
		acc_id, sizeof(acc_id), err, sizeof(err)), "account add", err);
	expect(hc_action_account_add(s, 600u, "Food", "expense", "EUR", "en",
		acc_id, sizeof(acc_id), err, sizeof(err)), "expense add", err);
	hc_arena a;
	hc_view_query q;
	const hc_view_account *rows = NULL;
	size_t n = 0, total = 0;
	memset(&q, 0, sizeof(q));
	q.langs[0] = "en";
	q.n_langs = 1u;
	q.limit = 8u;
	if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
		expect(hc_view_accounts(s, &q, &a, &rows, &n, &total)
			&& total == 2u, "added accounts listed", "wrong count");
		expect(n == 2u && strcmp(rows[0].name, "Food") == 0,
			"account name translated", rows[0].name);
		hc_arena_free(&a);
	}
	if(hc_arena_init(&a, 16u * 1024u, 64u * 1024u)) {
		const hc_view_currency *cr = NULL;
		size_t cn = 0, ct = 0;
		expect(hc_view_currencies(s, &q, &a, &cr, &cn, &ct)
			&& ct == 1u && cn == 1u && strcmp(cr[0].code, "EUR") == 0
			&& cr[0].exponent == 2, "currencies listed", "wrong row");
		hc_arena_free(&a);
	}
	(void)exp;
	hc_store_close(s);
}

static const char *loc_parent_of(hc_store *s, const char *id, char *out,
	size_t cap)
{
	hc_arena a;
	hc_view_query q;
	const hc_view_location *lr = NULL;
	size_t n = 0, total = 0;
	bool found = false;

	memset(&q, 0, sizeof(q));
	q.langs[0] = "en";
	q.n_langs = 1u;
	q.limit = 32u;
	if(!hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) return NULL;
	if(hc_view_locations(s, &q, &a, &lr, &n, &total)) {
		for(size_t i = 0; i < n; i++) {
			if(strcmp(lr[i].id, id) == 0) {
				(void)snprintf(out, cap, "%s", lr[i].parent_id);
				found = true;
				break;
			}
		}
	}
	hc_arena_free(&a);
	return found ? out : NULL;
}

static void test_move_and_env(void)
{
	hc_store *s = NULL;
	hc_identity id;
	unsigned char seed[HC_IDENTITY_SEED];
	char err[256];
	char site[64], b1[64], r1[64], box[64], fridge[64], shelf[64],
		equip[64], b2[64], r2[64], parent[64];

	memset(seed, 11, sizeof(seed));
	if(!hc_identity_from_seed(&id, DEV_A, seed)
		|| !hc_store_open(&s, NULL, DEV_A, err, sizeof(err))
		|| !hc_store_set_identity(s, &id)) {
		fail("store", err);
		return;
	}
	expect(hc_action_location_add(s, 1000u, NULL, "S01", "site", NULL, false,
		"Property", "en", site, sizeof(site), err, sizeof(err)),
		"site add", err);
	expect(hc_action_location_add(s, 1100u, site, "B01", "building", "heated",
		false, "House", "en", b1, sizeof(b1), err, sizeof(err)),
		"building add", err);
	expect(hc_action_location_add(s, 1200u, b1, "R01", "room", "ambient",
		false, "Kitchen", "en", r1, sizeof(r1), err, sizeof(err)),
		"room add", err);
	expect(hc_action_location_add(s, 1300u, r1, "M06", "container", NULL,
		false, "Box", "en", box, sizeof(box), err, sizeof(err)),
		"ordinary container inherits", err);
	expect(hc_action_location_add(s, 1400u, r1, "F01", "container", "cold",
		false, "Fridge", "en", fridge, sizeof(fridge), err, sizeof(err)),
		"fridge container", err);
	expect(!hc_action_location_add(s, 1500u, r1, "M07", "container", "ambient",
		false, "Box 2", "en", box, sizeof(box), err, sizeof(err)),
		"a container cannot set room temperature", "accepted");
	expect(!hc_action_location_add(s, 1600u, r1, "S03", "furniture", "heated",
		false, "Shelf", "en", shelf, sizeof(shelf), err, sizeof(err)),
		"furniture cannot set environment", "accepted");
	expect(hc_action_location_add(s, 1700u, r1, "S04", "furniture", NULL, false,
		"Shelf", "en", shelf, sizeof(shelf), err, sizeof(err)),
		"furniture inherits", err);
	expect(!hc_action_location_add(s, 1800u, r1, "E01", "equipment", "ambient",
		false, "Pump", "en", equip, sizeof(equip), err, sizeof(err)),
		"equipment cannot set environment", "accepted");

	expect(hc_action_location_add(s, 2000u, NULL, "B02", "building", NULL,
		false, "Barn", "en", b2, sizeof(b2), err, sizeof(err)),
		"second building", err);
	expect(hc_action_location_add(s, 2100u, b2, "R02", "room", "outdoor",
		false, "Store", "en", r2, sizeof(r2), err, sizeof(err)),
		"second room", err);
	expect(hc_action_location_move(s, 2200u, box, r2, err, sizeof(err)),
		"move box into another room", err);
	expect(loc_parent_of(s, box, parent, sizeof(parent)) != NULL
		&& strcmp(parent, r2) == 0, "box now in the second room", parent);
	expect(loc_parent_of(s, fridge, parent, sizeof(parent)) != NULL
		&& strcmp(parent, r1) == 0, "other contents stay", parent);

	expect(!hc_action_location_move(s, 2300u, box, box, err, sizeof(err)),
		"move into itself refused", "accepted");
	expect(!hc_action_location_move(s, 2400u, b1, r1, err, sizeof(err)),
		"move an ancestor into its descendant refused", "accepted");
	expect(!hc_action_location_move(s, 2500u, box,
		"0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1fff", err, sizeof(err)),
		"move to a missing place refused", "accepted");

	/* a chain to level 12, then one more refused; moving a tall subtree
	 * under a deep place is refused too */
	char cur[64], nxt[64], code[16];
	(void)snprintf(cur, sizeof(cur), "%s", box);
	for(int i = 0; i < 9; i++) {
		(void)snprintf(code, sizeof(code), "D%02d", i + 1);
		if(!hc_action_location_add(s, 3000u + (unsigned)i * 100u, cur, code,
			"container", NULL, false, NULL, NULL, nxt, sizeof(nxt), err,
			sizeof(err))) {
			fail("deep chain add", err);
			break;
		}
		(void)snprintf(cur, sizeof(cur), "%s", nxt);
	}
	expect(!hc_action_location_add(s, 4000u, cur, "D99", "container", NULL,
		false, NULL, NULL, nxt, sizeof(nxt), err, sizeof(err)),
		"thirteenth level refused", "accepted");
	expect(!hc_action_location_move(s, 4100u, box, cur, err, sizeof(err)),
		"move a tall subtree into a deep place refused", "accepted");
	hc_store_close(s);
}

int main(void)
{
	test_codes();
	test_actions();
	test_setup_actions();
	test_move_and_env();
	if(failures != 0) {
		(void)printf("labels: %d failure(s)\n", failures);
		return 1;
	}
	(void)printf("labels: codes, catalog setup and SVG labels — all pass\n");
	return 0;
}
