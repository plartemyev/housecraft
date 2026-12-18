/* test_store.c — the store and the fold (spike 3, 12 §13.3).
 *
 * The schema in the bundled engine; own events; the record tables as the
 * generated projections make them (last writer wins per field, explicit
 * unsets, tombstones and revivals); stock as 02 §6.2 says, with the worked
 * merge case of 06 §5.4 and the late arrivals of 02 §11; the vector clock
 * with gaps; pages that keep groups whole within the byte budget and cut
 * them at the hard event capacity; a message applied twice; a rebuild that
 * equals the incremental fold. And the property 06 §5.1
 * asks for: one scenario held by three stores, delivered in order, one by
 * one backwards, and shuffled, partitioned and duplicated — every state
 * table must read the same on all three.
 *
 * With a path as its argument the test opens that file three times
 * instead: a file keeps its log.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_buf.h"
#include "hc_db.h"
#include "hc_fold.h"
#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_identity.h"
#include "hc_sql.h"
#include "hc_store.h"
#include "hc_sync.h"
#include "hc_vc.h"

#include "state_text.h"

#define DEV_A "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define DEV_B "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cb0"
#define DEV_C "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1cc0"
#define U(a, b) "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c" #a #b
#define G0 U(0, 1)
#define K0 U(1, 0)
#define K1 U(1, 1)
#define K2 U(1, 2)
#define K3 U(1, 3)
#define K4 U(1, 4)
#define K5 U(1, 5)
#define L0 U(2, 0)
#define L1 U(2, 1)
#define L2 U(2, 2)
#define L3 U(2, 3)
#define P0 U(3, 0)
#define P1 U(3, 1)
#define W0 U(4, 0)
#define AC0 U(5, 0)
#define AC1 U(5, 1)
#define AC2 U(5, 2)
#define AC3 U(5, 3)
#define SUP U(6, 0)
#define FX0 U(6, 1)
#define WISH U(6, 2)
#define NOTE U(6, 3)
#define PROP U(6, 4)
#define RULE U(6, 5)
#define XFERS U(6, 6)
#define ASSUME U(6, 7)
#define SCEN U(6, 8)
#define EXT U(6, 9)
#define O0 U(7, 0)
#define O1 U(7, 1)
#define Q0 U(7, 2)
#define Q1 U(7, 3)
#define Q2 U(7, 4)
#define Q3 U(7, 5)
#define Q5 U(7, 6)
#define T0 U(8, 0)
#define T1 U(8, 1)
#define ITEM U(8, 2)
#define D0 U(8, 3)
#define DL0 U(8, 4)
#define DL1 U(8, 5)
#define DL2 U(8, 6)
#define DL3 U(8, 7)
#define X0 U(9, 0)
#define X1 U(9, 1)
#define SP0 U(9, 2)
#define SP1 U(9, 3)
#define SP2 U(9, 4)
#define SP3 U(9, 5)
#define ALIAS U(9, 6)
#define NOTE2 U(9, 7)
#define TXA U(9, 8)
#define TXB U(9, 9)
#define T2 U(2, 4)
#define MS 1797500000000ull /* a wall clock, in milliseconds */

static int failures;
static hc_identity ID_A, ID_B, ID_C;

static void fail(const char *what, const char *why);
static void expect(bool ok, const char *what, const char *why);

static hc_identity *identity_for(const char *dev)
{
	if(strcmp(dev, DEV_A) == 0) return &ID_A;
	if(strcmp(dev, DEV_B) == 0) return &ID_B;
	if(strcmp(dev, DEV_C) == 0) return &ID_C;
	return NULL;
}

static void init_identities(void)
{
	static const char *const devs[3] = { DEV_A, DEV_B, DEV_C };
	hc_identity *ids[3] = { &ID_A, &ID_B, &ID_C };
	for(size_t i = 0; i < 3u; i++) {
		unsigned char seed[HC_IDENTITY_SEED];
		memset(seed, (int)(11u + i), sizeof(seed));
		expect(hc_identity_from_seed(ids[i], devs[i], seed), "hc_identity_from_seed",
			"failed");
	}
}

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

/* The stamp the clock gives at ms, the n-th of that millisecond. */
static const char *stamp(char out[HC_HLC_TEXT], unsigned long long ms, unsigned n)
{
	(void)snprintf(out, HC_HLC_TEXT, "%012llx%04x", ms, n);
	return out;
}

/* The text of a query, as hc_store_dump writes it; false when it fails. */
static bool query(hc_store *s, const char *sql, char *out, size_t cap)
{
	hc_buf b;
	bool ok;

	out[0] = '\0';
	if(!hc_buf_init(&b, 1024u)) {
		return false;
	}
	ok = hc_store_dump(s, sql, &b);
	if(ok && b.len + 1u > cap) {
		ok = false;
	}
	if(ok) {
		memcpy(out, b.data, b.len);
		out[b.len] = '\0';
	}
	hc_buf_free(&b);
	return ok;
}

/* expect_row with a note on what the row shows. */
static bool expect_why(hc_store *s, const char *sql, const char *want, const char *what,
	const char *why);

static bool expect_row(hc_store *s, const char *sql, const char *want, const char *what)
{
	char got[4096];

	if(!query(s, sql, got, sizeof(got))) {
		fail(what, hc_store_error(s));
		return false;
	}
	if(strcmp(got, want) != 0) {
		char why[4200];
		(void)snprintf(why, sizeof(why), "got \"%s\", want \"%s\"", got, want);
		fail(what, why);
		return false;
	}
	return true;
}

static bool expect_why(hc_store *s, const char *sql, const char *want, const char *what,
	const char *why)
{
	char both[256];

	(void)snprintf(both, sizeof(both), "%s: %s", what, why);
	return expect_row(s, sql, want, both);
}

/* Open, and say why not. The test stores know all three device keys, as a
 * paired phone knows the household's directory. */
static bool open_store(hc_store **s, const char *path, const char *dev)
{
	char err[256];

	if(!hc_store_open(s, path, dev, err, sizeof(err))) {
		char why[400];
		(void)snprintf(why, sizeof(why), "refused: %s", err);
		fail("hc_store_open", why);
		if(s != NULL && *s != NULL) {
			hc_store_close(*s);
			*s = NULL;
		}
		return false;
	}
	const hc_identity *own = identity_for(dev);
	if(own != NULL && !hc_store_set_identity(*s, own)) {
		fail("hc_store_set_identity", hc_store_error(*s));
	}
	hc_identity *all[3] = { &ID_A, &ID_B, &ID_C };
	for(size_t i = 0; i < 3u; i++) {
		char text[HC_IDENTITY_PK_TEXT];
		hc_identity_public_text(all[i], text);
		if(!hc_store_trust_device(*s, all[i]->dev, text)) {
			fail("hc_store_trust_device", hc_store_error(*s));
		}
	}
	return true;
}

/* One signed envelope, in out; false when it does not fit. */
static bool signed_event(char *out, size_t cap, const hc_identity *id,
	uint64_t seq, const char *hlc, const char *grp, const char *type, int version,
	const char *payload)
{
	hc_event_head head;
	hc_buf env;
	bool ok;

	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", id->dev);
	head.seq = seq;
	(void)snprintf(head.hlc, sizeof(head.hlc), "%s", hlc);
	if(grp != NULL) (void)snprintf(head.grp, sizeof(head.grp), "%s", grp);
	(void)snprintf(head.type, sizeof(head.type), "%s", type);
	head.version = version;
	head.payload = payload;
	head.payload_len = strlen(payload);
	(void)hc_buf_init(&env, 512u);
	ok = hc_event_sign(&head, id) && hc_event_build(&env, &head)
		&& env.len + 1u <= cap;
	if(ok) {
		memcpy(out, env.data, env.len);
		out[env.len] = '\0';
	}
	hc_buf_free(&env);
	return ok;
}

/* An event of this device, version 1: the payload measured, not counted. */
static bool emit(hc_store *s, unsigned long long ms, const char *grp, const char *type,
	const char *payload)
{
	bool ok = hc_store_emit(s, ms, grp, type, 1, payload, strlen(payload));
	if(!ok) {
		char why[400];
		(void)snprintf(why, sizeof(why), "%s was not written: %s", type, hc_store_error(s));
		fail("hc_store_emit", why);
	}
	return ok;
}

/* ─────────────────────────── a scenario ─────────────────────────── */

typedef struct {
	hc_sync_event *ev;
	size_t n, cap;
	uint64_t seq[3];
	unsigned long long clock;
	char last[HC_HLC_TEXT]; /* the stamp of the event just written */
	char k4_deleted[HC_HLC_TEXT];
	char decided[HC_HLC_TEXT];
} scn_t;

static const char *const DEVS[3] = { DEV_A, DEV_B, DEV_C };

/* One event: its device's next sequence, the clock's next stamp. */
static bool scn_put(scn_t *sc, int dev, const char *grp, const char *type,
	const char *payload)
{
	if(sc->n == sc->cap) {
		size_t cap = (sc->cap == 0) ? 256u : sc->cap * 2u;
		hc_sync_event *grown = realloc(sc->ev, cap * sizeof(*grown));
		if(grown == NULL) {
			return false;
		}
		sc->ev = grown;
		sc->cap = cap;
	}
	hc_event_head head;
	hc_buf env;
	bool ok;

	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", DEVS[dev]);
	head.seq = ++sc->seq[dev];
	sc->clock += 3ull + (sc->n % 5u);
	(void)snprintf(sc->last, sizeof(sc->last), "%016llx", sc->clock);
	(void)snprintf(head.hlc, sizeof(head.hlc), "%s", sc->last);
	if(grp != NULL) {
		(void)snprintf(head.grp, sizeof(head.grp), "%s", grp);
	}
	(void)snprintf(head.type, sizeof(head.type), "%s", type);
	head.version = 1;
	head.payload = payload;
	head.payload_len = strlen(payload);
	const hc_identity *id = identity_for(DEVS[dev]);
	ok = id != NULL && hc_event_sign(&head, id)
		&& hc_buf_init(&env, 1024u) && hc_event_build(&env, &head);
	if(ok) {
		char *copy = malloc(env.len + 1u); /* a byte buffer, not a string */
		ok = (copy != NULL);
		if(ok) {
			memcpy(copy, env.data, env.len);
			copy[env.len] = '\0';
			sc->ev[sc->n].json = copy;
			sc->ev[sc->n].len = env.len;
			sc->n++;
		}
	}
	hc_buf_free(&env);
	return ok;
}

#define EV(sc, dev, grp, type, ...) \
	do { \
		char p_[2048]; \
		(void)snprintf(p_, sizeof(p_), __VA_ARGS__); \
		ok = ok && scn_put((sc), (dev), (grp), (type), p_); \
	} while(0)

/* One household and about a hundred days of it: the set-up, a shopping run
 * with its payment and its delivery, consumption on two phones at once and
 * a count, a second order cancelled and then updated, one kind edited on
 * three phones, deletes and a revival. */
static bool scenario(scn_t *sc)
{
	bool ok = true;
	char key_a[HC_IDENTITY_PK_TEXT], key_b[HC_IDENTITY_PK_TEXT], key_c[HC_IDENTITY_PK_TEXT];

	memset(sc, 0, sizeof(*sc));
	sc->clock = 0x0194d5a2e1b80000ull;
	hc_identity_public_text(&ID_A, key_a);
	hc_identity_public_text(&ID_B, key_b);
	hc_identity_public_text(&ID_C, key_c);
	EV(sc, 0, NULL, "measure_unit.upsert", "{\"code\":\"g\",\"dimension\":\"mass\",\"factor\":1}");
	EV(sc, 0, NULL, "measure_unit.upsert", "{\"code\":\"pc\",\"dimension\":\"piece\",\"factor\":1}");
	EV(sc, 0, NULL, "currency.upsert", "{\"code\":\"RUB\",\"exponent\":2}");
	EV(sc, 0, NULL, "currency.upsert", "{\"code\":\"USD\",\"exponent\":2}");
	EV(sc, 0, NULL, "setting.upsert", "{\"key\":\"default_currency\",\"value\":\"RUB\"}");
	EV(sc, 0, NULL, "setting.upsert", "{\"key\":\"languages\",\"value\":[\"ru\",\"en\"]}");
	EV(sc, 0, NULL, "setting.upsert", "{\"key\":\"name\",\"value\":\"Home\"}");
	EV(sc, 0, NULL, "category.upsert",
		"{\"id\":\"" G0 "\",\"parent_id\":null,\"spec_schema\":null,\"position\":0}");
	EV(sc, 0, NULL, "location.upsert",
		"{\"id\":\"" L0 "\",\"code\":\"B1\",\"type\":\"building\",\"parent_id\":null,"
		"\"environment\":\"heated\",\"is_inbox\":false,\"position\":0}");
	EV(sc, 0, NULL, "location.upsert",
		"{\"id\":\"" L1 "\",\"code\":\"B1-IN\",\"type\":\"room\",\"parent_id\":\"" L0 "\","
		"\"environment\":null,\"is_inbox\":true,\"position\":1}");
	EV(sc, 0, NULL, "location.upsert",
		"{\"id\":\"" L2 "\",\"code\":\"B1-SH\",\"type\":\"furniture\",\"parent_id\":\"" L1 "\","
		"\"environment\":null,\"is_inbox\":false,\"position\":2}");
	EV(sc, 0, NULL, "location.upsert",
		"{\"id\":\"" L3 "\",\"code\":\"W1\",\"type\":\"building\",\"parent_id\":null,"
		"\"environment\":\"outdoor\",\"is_inbox\":false,\"position\":1}");
	EV(sc, 1, NULL, "location.move", "{\"location\":\"" L2 "\",\"to\":\"" L0 "\"}");
	EV(sc, 0, NULL, "kind.upsert",
		"{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\",\"category_id\":\"" G0 "\","
		"\"specs\":null,\"pack_size\":null,\"pack_unit\":null,\"shelf_life_unopened_days\":null,"
		"\"shelf_life_opened_days\":null,\"storage_class\":null,\"reorder\":null}");
	EV(sc, 0, NULL, "kind.upsert",
		"{\"id\":\"" K1 "\",\"base_unit\":\"g\",\"tracking\":\"lot\",\"category_id\":\"" G0 "\","
		"\"shelf_life_unopened_days\":365,\"shelf_life_opened_days\":30}");
	EV(sc, 0, NULL, "kind.upsert",
		"{\"id\":\"" K2 "\",\"base_unit\":\"pc\",\"tracking\":\"unit\",\"category_id\":null}");
	EV(sc, 0, NULL, "kind.upsert", "{\"id\":\"" K3 "\",\"base_unit\":\"pc\",\"tracking\":\"bulk\"}");
	EV(sc, 0, NULL, "kind.upsert", "{\"id\":\"" K4 "\",\"base_unit\":\"ml\",\"tracking\":\"lot\"}");
	EV(sc, 0, NULL, "kind.upsert", "{\"id\":\"" K5 "\",\"base_unit\":\"pc\",\"tracking\":\"unit\"}");
	EV(sc, 1, NULL, "translation.upsert",
		"{\"entity\":\"kind\",\"entity_id\":\"" K0 "\",\"field\":\"name\",\"lang\":\"en\",\"text\":\"Flour\"}");
	EV(sc, 2, NULL, "translation.upsert",
		"{\"entity\":\"kind\",\"entity_id\":\"" K0 "\",\"field\":\"name\",\"lang\":\"ru\",\"text\":\"Мука\"}");
	EV(sc, 0, NULL, "kind_tag.upsert",
		"{\"kind_id\":\"" K1 "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}");
	EV(sc, 0, NULL, "kind_part.upsert",
		"{\"kind_id\":\"" K2 "\",\"part_kind_id\":\"" K3 "\",\"role\":\"consumes\"}");
	EV(sc, 0, NULL, "person.upsert",
		"{\"id\":\"" P0 "\",\"born_on\":\"1980-01-01\",\"sex\":\"f\",\"height_cm\":170,"
		"\"weight_g\":60000,\"activity_level\":2,\"diet_tags\":[\"vegetarian\"],"
		"\"allergens\":[\"pollen\"],\"intolerances\":[],\"dislikes\":[]}");
	EV(sc, 0, NULL, "person.upsert", "{\"id\":\"" P1 "\",\"born_on\":null}");
	EV(sc, 0, NULL, "person.delete", "{\"id\":\"" P1 "\"}");
	EV(sc, 0, NULL, "app_user.upsert",
		"{\"id\":\"" W0 "\",\"role\":\"admin\",\"person_id\":\"" P0 "\",\"locales\":[\"ru\",\"en\"]}");
	EV(sc, 0, NULL, "device.upsert",
		"{\"id\":\"" DEV_A "\",\"kind\":\"client\",\"public_key\":\"%s\",\"user_id\":\"" W0 "\"}", key_a);
	EV(sc, 1, NULL, "device.upsert",
		"{\"id\":\"" DEV_B "\",\"kind\":\"client\",\"public_key\":\"%s\"}", key_b);
	EV(sc, 2, NULL, "device.upsert",
		"{\"id\":\"" DEV_C "\",\"kind\":\"client\",\"public_key\":\"%s\"}", key_c);
	EV(sc, 1, NULL, "device.upsert",
		"{\"id\":\"" DEV_A "\",\"kind\":\"client\",\"public_key\":\"%s\","
		"\"user_id\":\"" W0 "\",\"name\":\"Kitchen phone\"}", key_a);
	EV(sc, 0, NULL, "device.delete", "{\"id\":\"" DEV_C "\"}");
	EV(sc, 0, NULL, "account.upsert",
		"{\"id\":\"" AC0 "\",\"type\":\"asset\",\"currency\":\"RUB\",\"parent_id\":null,\"closed_on\":null}");
	EV(sc, 0, NULL, "account.upsert", "{\"id\":\"" AC1 "\",\"type\":\"expense\",\"currency\":\"RUB\"}");
	EV(sc, 0, NULL, "account.upsert", "{\"id\":\"" AC2 "\",\"type\":\"asset\",\"currency\":\"RUB\"}");
	EV(sc, 0, NULL, "account.upsert", "{\"id\":\"" AC3 "\",\"type\":\"asset\",\"currency\":\"USD\"}");
	EV(sc, 0, NULL, "account.upsert",
		"{\"id\":\"" AC3 "\",\"type\":\"asset\",\"currency\":\"USD\",\"closed_on\":\"2026-12-31\"}");
	EV(sc, 0, NULL, "supplier.upsert", "{\"id\":\"" SUP "\"}");
	EV(sc, 0, NULL, "fx_rate.upsert",
		"{\"id\":\"" FX0 "\",\"on\":\"2026-12-01\",\"base_currency\":\"USD\",\"quote_currency\":\"RUB\","
		"\"rate_micro\":83000000,\"source\":\"manual\",\"note\":null}");
	EV(sc, 0, NULL, "assumption.upsert",
		"{\"id\":\"" ASSUME "\",\"key\":\"inflation\",\"value_low_micro\":70000,"
		"\"value_high_micro\":90000,\"unit\":\"ppm\",\"valid_from\":null,\"valid_to\":null,"
		"\"source\":\"guess\",\"confidence\":\"low\"}");
	EV(sc, 0, NULL, "scenario.upsert", "{\"id\":\"" SCEN "\",\"overrides\":{\"inflation_ppm\":80000}}");
	EV(sc, 0, NULL, "extension_record.upsert",
		"{\"id\":\"" EXT "\",\"module\":null,\"type\":null,\"payload\":{\"answer\":42}}");

	/* a shopping run: the order, its payment, its delivery, the goods put away */
	EV(sc, 0, O0, "order.create",
		"{\"id\":\"" O0 "\",\"on\":\"2026-12-01\",\"supplier\":\"" SUP "\",\"status\":\"placed\","
		"\"currency\":\"RUB\",\"origin\":null}");
	EV(sc, 0, O0, "order_line.upsert",
		"{\"id\":\"" Q0 "\",\"order_id\":\"" O0 "\",\"kind_id\":\"" K1 "\",\"qty\":2000,"
		"\"unit_price_minor\":100000,\"currency\":\"RUB\",\"expense_account_id\":\"" AC1 "\","
		"\"received_qty\":null}");
	EV(sc, 0, O0, "order_line.upsert",
		"{\"id\":\"" Q1 "\",\"order_id\":\"" O0 "\",\"kind_id\":\"" K3 "\",\"qty\":500,"
		"\"unit_price_minor\":25000,\"currency\":\"RUB\",\"expense_account_id\":\"" AC1 "\","
		"\"received_qty\":null}");
	EV(sc, 0, O0, "order_line.upsert",
		"{\"id\":\"" Q2 "\",\"order_id\":\"" O0 "\",\"kind_id\":\"" K2 "\",\"qty\":1,"
		"\"unit_price_minor\":300000,\"currency\":\"RUB\",\"expense_account_id\":\"" AC1 "\","
		"\"received_qty\":null}");
	EV(sc, 0, O0, "order_line.upsert",
		"{\"id\":\"" Q3 "\",\"order_id\":\"" O0 "\",\"kind_id\":\"" K4 "\",\"qty\":3000,"
		"\"unit_price_minor\":60000,\"currency\":\"RUB\",\"expense_account_id\":\"" AC1 "\","
		"\"received_qty\":null}");
	EV(sc, 0, O0, "txn.post",
		"{\"id\":\"" X0 "\",\"on\":\"2026-12-01\",\"currency\":\"RUB\",\"payee\":\"" SUP "\","
		"\"origin\":null}");
	EV(sc, 0, O0, "order_payment.upsert",
		"{\"order_id\":\"" O0 "\",\"transaction_id\":\"" X0 "\"}");
	EV(sc, 0, O0, "split.upsert",
		"{\"id\":\"" SP0 "\",\"transaction_id\":\"" X0 "\",\"account_id\":\"" AC0 "\","
		"\"amount_minor\":-485000,\"person_id\":null,\"kind_id\":null,\"location_id\":null}");
	EV(sc, 0, O0, "split.upsert",
		"{\"id\":\"" SP1 "\",\"transaction_id\":\"" X0 "\",\"account_id\":\"" AC2 "\","
		"\"amount_minor\":485000,\"person_id\":null,\"kind_id\":null,\"location_id\":null}");
	EV(sc, 0, O0, "delivery.record",
		"{\"id\":\"" D0 "\",\"on\":\"2026-12-03\",\"order\":\"" O0 "\",\"inbox\":\"" L1 "\"}");
	EV(sc, 0, O0, "delivery_line.upsert",
		"{\"id\":\"" DL0 "\",\"delivery_id\":\"" D0 "\",\"order_line_id\":\"" Q0 "\","
		"\"kind_id\":\"" K1 "\",\"qty\":2000,\"lot\":{\"id\":\"" T0 "\",\"produced_on\":\"2026-11-01\","
		"\"expires_on\":\"2027-11-01\",\"batch_code\":\"B1\",\"unit_cost_minor\":50,\"currency\":\"RUB\"}}");
	EV(sc, 0, O0, "delivery_line.upsert",
		"{\"id\":\"" DL1 "\",\"delivery_id\":\"" D0 "\",\"order_line_id\":\"" Q1 "\","
		"\"kind_id\":\"" K3 "\",\"qty\":500}");
	EV(sc, 0, O0, "delivery_line.upsert",
		"{\"id\":\"" DL2 "\",\"delivery_id\":\"" D0 "\",\"order_line_id\":\"" Q2 "\","
		"\"kind_id\":\"" K2 "\",\"qty\":1,\"unit\":{\"id\":\"" ITEM "\",\"serial\":\"SN-1\","
		"\"price_minor\":300000,\"currency\":\"RUB\",\"warranty_until\":\"2028-12-01\","
		"\"home_location_id\":\"" L2 "\"}}");
	EV(sc, 0, O0, "delivery_line.upsert",
		"{\"id\":\"" DL3 "\",\"delivery_id\":\"" D0 "\",\"order_line_id\":\"" Q3 "\","
		"\"kind_id\":\"" K4 "\",\"qty\":3000,\"lot\":{\"id\":\"" T1 "\",\"expires_on\":\"2027-06-01\"}}");
	EV(sc, 0, O0, "txn.post",
		"{\"id\":\"" X1 "\",\"on\":\"2026-12-03\",\"currency\":\"RUB\",\"payee\":null,\"origin\":null}");
	EV(sc, 0, O0, "split.upsert",
		"{\"id\":\"" SP2 "\",\"transaction_id\":\"" X1 "\",\"account_id\":\"" AC2 "\","
		"\"amount_minor\":-485000,\"person_id\":null,\"kind_id\":null,\"location_id\":null}");
	EV(sc, 0, O0, "split.upsert",
		"{\"id\":\"" SP3 "\",\"transaction_id\":\"" X1 "\",\"account_id\":\"" AC1 "\","
		"\"amount_minor\":485000,\"person_id\":\"" P0 "\",\"kind_id\":\"" K1 "\","
		"\"location_id\":\"" L1 "\"}");
	EV(sc, 0, O0, "stock.in",
		"{\"kind\":\"" K1 "\",\"lot\":\"" T0 "\",\"loc\":\"" L1 "\",\"qty\":2000,"
		"\"reason\":\"purchase\",\"ref\":\"" DL0 "\"}");
	EV(sc, 0, O0, "stock.in",
		"{\"kind\":\"" K3 "\",\"loc\":\"" L1 "\",\"qty\":500,\"reason\":\"purchase\",\"ref\":\"" DL1 "\"}");
	EV(sc, 0, O0, "stock.in",
		"{\"kind\":\"" K4 "\",\"lot\":\"" T1 "\",\"loc\":\"" L1 "\",\"qty\":3000,"
		"\"reason\":\"purchase\",\"ref\":\"" DL3 "\"}");
	EV(sc, 0, O0, "stock.move", "{\"kind\":\"" K3 "\",\"from\":\"" L1 "\",\"to\":\"" L2 "\",\"qty\":450}");
	EV(sc, 0, O0, "lot.open", "{\"lot\":\"" T0 "\",\"on\":\"2026-12-10\"}");
	EV(sc, 0, O0, "unit.move", "{\"unit\":\"" ITEM "\",\"to\":\"" L2 "\"}");

	/* the same kind cooked with on two phones, and a count after both */
	EV(sc, 1, NULL, "stock.out",
		"{\"kind\":\"" K1 "\",\"lot\":\"" T0 "\",\"loc\":\"" L1 "\",\"qty\":300,"
		"\"reason\":\"consumed\"}");
	EV(sc, 2, NULL, "stock.out",
		"{\"kind\":\"" K1 "\",\"lot\":\"" T0 "\",\"loc\":\"" L1 "\",\"qty\":200,"
		"\"reason\":\"consumed\"}");
	EV(sc, 1, NULL, "stock.count",
		"{\"kind\":\"" K1 "\",\"lot\":\"" T0 "\",\"loc\":\"" L1 "\",\"qty\":1450,"
		"\"counted_on\":\"2026-12-12\"}");
	EV(sc, 0, NULL, "lot.upsert",
		"{\"id\":\"" T2 "\",\"kind_id\":\"" K0 "\",\"qty_initial\":90,"
		"\"expires_on\":\"2027-01-01\",\"batch_code\":\"TJ\"}");
	EV(sc, 0, NULL, "stock.transform",
		"{\"inputs\":[{\"kind\":\"" K3 "\",\"loc\":\"" L2 "\",\"qty\":100}],"
		"\"outputs\":[{\"kind\":\"" K0 "\",\"loc\":\"" L2 "\",\"qty\":90,\"lot\":\"" T2 "\"}]}");
	EV(sc, 2, NULL, "stock.count",
		"{\"kind\":\"" K3 "\",\"loc\":\"" L2 "\",\"qty\":350,\"counted_on\":\"2026-12-13\"}");
	EV(sc, 2, NULL, "unit.move",
		"{\"unit\":\"" ITEM "\",\"to\":\"" L3 "\",\"holder\":\"" P0 "\",\"status\":\"lent\"}");
	EV(sc, 0, NULL, "unit.move", "{\"unit\":\"" ITEM "\",\"to\":\"" L1 "\"}");
	EV(sc, 0, NULL, "wish.update",
		"{\"id\":\"" WISH "\",\"kind_id\":\"" K5 "\",\"qty\":2,\"status\":\"wanted\","
		"\"source\":\"manual\"}");
	EV(sc, 0, NULL, "wish.update",
		"{\"id\":\"" WISH "\",\"kind_id\":\"" K5 "\",\"qty\":2,\"status\":\"ordered\"}");

	/* a second order, cancelled, then updated */
	EV(sc, 1, O1, "order.create",
		"{\"id\":\"" O1 "\",\"on\":\"2026-12-05\",\"status\":\"placed\",\"currency\":\"USD\","
		"\"origin\":\"online\"}");
	EV(sc, 1, O1, "order_line.upsert",
		"{\"id\":\"" Q5 "\",\"order_id\":\"" O1 "\",\"kind_id\":\"" K5 "\",\"qty\":2,"
		"\"unit_price_minor\":1500,\"currency\":\"USD\",\"expense_account_id\":null,"
		"\"received_qty\":null}");
	EV(sc, 0, NULL, "order.cancel", "{\"id\":\"" O1 "\"}");
	EV(sc, 1, O1, "order_payment.upsert",
		"{\"order_id\":\"" O1 "\",\"transaction_id\":\"" X1 "\"}");
	EV(sc, 1, O1, "order_payment.delete",
		"{\"order_id\":\"" O1 "\",\"transaction_id\":\"" X1 "\"}");
	EV(sc, 1, O1, "order_payment.upsert",
		"{\"order_id\":\"" O1 "\",\"transaction_id\":\"" X1 "\"}");
	EV(sc, 2, NULL, "order.update",
		"{\"id\":\"" O1 "\",\"on\":\"2026-12-05\",\"status\":\"refunded\",\"currency\":\"USD\","
		"\"origin\":\"online\"}");

	/* one kind edited on three phones; deletes, and a revival */
	EV(sc, 1, NULL, "kind.upsert", "{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\",\"specs\":{\"brand\":\"X\"}}");
	EV(sc, 2, NULL, "kind.upsert", "{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\",\"pack_size\":1000,\"pack_unit\":\"g\"}");
	EV(sc, 0, NULL, "kind.upsert", "{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\",\"specs\":null}");
	EV(sc, 1, NULL, "kind.delete", "{\"id\":\"" K5 "\"}");
	EV(sc, 2, NULL, "kind.upsert", "{\"id\":\"" K5 "\",\"base_unit\":\"pc\",\"tracking\":\"unit\"}");
	EV(sc, 0, NULL, "kind.delete", "{\"id\":\"" K4 "\"}");
	memcpy(sc->k4_deleted, sc->last, HC_HLC_TEXT);
	EV(sc, 2, NULL, "kind_tag.delete",
		"{\"kind_id\":\"" K1 "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}");
	EV(sc, 0, NULL, "kind_tag.upsert",
		"{\"kind_id\":\"" K1 "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}");
	EV(sc, 1, NULL, "setting.delete", "{\"key\":\"name\"}");
	EV(sc, 2, NULL, "translation.delete",
		"{\"entity\":\"kind\",\"entity_id\":\"" K0 "\",\"field\":\"name\",\"lang\":\"en\"}");
	EV(sc, 1, NULL, "kind_alias.upsert",
		"{\"id\":\"" ALIAS "\",\"kind_id\":\"" K0 "\",\"scheme\":\"gtin\",\"value\":\"4600000000000\"}");
	EV(sc, 0, NULL, "note.upsert",
		"{\"id\":\"" NOTE "\",\"entity\":\"kind\",\"entity_id\":\"" K0 "\",\"text\":\"keep dry\"}");
	EV(sc, 1, NULL, "note.upsert", "{\"id\":\"" NOTE "\",\"text\":\"keep very dry\"}");
	EV(sc, 2, NULL, "note.delete", "{\"id\":\"" NOTE "\"}");
	EV(sc, 1, NULL, "proposal.create",
		"{\"id\":\"" PROP "\",\"kind\":\"setup\",\"title\":\"Labels\",\"items\":[{\"op\":\"note.upsert\","
		"\"payload\":{\"id\":\"" NOTE2 "\",\"text\":\"a\"}}],\"note\":\"please\"}");
	EV(sc, 2, NULL, "proposal.decide", "{\"id\":\"" PROP "\",\"decision\":\"approve\",\"note\":\"fine\"}");
	memcpy(sc->decided, sc->last, HC_HLC_TEXT);
	EV(sc, 0, NULL, "rule.create",
		"{\"id\":\"" RULE "\",\"template\":{\"payee\":\"ISP\",\"amount_minor\":150000},"
		"\"frequency\":\"monthly\",\"next_on\":\"2027-01-05\",\"indexation_ppm\":80000}");
	EV(sc, 1, NULL, "rule.update", "{\"id\":\"" RULE "\",\"indexation_ppm\":90000}");
	EV(sc, 0, NULL, "transfer.post",
		"{\"id\":\"" XFERS "\",\"on\":\"2026-12-06\",\"from_account\":\"" AC0 "\","
		"\"from_amount_minor\":10000,\"to_account\":\"" AC3 "\",\"to_amount_minor\":120,"
		"\"fx_rate_id\":\"" FX0 "\",\"note\":\"cash\"}");
	EV(sc, 0, NULL, "txn.post",
		"{\"id\":\"" TXA "\",\"on\":\"2026-12-06\",\"currency\":\"RUB\",\"payee\":null,"
		"\"origin\":null,\"transfer_id\":\"" XFERS "\",\"fx_rate_id\":\"" FX0 "\"}");
	EV(sc, 0, NULL, "txn.post",
		"{\"id\":\"" TXB "\",\"on\":\"2026-12-06\",\"currency\":\"USD\",\"payee\":null,"
		"\"origin\":null,\"transfer_id\":\"" XFERS "\",\"fx_rate_id\":\"" FX0 "\"}");
	/* stored and skipped: deferred by this build, and not known at all */
	EV(sc, 1, NULL, "kind.merge", "{\"survivor\":\"" K0 "\",\"merged\":[\"" K3 "\"]}");
	EV(sc, 1, NULL, "conflict.resolve", "{\"conflict\":\"" U(9, 9) "\",\"choice\":\"recount\",\"note\":null}");
	EV(sc, 2, NULL, "menu.cooked", "{\"anything\":[1,2]}");
	return ok && sc->n > 90u;
}

static void scn_free(scn_t *sc)
{
	for(size_t i = 0; i < sc->n; i++) {
		free((char *)sc->ev[i].json);
	}
	free(sc->ev);
}

/* ─────────────────────────── the state, as text ─────────────────────────── */

static bool same_state(hc_store *a, hc_store *b, const char *what)
{
	char why[512];
	const bool same = state_same(a, b, why, sizeof(why));

	if(!same) {
		fail(what, why);
	}
	return same;
}

/* ─────────────────────────── the tests ─────────────────────────── */

static void test_open(void)
{
	hc_store *s = NULL;
	hc_store_stats st;

	expect(open_store(&s, NULL, DEV_A), "hc_store_open", "an in-memory store refused to open");
	if(s == NULL) {
		return;
	}
	hc_store_info(s, &st);
	expect(st.events == 0 && st.own == 0 && st.unfolded == 0 && st.failed == 0, "hc_store_open",
		"a new store is not empty");
	(void)printf("store: engine %s\n", hc_db_version());
	hc_store_close(s);
	hc_store *bad = NULL;
	expect(!hc_store_open(&bad, NULL, "not-a-device", NULL, 0), "hc_store_open",
		"opened for something that is not a device id");
}

static void test_own_events(void)
{
	hc_store *s = NULL;
	hc_store_stats st;
	hc_vc vc, none;
	hc_sync_event page[8];
	bool more = true;
	size_t n;
	char h0[HC_HLC_TEXT], h1[HC_HLC_TEXT], h2[HC_HLC_TEXT];
	char want[512];

	if(!open_store(&s, NULL, DEV_B)) {
		fail("hc_store_open", "refused");
		return;
	}
	const char *first = "{\"id\":\"" U(0, 5) "\",\"text\":\"first\",\"entity\":null,\"entity_id\":null}";
	const char *second = "{\"id\":\"" U(0, 6) "\",\"text\":\"second\",\"entity\":null,\"entity_id\":null}";
	const char *third = "{\"id\":\"" U(0, 7) "\",\"text\":\"third\",\"entity\":null,\"entity_id\":null}";
	expect(hc_store_emit(s, MS, "", "note.upsert", 1, first, strlen(first)), "hc_store_emit",
		"the first event was not written");
	expect(hc_store_emit(s, MS + 5ull, "", "note.upsert", 1, second, strlen(second)), "hc_store_emit",
		"the second event was not written");
	hc_store_info(s, &st);
	expect(st.events == 2 && st.own == 2, "hc_store_info", "not two own events");
	(void)snprintf(want, sizeof(want), "1\t%s\tnote.upsert\n2\t%s\tnote.upsert\n",
		stamp(h0, MS, 0), stamp(h1, MS + 5ull, 0));
	expect_row(s, "SELECT seq, hlc, type FROM event ORDER BY seq", want, "hc_store_emit");
	expect_row(s, "SELECT id, text, deleted_at FROM note ORDER BY id",
		U(0, 5) "\tfirst\t\\N\n" U(0, 6) "\tsecond\t\\N\n", "note.upsert");

	/* the vector clock and the page: both events, as they were written */
	hc_store_vc(s, &vc);
	expect(vc.n == 1 && hc_vc_get(&vc, DEV_B) != NULL && hc_vc_get(&vc, DEV_B)->seq == 2,
		"hc_store_vc", "not the two events of this device");
	hc_vc_init(&none);
	n = hc_store_page(s, &none, NULL, 8, 100000u, page, &more);
	expect(n == 2 && !more, "hc_store_page", "not the whole log in one page");
	if(n == 2) {
		hc_arena ea;
		hc_event_head head;
		const char *body = "{\"id\":\"" U(0, 5) "\",\"text\":\"first\","
			"\"entity\":null,\"entity_id\":null}";
		(void)hc_arena_init(&ea, 8u * 1024u, 1024u * 1024u);
		expect(hc_event_check(page[0].json, page[0].len, &ea, &head)
			&& strcmp(head.dev, DEV_B) == 0 && head.seq == 1
			&& strcmp(head.hlc, h0) == 0 && head.payload_len == strlen(body)
			&& memcmp(head.payload, body, head.payload_len) == 0
			&& hc_event_verify(&head, ID_B.pk), "hc_store_page",
			"the envelope came back changed or its signature did not hold");
		hc_arena_free(&ea);
		(void)snprintf(want, sizeof(want), "\"seq\":2,\"hlc\":\"%s\"", h1);
		expect(strstr(page[1].json, want) != NULL, "hc_store_emit", "the second stamp");
	}

	/* an overlong type is refused without touching uninitialised memory */
	char long_type[80];
	memset(long_type, 'a', sizeof(long_type) - 1u);
	long_type[sizeof(long_type) - 1u] = '\0';
	expect(!hc_store_emit(s, MS + 10ull, "", long_type, 1, first, strlen(first)),
		"hc_store_emit", "accepted an overlong event type");
	/* an outer transaction rolls the log and the clocks back together */
	expect(hc_store_tx_begin(s), "hc_store_tx_begin", "refused");
	expect(hc_store_emit(s, MS + 10ull, "", "note.upsert", 1, third, strlen(third)),
		"hc_store_emit", "the event in the outer transaction was not written");
	hc_store_tx_rollback(s);
	hc_store_info(s, &st);
	expect(st.events == 2 && st.own == 2 && hc_store_own_seq(s) == 2,
		"hc_store_tx_rollback", "the rolled-back event left state behind");
	expect_row(s, "SELECT count(*) FROM event", "2\n", "hc_store_tx_rollback");
	(void)h2;
	hc_store_close(s);
}

static void test_records(void)
{
	hc_store *a = NULL, *b = NULL;
	hc_sync_event page[16], shuffled[16];
	hc_store_stats before, after;
	hc_vc vc;
	bool more = false;
	size_t n;
	char h[HC_HLC_TEXT], want[512];

	/* five events of one kind on one phone: a full one, a patch, a delete, a revival */
	if(!open_store(&a, NULL, DEV_A) || !open_store(&b, NULL, DEV_B)) {
		fail("hc_store_open", "refused");
		hc_store_close(a);
		return;
	}
	(void)emit(a, MS, "", "kind.upsert", "{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\",\"category_id\":\"" G0 "\","
		"\"specs\":{\"a\":1},\"pack_size\":10}");
	(void)emit(a, MS + 1ull, "", "kind.upsert", "{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\",\"specs\":null,\"pack_size\":20}");
	(void)snprintf(want, sizeof(want), "g\tbulk\t%s\t\\N\t20\t\\N\n", G0);
	expect_row(a, "SELECT base_unit, tracking, category_id, specs, pack_size, deleted_at FROM kind",
		want, "kind.upsert");
	(void)emit(a, MS + 2ull, "", "kind.delete", "{\"id\":\"" K0 "\"}");
	(void)snprintf(want, sizeof(want), "%s\n", stamp(h, MS + 2ull, 0));
	expect_row(a, "SELECT deleted_at FROM kind", want, "kind.delete");
	(void)emit(a, MS + 3ull, "", "kind.upsert", "{\"id\":\"" K0 "\",\"base_unit\":\"g\",\"tracking\":\"bulk\"}");
	expect_why(a, "SELECT base_unit, specs, pack_size, deleted_at FROM kind", "g\t\\N\t20\t\\N\n",
		"kind.upsert", "a later upsert did not revive the record");

	/* link and key-value tables: a row exists while its latest event is an upsert */
	(void)emit(a, MS + 4ull, "", "kind_tag.upsert", "{\"kind_id\":\"" K0 "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}");
	expect_row(a, "SELECT count(*) FROM kind_tag", "1\n", "kind_tag.upsert");
	(void)emit(a, MS + 5ull, "", "kind_tag.delete", "{\"kind_id\":\"" K0 "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}");
	expect_row(a, "SELECT count(*) FROM kind_tag", "0\n", "kind_tag.delete");
	(void)emit(a, MS + 6ull, "", "setting.upsert", "{\"key\":\"k\",\"value\":\"a word\"}");
	(void)emit(a, MS + 7ull, "", "setting.upsert", "{\"key\":\"n\",\"value\":{\"x\":[1,2]}}");
	expect_why(a, "SELECT key, value FROM setting ORDER BY key", "k\t\"a word\"\nn\t{\"x\":[1,2]}\n",
		"setting.upsert", "a value is not kept as the JSON it is");

	/* the same eight events on a second phone, in another order: the same rows */
	hc_vc_init(&vc); /* a peer that holds nothing */
	n = hc_store_page(a, &vc, NULL, 16, 1000000u, page, &more);
	if(n != 8 || more) {
		char why[400];
		(void)snprintf(why, sizeof(why), "the page holds %zu events, more %d: %s", n, more ? 1 : 0,
			hc_store_error(a));
		fail("hc_store_page", why);
		hc_store_close(a);
		hc_store_close(b);
		return;
	}
	const size_t order[] = { 3, 2, 0, 1, 4, 5, 6, 7 }; /* the revival before the delete */
	for(size_t i = 0; i < n && i < 8u; i++) {
		shuffled[i] = page[order[i]];
	}
	expect(hc_store_apply(b, shuffled, n) == 8, "hc_store_apply", "not every event was new");
	(void)snprintf(want, sizeof(want), "g\tbulk\t%s\t\\N\t20\t\\N\n", G0);
	expect_why(b, "SELECT base_unit, tracking, category_id, specs, pack_size, deleted_at FROM kind",
		want, "the fold", "the order of arrival changed a record");
	expect_why(b, "SELECT count(*) FROM kind_tag", "0\n", "the fold",
		"the order of arrival changed a link table");
	/* applied again: nothing changes, and nothing is counted twice */
	hc_store_info(b, &before);
	expect(hc_store_apply(b, shuffled, n) == 0, "hc_store_apply", "a message applied twice was new");
	hc_store_info(b, &after);
	expect(before.events == after.events, "hc_store_apply", "the log grew on a repeat");
	/* what is not an event is not kept, and the rest of the message is */
	shuffled[2].json = "{\"dev\":\"" DEV_A "\",\"seq\":9,\"hlc\":\"0000000000000001\",\"t\":\"x\",\"v\":1}";
	shuffled[2].len = strlen(shuffled[2].json);
	expect(hc_store_apply(b, shuffled, 3) == 0 && b != NULL, "hc_store_apply", "a bad event was kept");
	hc_store_info(b, &after);
	expect(after.refused == 1 && after.events == before.events, "hc_store_apply",
		"a bad envelope was stored, or counted wrong");
	hc_store_close(a);
	hc_store_close(b);
}

/* 06 §5.4: flour at one place, two phones, a count between two deltas. */
static void test_stock(void)
{
	hc_store *a = NULL;
	hc_arena ar;
	hc_sync_msg msg;
	char text[4096];
	char h[HC_HLC_TEXT];

	if(!open_store(&a, NULL, DEV_A)) {
		fail("hc_store_open", "refused");
		return;
	}
	(void)emit(a, MS, "", "stock.in", "{\"kind\":\"" K0 "\",\"loc\":\"" L1 "\",\"qty\":1000,\"reason\":\"purchase\"}");
	(void)emit(a, MS + 1ull, "", "stock.out", "{\"kind\":\"" K0 "\",\"loc\":\"" L1 "\",\"qty\":720,\"reason\":\"consumed\"}");
	expect_why(a, "SELECT qty, last_count_hlc FROM stock_level", "280\t\\N\n", "stock.out",
		"1000 - 720");
	(void)emit(a, MS + 3ull, "", "stock.in", "{\"kind\":\"" K0 "\",\"loc\":\"" L1 "\",\"qty\":2000,\"reason\":\"purchase\"}");
	expect_why(a, "SELECT qty FROM stock_level", "2280\n", "stock.in",
		"the phone's own view before the merge: 1000 - 720 + 2000");

	/* the other phone's count, typed between the two deltas */
	char envbuf[2048];
	char payload[512];
	(void)snprintf(payload, sizeof(payload),
		"{\"kind\":\"" K0 "\",\"loc\":\"" L1 "\",\"qty\":300,\"counted_on\":\"2026-12-17\"}");
	if(!signed_event(envbuf, sizeof(envbuf), identity_for(DEV_B), 1, stamp(h, MS + 2ull, 0),
		NULL, "stock.count", 1, payload)) {
		fail("signed_event", "count did not fit");
	}
	text[0] = '\0';
	(void)snprintf(text, sizeof(text), "{\"vc\":{},\"events\":[%s],\"more\":false}", envbuf);
	(void)hc_arena_init(&ar, 64u * 1024u, 1024u * 1024u);
	expect(hc_sync_decode(text, strlen(text), &ar, &msg), "hc_sync_decode", "refused the count");
	expect(hc_store_apply(a, msg.events, msg.n) == 1, "hc_store_apply", "the count was not kept");
	(void)snprintf(text, sizeof(text), "2300\t%s\n", h);
	expect_why(a, "SELECT qty, last_count_hlc FROM stock_level", text, "06 §5.4",
		"the count observed the shelf later: 300 + 2000, and nothing of before");
	hc_arena_free(&ar);

	/* a delta recorded after the count arrives: 2300 - it */
	(void)emit(a, MS + 4ull, "", "stock.out", "{\"kind\":\"" K0 "\",\"loc\":\"" L1 "\",\"qty\":50,\"reason\":\"consumed\"}");
	expect_why(a, "SELECT qty FROM stock_level", "2250\n", "stock.out", "2300 - 50");

	/* a delta typed before the count, delivered after it: stored, changing nothing */
	hc_sync_event late[1];
	(void)snprintf(payload, sizeof(payload),
		"{\"kind\":\"" K0 "\",\"loc\":\"" L1 "\",\"qty\":999,\"reason\":\"consumed\"}");
	if(!signed_event(envbuf, sizeof(envbuf), identity_for(DEV_C), 1, stamp(h, MS + 1ull, 1),
		NULL, "stock.out", 1, payload)) {
		fail("signed_event", "late delta did not fit");
	}
	late[0].json = envbuf;
	late[0].len = strlen(envbuf);
	expect(hc_store_apply(a, late, 1) == 1, "hc_store_apply", "a late delta was not kept");
	expect_why(a, "SELECT qty FROM stock_level", "2250\n", "02 §11",
		"a late delta behind the newest count changed the level");
	expect_why(a, "SELECT count(*) FROM event", "6\n", "02 §11", "a late delta was not stored");
	hc_store_close(a);
}

static void test_clock_and_pages(void)
{
	hc_store *s = NULL;
	hc_sync_event ev[6], page[16];
	hc_sync_msg msg;
	hc_arena ar;
	hc_vc vc, peer;
	char text[1024];
	bool more = true;
	size_t n;

	if(!open_store(&s, NULL, DEV_C)) {
		fail("hc_store_open", "refused");
		return;
	}
	/* device A holds 1, 2, 4, 5 — a hole at 3; device B holds 2, 3 — nothing of 1 */
	static const char *const devs[] = { DEV_A, DEV_A, DEV_A, DEV_A, DEV_B, DEV_B };
	static const unsigned long long seqs[] = { 1, 2, 4, 5, 2, 3 };
	static char json[6][1024];
	for(size_t i = 0; i < 6u; i++) {
		char hlc[HC_HLC_TEXT];
		(void)snprintf(hlc, sizeof(hlc), "%016llx", (unsigned long long)(i + 1u));
		if(!signed_event(json[i], sizeof(json[i]), identity_for(devs[i]), seqs[i], hlc,
			NULL, "note.upsert", 1,
			"{\"id\":\"" U(0, 0) "\",\"text\":\"x\"}")) {
			fail("signed_event", "count/pages event did not fit");
		}
		ev[i].json = json[i];
		ev[i].len = strlen(json[i]);
	}
	/* a message with an event of sequence 0 is refused whole */
	(void)snprintf(text, sizeof(text),
		"{\"vc\":{},\"events\":[{\"dev\":\"" DEV_A "\",\"seq\":0,\"hlc\":\"0000000000000009\","
		"\"t\":\"note.upsert\",\"v\":1,\"p\":{\"id\":\"" U(0, 0) "\",\"text\":\"x\"}}],\"more\":false}");
	(void)hc_arena_init(&ar, 256u * 1024u, 1024u * 1024u);
	expect(!hc_sync_decode(text, strlen(text), &ar, &msg), "hc_sync_decode",
		"accepted a message with an event of sequence 0");
	hc_arena_free(&ar);
	expect(hc_store_apply(s, ev, 4) == 4 && hc_store_apply(s, ev + 4, 2) == 2, "hc_store_apply",
		"not six events kept");
	hc_store_vc(s, &vc);
	expect(vc.n == 2 && hc_vc_get(&vc, DEV_A) != NULL && hc_vc_get(&vc, DEV_A)->seq == 2
		&& hc_vc_get(&vc, DEV_B) != NULL && hc_vc_get(&vc, DEV_B)->seq == 0,
		"hc_store_vc", "the prefix went past a hole, or past a missing first event");

	/* nothing to send a peer that holds it all */
	hc_vc_init(&peer);
	(void)hc_vc_raise(&peer, DEV_A, 5);
	(void)hc_vc_raise(&peer, DEV_B, 3);
	expect(hc_store_page(s, &peer, NULL, 16, 1000000u, page, &more) == 0 && !more, "hc_store_page",
		"a page carried what the peer holds");
	/* two above the clock of A: 4 and 5, oldest first */
	hc_vc_init(&peer);
	(void)hc_vc_raise(&peer, DEV_A, 2);
	(void)hc_vc_raise(&peer, DEV_B, 3);
	n = hc_store_page(s, &peer, NULL, 16, 1000000u, page, &more);
	if(n != 2 || more) {
		char why[600];
		(void)snprintf(why, sizeof(why), "the page holds %zu events, more %d: %.300s", n,
			more ? 1 : 0, (n > 0) ? page[0].json : "(empty)");
		fail("hc_store_page", why);
	}
	expect(n == 2 && !more && strstr(page[0].json, "\"seq\":4") != NULL
		&& strstr(page[1].json, "\"seq\":5") != NULL, "hc_store_page",
		"not the two events the peer lacks, oldest first");
	/* a budget of one event: one per page, until the log is delivered */
	hc_vc_init(&peer);
	size_t total = 0;
	more = true;
	for(uint32_t round = 0; round < 10u && more; round++) {
		n = hc_store_page(s, &peer, NULL, 1, 1000000u, page, &more);
		total += n;
		if(getenv("HC_TEST_DEBUG") != NULL) {
			(void)printf("  round %u: %zu event(s), more %d: %.200s\n", round, n, more ? 1 : 0,
				(n > 0) ? page[0].json : "(empty)");
		}
		hc_event_head head;
		hc_arena ea;
		(void)hc_arena_init(&ea, 8u * 1024u, 1024u * 1024u);
		if(hc_event_check(page[0].json, page[0].len, &ea, &head)) {
			(void)hc_vc_raise(&peer, head.dev, head.seq);
		}
		else {
			fail("hc_event_check", "a paged event does not decode");
		}
		hc_arena_free(&ea);
	}
	expect(total == 6 && !more, "hc_store_page", "one event per page did not deliver the whole log");
	hc_store_close(s);
}

/* The clock with its ranges: a phone restored from an older bundle holds its
 * device's events above a hole, and another's from where it met them. */
static void test_clock_ranges(void)
{
	static const char *const devs[] = { DEV_A, DEV_A, DEV_A, DEV_A, DEV_A, DEV_A, DEV_A,
		DEV_B, DEV_B };
	static const unsigned long long seqs[] = { 1, 2, 3, 10, 11, 12, 20, 5, 6 };
	static const char *const ids[] = { U(0, 1), U(0, 2), U(0, 3), U(0, 4), U(0, 5), U(0, 6),
		U(0, 7), U(0, 8), U(0, 9) };
	static char json[9][1024];
	hc_store *s = NULL;
	hc_sync_event ev[9], page[16];
	hc_vc vc, peer;
	hc_hold hold, held;
	char why[256];

	if(!open_store(&s, NULL, DEV_C)) {
		return;
	}
	for(size_t i = 0; i < 9u; i++) {
		char hlc[HC_HLC_TEXT], payload[256];
		(void)snprintf(hlc, sizeof(hlc), "%016llx", (unsigned long long)(i + 1u));
		(void)snprintf(payload, sizeof(payload),
			"{\"id\":\"%s\",\"text\":\"x\"}", ids[i]);
		if(!signed_event(json[i], sizeof(json[i]), identity_for(devs[i]), seqs[i], hlc,
			NULL, "note.upsert", 1, payload)) {
			fail("signed_event", "clock ranges event did not fit");
		}
		ev[i].json = json[i];
		ev[i].len = strlen(json[i]);
	}
	expect(hc_store_apply(s, ev, 9) == 9, "hc_store_apply", "not nine events kept");
	hc_store_clock(s, &vc, &hold);
	expect(vc.n == 2 && hc_vc_get(&vc, DEV_A) != NULL && hc_vc_get(&vc, DEV_A)->seq == 3
		&& hc_vc_get(&vc, DEV_B) != NULL && hc_vc_get(&vc, DEV_B)->seq == 0,
		"hc_store_clock", "the prefixes are not 3 and 0");
	expect(hold.n == 2 && hc_hold_get(&hold, DEV_A) != NULL
		&& hc_hold_get(&hold, DEV_A)->n == 2
		&& hc_hold_get(&hold, DEV_A)->r[0].from == 10 && hc_hold_get(&hold, DEV_A)->r[0].to == 12
		&& hc_hold_get(&hold, DEV_A)->r[1].from == 20 && hc_hold_get(&hold, DEV_A)->r[1].to == 20
		&& hc_hold_get(&hold, DEV_B) != NULL && hc_hold_get(&hold, DEV_B)->n == 1
		&& hc_hold_get(&hold, DEV_B)->r[0].from == 5 && hc_hold_get(&hold, DEV_B)->r[0].to == 6,
		"hc_store_clock", "the ranges above the holes are not 10..12, 20 and 5..6");

	/* the page for a peer that holds the prefixes and 10..12: not those */
	bool more = true;
	hc_vc_init(&peer);
	(void)hc_vc_raise(&peer, DEV_A, 3);
	hc_hold_init(&held);
	(void)hc_hold_add(&held, DEV_A, 10, 12);
	const size_t n = hc_store_page(s, &peer, &held, 16, 1000000u, page, &more);
	(void)snprintf(why, sizeof(why), "the page holds %zu event(s), more %d", n, more ? 1 : 0);
	expect(n == 3 && !more, "hc_store_page", why);
	if(n == 3) {
		expect(strstr(page[0].json, U(0, 4)) == NULL && strstr(page[1].json, U(0, 8)) != NULL
			&& strstr(page[0].json, U(0, 7)) != NULL, "hc_store_page",
			"it sent a range the peer said it holds");
	}
	/* without the ranges it would be six */
	hc_vc_init(&peer);
	(void)hc_vc_raise(&peer, DEV_A, 3);
	expect(hc_store_page(s, &peer, NULL, 16, 1000000u, page, &more) == 6 && !more,
		"hc_store_page", "not six events for a peer that told only its prefixes");
	hc_store_close(s);
}

/* Groups: a page keeps one whole when it fits, even when another phone's
 * event falls between two of its events; the event capacity is a hard cap. */
static void test_groups(void)
{
	hc_store *s = NULL;
	hc_sync_event page[16];
	hc_vc peer;
	char h[HC_HLC_TEXT], json[512];
	bool more = false;
	size_t n;

	if(!open_store(&s, NULL, DEV_A)) {
		fail("hc_store_open", "refused");
		return;
	}
	const char *grp = U(0, 9);
	const char *one = "{\"id\":\"" U(1, 1) "\",\"text\":\"one\"}";
	const char *two = "{\"id\":\"" U(1, 2) "\",\"text\":\"two\"}";
	const char *three = "{\"id\":\"" U(1, 3) "\",\"text\":\"three\"}";
	(void)hc_store_emit(s, 1000ull, grp, "note.upsert", 1, one, strlen(one));
	(void)hc_store_emit(s, 1001ull, grp, "note.upsert", 1, two, strlen(two));
	(void)hc_store_emit(s, 1002ull, "", "note.upsert", 1, three, strlen(three));
	/* another phone's event, stamped between the two of the group */
	if(!signed_event(json, sizeof(json), identity_for(DEV_B), 1, stamp(h, 1000ull, 1),
		NULL, "note.upsert", 1, "{\"id\":\"" U(1, 4) "\",\"text\":\"other\"}")) {
		fail("signed_event", "other event did not fit");
	}
	hc_sync_event other[1] = { { json, strlen(json) } };
	expect(hc_store_apply(s, other, 1) == 1, "hc_store_apply", "the other phone's event was not kept");
	expect_row(s, "SELECT seq, hlc FROM event ORDER BY hlc, dev, seq",
		"1\t0000000003e80000\n1\t0000000003e80001\n2\t0000000003e90000\n3\t0000000003ea0000\n",
		"the total order");
	/* max_events is a hard capacity bound: a group larger than the page is
	 * cut, and out[max_events] is never written. */
	hc_sync_event small[1];
	hc_vc_init(&peer);
	n = hc_store_page(s, &peer, NULL, 1, 1000000u, small, &more);
	expect(n == 1 && more && strstr(small[0].json, U(1, 1)) != NULL,
		"hc_store_page", "a page past its capacity wrote out of bounds");
	/* a page of two takes the group's first event and the other phone's,
	 * then cuts the group at the capacity */
	hc_vc_init(&peer);
	n = hc_store_page(s, &peer, NULL, 2, 1000000u, page, &more);
	expect(n == 2 && more, "hc_store_page", "a page past max_events was not cut");
	if(n == 2) {
		expect(strstr(page[0].json, U(1, 1)) != NULL
			&& strstr(page[1].json, "\"seq\":1,\"hlc\":\"0000000003e80001\"") != NULL,
			"hc_store_page", "the hard bound did not keep the total order");
	}
	/* by bytes: a byte of room still carries the whole first group when the
	 * event capacity has room for it */
	hc_vc_init(&peer);
	n = hc_store_page(s, &peer, NULL, 16, 1u, page, &more);
	expect(n == 3 && more, "hc_store_page", "the byte budget cut the group");
	/* the rest: one event, and nothing more */
	hc_vc_init(&peer);
	(void)hc_vc_raise(&peer, DEV_B, 1);
	(void)hc_vc_raise(&peer, DEV_A, 2);
	n = hc_store_page(s, &peer, NULL, 16, 1000000u, page, &more);
	expect(n == 1 && !more, "hc_store_page", "the last event did not come alone");
	hc_store_close(s);
}

/* Every event is signed; an unknown device's event is refused until its
 * own signed device.upsert record enrolls its key. */
static void test_auth(void)
{
	hc_store *s = NULL;
	char err[256];
	hc_event_head head;
	hc_buf env;
	hc_sync_event ev;
	hc_store_stats st;
	char key_b[HC_IDENTITY_PK_TEXT];
	char envbuf[2048], payload[256], notepayload[256];

	if(!hc_store_open(&s, NULL, DEV_A, err, sizeof(err))) {
		fail("hc_store_open", err);
		return;
	}
	(void)snprintf(notepayload, sizeof(notepayload),
		"{\"id\":\"" U(0, 0) "\",\"text\":\"x\"}");
	/* an event from an unknown device is refused, not kept */
	if(!signed_event(envbuf, sizeof(envbuf), &ID_B, 1, "0000000000000010", NULL,
		"note.upsert", 1, notepayload)) {
		fail("signed_event", "auth event did not fit");
	}
	ev.json = envbuf;
	ev.len = strlen(envbuf);
	expect(hc_store_apply(s, &ev, 1) == 0, "hc_store_apply", "accepted an unknown device");
	hc_store_info(s, &st);
	expect(st.events == 0 && st.refused == 1, "hc_store_apply",
		"an unknown device's event was not refused");
	/* its own signed device.upsert record enrolls it */
	hc_identity_public_text(&ID_B, key_b);
	(void)snprintf(payload, sizeof(payload),
		"{\"id\":\"%s\",\"kind\":\"client\",\"public_key\":\"%s\"}", DEV_B, key_b);
	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", DEV_B);
	head.seq = 1;
	(void)snprintf(head.hlc, sizeof(head.hlc), "%s", "0000000000000001");
	(void)snprintf(head.type, sizeof(head.type), "%s", "device.upsert");
	head.version = 1;
	head.payload = payload;
	head.payload_len = strlen(payload);
	(void)hc_buf_init(&env, 512u);
	expect(hc_event_sign(&head, &ID_B) && hc_event_build(&env, &head), "device.upsert",
		"could not sign the self record");
	ev.json = env.data;
	ev.len = env.len;
	expect(hc_store_apply(s, &ev, 1) == 1, "device.upsert",
		"a self-signed device record was refused");
	hc_buf_free(&env);
	/* now its next event verifies under the enrolled key */
	expect(signed_event(envbuf, sizeof(envbuf), &ID_B, 2, "0000000000000002", NULL,
		"note.upsert", 1, notepayload), "signed_event", "second event did not fit");
	ev.json = envbuf;
	ev.len = strlen(envbuf);
	expect(hc_store_apply(s, &ev, 1) == 1, "hc_store_apply",
		"an event after self-enrollment was refused");
	hc_store_info(s, &st);
	expect(st.events == 2 && st.refused == 1, "hc_store_apply", "enrollment did not stick");
	/* a signed event whose payload was changed after signing is refused */
	expect(signed_event(envbuf, sizeof(envbuf), &ID_B, 3, "0000000000000003", NULL,
		"note.upsert", 1, notepayload), "signed_event", "tamper event did not fit");
	char *tamper = strstr(envbuf, "\"text\":\"x\"");
	expect(tamper != NULL, "signed_event", "the text field was not in the envelope");
	if(tamper != NULL) tamper[8] = 'y';
	ev.json = envbuf;
	ev.len = strlen(envbuf);
	expect(hc_store_apply(s, &ev, 1) == 0, "hc_store_apply", "accepted a tampered signature");
	hc_store_info(s, &st);
	expect(st.events == 2 && st.refused == 2, "hc_store_apply", "the tampered event was kept");
	hc_store_close(s);
}

static uint32_t rng_state = 0x12345678u;

static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

/* The scenario delivered shuffled, in batches of random size, every fifth
 * event followed by one sent twice. How many events their projection
 * refused on the way: a record before the event that completes it, which a
 * later event of the same record recomputes. */
static size_t deliver_shuffled(hc_store *s, const scn_t *sc)
{
	size_t *order = malloc(sc->n * sizeof(*order));
	hc_sync_event batch[24];
	size_t refused = 0;

	if(order == NULL) {
		return sc->n;
	}
	for(size_t i = 0; i < sc->n; i++) {
		order[i] = i;
	}
	for(size_t i = sc->n - 1u; i > 0; i--) {
		const size_t j = (size_t)(rng() % (uint32_t)(i + 1u));
		const size_t t = order[i];
		order[i] = order[j];
		order[j] = t;
	}
	size_t at = 0;
	while(at < sc->n) {
		const size_t want = 1u + (size_t)(rng() % 12u);
		size_t n = 0;
		while(n < want && at < sc->n && n < 23u) {
			batch[n++] = sc->ev[order[at++]];
			if(at > 0 && rng() % 5u == 0) {
				batch[n++] = sc->ev[order[rng() % (uint32_t)at]]; /* one sent twice */
			}
		}
		hc_store_stats before, after;
		hc_store_info(s, &before);
		(void)hc_store_apply(s, batch, n);
		hc_store_info(s, &after);
		refused += after.failed - before.failed;
	}
	free(order);
	return refused;
}

static void test_convergence(void)
{
	scn_t sc;
	hc_store *x = NULL, *y = NULL, *z = NULL;
	hc_store_stats st;
	char want[1024];

	if(!scenario(&sc)) {
		fail("scenario", "could not be written");
		return;
	}
	if(!open_store(&x, NULL, DEV_A) || !open_store(&y, NULL, DEV_A)
		|| !open_store(&z, NULL, DEV_A)) {
		fail("hc_store_open", "refused");
		scn_free(&sc);
		return;
	}
	(void)printf("convergence: %zu events of three phones\n", sc.n);
	for(size_t i = 0; i < sc.n; i++) { /* every event of the scenario must stand on its own */
		hc_arena ea;
		hc_event_head head;
		(void)hc_arena_init(&ea, 8u * 1024u, 1024u * 1024u);
		if(!hc_event_check(sc.ev[i].json, sc.ev[i].len, &ea, &head)) {
			char why[512];
			(void)snprintf(why, sizeof(why), "event %zu does not pass the check: %.300s", i,
				sc.ev[i].json);
			fail("scenario", why);
		}
		hc_arena_free(&ea);
	}

	/* in order, one message */
	const size_t kept = hc_store_apply(y, sc.ev, sc.n);
	hc_store_info(y, &st);
	(void)printf("convergence: kept %zu of %zu; events %zu, own %zu, unfolded %zu, refused %zu, failed %zu\n",
		kept, sc.n, st.events, st.own, st.unfolded, st.refused, st.failed);
	expect(kept == sc.n, "hc_store_apply", "not every event was new");
	expect(st.failed == 0 && st.refused == 0, "the fold in order", hc_store_error(y));
	expect(st.unfolded == 3, "hc_store_apply", "three events are stored and not folded");
	/* what the scenario must add up to */
	expect_row(y, "SELECT kind_id, lot_id, location_id, qty FROM stock_level ORDER BY 1, 2, 3",
		K0 "\t" T2 "\t" L2 "\t90\n"
		K1 "\t" T0 "\t" L1 "\t1450\n"
		K3 "\t\t" L1 "\t50\n"
		K3 "\t\t" L2 "\t350\n"
		K4 "\t" T1 "\t" L1 "\t3000\n", "the stock levels");
	expect_row(y, "SELECT base_unit, category_id, specs, pack_size, pack_unit, deleted_at FROM kind"
		" WHERE id = '" K0 "'",
		"g\t" G0 "\t\\N\t1000\tg\t\\N\n", "last writer wins per field");
	(void)snprintf(want, sizeof(want), K4 "\t%s\n" K5 "\t\\N\n", sc.k4_deleted);
	expect_row(y, "SELECT id, deleted_at FROM kind WHERE id IN ('" K4 "', '" K5 "') ORDER BY id",
		want, "a tombstone and a revival");
	expect_row(y, "SELECT id, status FROM purchase_order ORDER BY id",
		O0 "\tplaced\n" O1 "\trefunded\n", "the orders' statuses");
	expect_row(y, "SELECT order_id, transaction_id FROM order_payment ORDER BY 1, 2",
		O0 "\t" X0 "\n" O1 "\t" X1 "\n", "the order payments");
	expect_row(y, "SELECT id, serial, status, acquired_on, current_location_id, holder_person_id"
		" FROM unit", ITEM "\tSN-1\tlent\t2026-12-03\t" L1 "\t\\N\n", "the unit");
	expect_row(y, "SELECT id, kind_id, qty_initial, expires_on, opened_on, batch_code FROM lot"
		" ORDER BY id",
		T2 "\t" K0 "\t90\t2027-01-01\t\\N\tTJ\n"
		T0 "\t" K1 "\t2000\t2027-11-01\t2026-12-10\tB1\n"
		T1 "\t" K4 "\t3000\t2027-06-01\t\\N\t\\N\n", "the lots");
	expect_row(y, "SELECT entity, lang, text FROM translation ORDER BY 1, 2",
		"kind\tru\tМука\n", "a translation deleted, one kept");
	expect_row(y, "SELECT key, value FROM setting ORDER BY key",
		"default_currency\t\"RUB\"\nlanguages\t[\"ru\",\"en\"]\n", "the settings");
	(void)snprintf(want, sizeof(want), PROP "\t" DEV_B "\tapproved\t%s\tfine\n", sc.decided);
	expect_row(y, "SELECT id, author_device_id, status, decided_at, note FROM proposal", want,
		"the proposal");
	expect_row(y, "SELECT count(*) FROM kind_tag", "1\n", "the tag");
	expect_row(y, "SELECT parent_id FROM location WHERE id = '" L2 "'", L0 "\n", "location.move");

	/* one by one, backwards: the fold refuses what is incomplete on the way */
	for(size_t i = sc.n; i > 0; i--) {
		(void)hc_store_apply(z, &sc.ev[i - 1u], 1);
	}
	/* shuffled, partitioned, duplicated */
	const size_t refused = deliver_shuffled(x, &sc);
	hc_store_stats back;
	hc_store_info(z, &back);
	hc_store_info(x, &st);
	(void)printf("convergence: %zu event(s) were incomplete on the way in the shuffled store,"
		" %zu in the backwards one\n", refused, back.failed);
	expect(st.events == sc.n && st.unfolded == 3 && st.refused == 0, "hc_store_apply",
		"the shuffled store does not hold every event once");

	same_state(y, z, "delivered one by one, backwards");
	same_state(y, x, "delivered shuffled, partitioned and duplicated");
	/* and the fold of the whole log is the same fold */
	expect(hc_store_rebuild(y), "hc_store_rebuild", hc_store_error(y));
	expect(hc_store_rebuild(x), "hc_store_rebuild", hc_store_error(x));
	same_state(y, z, "after a rebuild");
	same_state(y, x, "after a rebuild of the shuffled store");
	hc_store_info(y, &st);
	expect(st.events == sc.n, "hc_store_rebuild", "a rebuild touched the log");

	hc_store_close(x);
	hc_store_close(y);
	hc_store_close(z);
	scn_free(&sc);
}

static bool emit_ev(hc_store *s, uint64_t ms, const char *type, const char *payload)
{
	return hc_store_emit(s, ms, "", type, 1, payload, strlen(payload));
}

/* Future-stamped events are refused against the local wall clock; this
 * device's own future-stamped events can be repaired after the clock is
 * corrected (same dev:seq and payload, fresh HLC and signature). */
static void test_skew(void)
{
	hc_store *s = NULL, *r = NULL, *t = NULL;
	hc_sync_event ev, page[4];
	hc_store_stats st;
	hc_vc none;
	char envbuf[4096], hi[HC_HLC_TEXT], ok[HC_HLC_TEXT];
	const char *payload = "{\"id\":\"" U(0, 0) "\",\"text\":\"future\","
		"\"entity\":null,\"entity_id\":null}";
	size_t count = 0, repaired = 0, n;
	bool more = false;

	if(!open_store(&s, NULL, DEV_A)) {
		return;
	}
	stamp(hi, MS + HC_CLOCK_SKEW_MS + 1ull, 0);
	expect(signed_event(envbuf, sizeof(envbuf), &ID_B, 1, hi, NULL,
		"note.upsert", 1, payload), "signed_event", "future event did not fit");
	ev.json = envbuf;
	ev.len = strlen(envbuf);
	expect(hc_store_apply_at(s, &ev, 1, MS) == 0, "hc_store_apply_at",
		"accepted an event from a clock too far ahead");
	hc_store_info(s, &st);
	expect(st.events == 0 && st.refused == 1, "hc_store_apply_at",
		"the future event was kept");
	stamp(ok, MS + HC_CLOCK_SKEW_MS, 0);
	expect(signed_event(envbuf, sizeof(envbuf), &ID_B, 1, ok, NULL,
		"note.upsert", 1, payload), "signed_event", "boundary event did not fit");
	ev.json = envbuf;
	ev.len = strlen(envbuf);
	expect(hc_store_apply_at(s, &ev, 1, MS) == 1, "hc_store_apply_at",
		"refused an event at the skew boundary");
	hc_store_close(s);

	if(!open_store(&r, NULL, DEV_A)) {
		return;
	}
	const char *p1 = "{\"id\":\"" U(0, 1) "\",\"text\":\"one\","
		"\"entity\":null,\"entity_id\":null}";
	const char *p2 = "{\"id\":\"" U(0, 2) "\",\"text\":\"two\","
		"\"entity\":null,\"entity_id\":null}";
	expect(emit_ev(r, MS + HC_CLOCK_SKEW_MS + 5000ull, "note.upsert", p1)
		&& emit_ev(r, MS + HC_CLOCK_SKEW_MS + 6000ull, "note.upsert", p2),
		"hc_store_emit", "future notes not written");
	expect(hc_store_future_events(r, MS, &count) && count == 2, "hc_store_future_events",
		"did not see the two future events");
	expect(hc_store_repair_future(r, MS, &repaired) && repaired == 2,
		"hc_store_repair_future", "did not repair the future events");
	expect(hc_store_future_events(r, MS, &count) && count == 0, "hc_store_repair_future",
		"future events remain after the repair");
	hc_store_info(r, &st);
	expect(st.events == 2 && st.own == 2 && st.failed == 0, "hc_store_repair_future",
		"the repair changed the log or failed the fold");
	if(!open_store(&t, NULL, DEV_B)) {
		hc_store_close(r);
		return;
	}
	hc_vc_init(&none);
	n = hc_store_page(r, &none, NULL, 4, 1000000u, page, &more);
	expect(n == 2 && !more && hc_store_apply_at(t, page, n, MS) == n,
		"hc_store_repair_future", "the repaired events do not verify at now");
	hc_store_close(r);
	hc_store_close(t);
}

/* A lot or unit follows its creator line through edits and tombstones;
 * an explicit lot.upsert/lot.delete is a lifecycle of its own. */
static void test_creators(void)
{
	hc_store *s = NULL;
	char line[512];
	const char *base = "SELECT CASE WHEN deleted_at IS NULL THEN 'active' ELSE 'deleted' END";

	if(!open_store(&s, NULL, DEV_A)) {
		return;
	}
	expect(emit_ev(s, MS + 100ull, "delivery.record",
		"{\"id\":\"" D0 "\",\"on\":\"2026-12-03\",\"inbox\":\"" L1 "\"}"),
		"delivery.record", "not written");
	(void)snprintf(line, sizeof(line),
		"{\"id\":\"" DL0 "\",\"delivery_id\":\"" D0 "\",\"kind_id\":\"" K1 "\","
		"\"qty\":100,\"lot\":{\"id\":\"" T0 "\",\"expires_on\":\"2027-01-01\"},"
		"\"unit\":{\"id\":\"" ITEM "\",\"serial\":\"S0\"}}");
	expect(emit_ev(s, MS + 200ull, "delivery_line.upsert", line),
		"delivery_line.upsert", "first line not written");
	char sql[256];
	(void)snprintf(sql, sizeof(sql), "%s FROM lot WHERE id = '" T0 "'", base);
	expect_row(s, sql, "active\n", "lot active");
	(void)snprintf(sql, sizeof(sql), "%s FROM unit WHERE id = '" ITEM "'", base);
	expect_row(s, sql, "active\n", "unit active");
	(void)snprintf(line, sizeof(line),
		"{\"id\":\"" DL0 "\",\"delivery_id\":\"" D0 "\",\"kind_id\":\"" K2 "\","
		"\"qty\":50,\"lot\":{\"id\":\"" T2 "\"},\"unit\":{\"id\":\"" U(2, 5) "\",\"serial\":\"S1\"}}");
	expect(emit_ev(s, MS + 300ull, "delivery_line.upsert", line),
		"delivery_line.upsert", "reassigned line not written");
	(void)snprintf(sql, sizeof(sql), "%s FROM lot WHERE id = '" T0 "'", base);
	expect_row(s, sql, "deleted\n", "old lot tombstoned on reassignment");
	(void)snprintf(sql, sizeof(sql), "%s FROM unit WHERE id = '" ITEM "'", base);
	expect_row(s, sql, "deleted\n", "old unit tombstoned on reassignment");
	(void)snprintf(sql, sizeof(sql), "%s FROM lot WHERE id = '" T2 "'", base);
	expect_row(s, sql, "active\n", "new lot active");
	expect(emit_ev(s, MS + 400ull, "delivery_line.delete", "{\"id\":\"" DL0 "\"}"),
		"delivery_line.delete", "line not deleted");
	(void)snprintf(sql, sizeof(sql), "%s FROM lot WHERE id = '" T2 "'", base);
	expect_row(s, sql, "deleted\n", "lot tombstoned with its line");
	(void)snprintf(sql, sizeof(sql), "%s FROM unit WHERE id = '" U(2, 5) "'", base);
	expect_row(s, sql, "deleted\n", "unit tombstoned with its line");
	(void)snprintf(line, sizeof(line),
		"{\"id\":\"" DL1 "\",\"delivery_id\":\"" D0 "\",\"kind_id\":\"" K2 "\","
		"\"qty\":1,\"unit\":{\"id\":\"" U(2, 5) "\",\"serial\":\"S2\"}}");
	expect(emit_ev(s, MS + 500ull, "delivery_line.upsert", line),
		"delivery_line.upsert", "reviving line not written");
	(void)snprintf(sql, sizeof(sql), "%s FROM unit WHERE id = '" U(2, 5) "'", base);
	expect_row(s, sql, "active\n", "unit revived by a later line");
	expect_row(s, "SELECT serial FROM unit WHERE id = '" U(2, 5) "'", "S2\n", "revived serial");
	expect(emit_ev(s, MS + 600ull, "lot.upsert",
		"{\"id\":\"" U(2, 6) "\",\"kind_id\":\"" K0 "\",\"qty_initial\":10,"
		"\"batch_code\":\"L1\"}"), "lot.upsert", "lot not written");
	(void)snprintf(sql, sizeof(sql), "%s FROM lot WHERE id = '" U(2, 6) "'", base);
	expect_row(s, sql, "active\n", "explicit lot active");
	expect(emit_ev(s, MS + 700ull, "lot.delete", "{\"id\":\"" U(2, 6) "\"}"),
		"lot.delete", "lot not deleted");
	expect_row(s, sql, "deleted\n", "explicit lot tombstoned");
	expect(emit_ev(s, MS + 800ull, "lot.upsert",
		"{\"id\":\"" U(2, 6) "\",\"kind_id\":\"" K0 "\",\"qty_initial\":20,"
		"\"batch_code\":null}"), "lot.upsert", "lot not revived");
	expect_row(s, sql, "active\n", "explicit lot revived");
	expect_row(s, "SELECT qty_initial, COALESCE(batch_code, '\\N') FROM lot"
		" WHERE id = '" U(2, 6) "'", "20\t\\N\n", "explicit lot fields");
	hc_store_close(s);
}

/* The statements seek through their indexes: a plan that scanned the log
 * would be the fold of a year taking minutes. */
static void test_plans(void)
{
	hc_store *s = NULL;
	char plan[8192];

	if(!open_store(&s, NULL, DEV_A)) {
		fail("hc_store_open", "refused");
		return;
	}
	(void)query(s, "EXPLAIN QUERY PLAN SELECT json_extract(s.payload, '$.specs') FROM event s"
		" WHERE s.type = 'kind.upsert' AND json_extract(s.payload, '$.id') = 'x'"
		" ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1", plan, sizeof(plan));
	expect(strstr(plan, "idx_event_key_id (type=? AND <expr>=?)") != NULL,
		"the record index, by the whole key", plan);
	/* As the fold's statements seek, over the carriers: the whole key, never
	 * the type alone — a scan of a type per field is the fold of a week
	 * taking a minute (the mock generator's week profile found it). */
	(void)query(s, "EXPLAIN QUERY PLAN SELECT v.qty FROM stock_level_v AS v", plan, sizeof(plan));
	expect(strstr(plan, "idx_event_stock_loc (type=? AND <expr>=? AND <expr>=? AND <expr>=?)")
		!= NULL, "the stock index, by the whole key", plan);
	(void)query(s, "EXPLAIN QUERY PLAN SELECT v.kind_id, v.opened_on FROM lot_v AS v", plan,
		sizeof(plan));
	expect(strstr(plan, "idx_event_lot_of_line (type=? AND <expr>=?)") != NULL
		&& strstr(plan, "idx_event_lot (type=? AND <expr>=?)") != NULL,
		"the lot indexes, by the whole key", plan);
	(void)query(s, "EXPLAIN QUERY PLAN SELECT t.id FROM lot_touch_v AS t"
		" WHERE t.dev = 'x' AND t.seq = 1", plan, sizeof(plan));
	expect(strstr(plan, "sqlite_autoindex_event_") != NULL, "the touch views seek by the event's key",
		plan);
	hc_store_close(s);
}

/* With a path: the file keeps its log across openings. */
static int test_file(const char *path)
{
	hc_store *s = NULL;
	char got[256], side[600];
	bool ok;

	(void)snprintf(side, sizeof(side), "%s-wal", path);
	(void)remove(side);
	(void)snprintf(side, sizeof(side), "%s-shm", path);
	(void)remove(side);
	(void)remove(path);
	if(!open_store(&s, path, DEV_A)) {
		(void)printf("FAIL open a file: %s\n", (s != NULL) ? hc_store_error(s) : "no store");
		return 1;
	}
	const char *first = "{\"id\":\"" U(0, 5) "\",\"text\":\"kept\",\"entity\":null,\"entity_id\":null}";
	const char *second = "{\"id\":\"" U(0, 6) "\",\"text\":\"again\",\"entity\":null,\"entity_id\":null}";
	(void)hc_store_emit(s, MS, "", "note.upsert", 1, first, strlen(first));
	hc_store_close(s);
	if(!open_store(&s, path, DEV_A)) {
		(void)printf("FAIL reopen: %s\n", (s != NULL) ? hc_store_error(s) : "no store");
		return 1;
	}
	ok = query(s, "SELECT count(*), max(seq) FROM event", got, sizeof(got))
		&& strcmp(got, "1\t1\n") == 0;
	ok = ok && query(s, "SELECT text FROM note", got, sizeof(got)) && strcmp(got, "kept\n") == 0;
	(void)hc_store_emit(s, MS + 5ull, "", "note.upsert", 1, second, strlen(second));
	hc_store_close(s);
	if(!open_store(&s, path, DEV_A)) {
		(void)printf("FAIL reopen twice\n");
		return 1;
	}
	char h0[HC_HLC_TEXT], h1[HC_HLC_TEXT], want[128];
	(void)snprintf(want, sizeof(want), "1\t%s\n2\t%s\n", stamp(h0, MS, 0), stamp(h1, MS + 5ull, 0));
	/* the clock is seeded from the log: the second event, written after a
	 * second opening, stamps after the first */
	ok = ok && query(s, "SELECT seq, hlc FROM event ORDER BY seq", got, sizeof(got))
		&& strcmp(got, want) == 0;
	hc_store_stats st;
	hc_store_info(s, &st);
	ok = ok && st.events == 2 && st.own == 2 && st.failed == 0;
	hc_store_close(s);
	if(!ok) {
		(void)printf("FAIL persistence: the file did not keep what was written\n");
		return 1;
	}
	(void)printf("store: a file keeps its log across three openings\n");
	return 0;
}

int main(int argc, char *argv[])
{
	init_identities();
	if(argc == 2) {
		return test_file(argv[1]);
	}
	test_open();
	test_own_events();
	test_records();
	test_stock();
	test_clock_and_pages();
	test_clock_ranges();
	test_groups();
	test_auth();
	test_convergence();
	test_skew();
	test_creators();
	test_plans();
	if(failures == 0) {
		(void)printf("store: schema, log, fold, clock, pages, convergence — all pass\n");
		return 0;
	}
	(void)printf("store: %d failure(s)\n", failures);
	return 1;
}
