/* test_roundtrip.c — every generated codec, round-tripped.
 *
 * For each event type: decode the sample, encode it, decode that, encode
 * again — the two encodings must be byte-identical (the deterministic key
 * order is what makes two replicas' bundles comparable). Then the negative
 * table: payloads a codec must reject whole, never half-apply (06 §16).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_codec.h"
#include "hc_events.h"

#define U  "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1c70"
#define U2 "0194d5a2-e1b8-7d10-a3f4-2a6b8e4d1c71"
#define U3 "0194d5a2-e1b8-7d10-b5c6-2a6b8e4d1c72"
#define U4 "0194d5a2-e1b8-7d10-8d7e-2a6b8e4d1c73"

static const struct {
	const char *type;
	const char *sample;
} CASES[] = {
	{"account.upsert",
		"{\"id\":\"" U "\",\"type\":\"asset\",\"currency\":\"RUB\","
		"\"parent_id\":null,\"closed_on\":null}"},
	{"account.delete", "{\"id\":\"" U "\"}"},
	{"app_user.upsert",
		"{\"id\":\"" U "\",\"role\":\"member\",\"person_id\":null,"
		"\"locales\":[\"ru\"],\"preferred_currency\":null,"
		"\"time_zone\":null}"},
	{"app_user.delete", "{\"id\":\"" U "\"}"},
	{"assumption.upsert",
		"{\"id\":\"" U "\",\"key\":\"generator-burn-rate\","
		"\"value_low_micro\":1800000,\"value_high_micro\":1800000,"
		"\"unit\":\"l/h\",\"source\":\"measured\","
		"\"confidence\":\"measured\",\"valid_from\":null,"
		"\"valid_to\":null}"},
	{"assumption.delete", "{\"id\":\"" U "\"}"},
	{"category.upsert",
		"{\"id\":\"" U "\",\"parent_id\":null,\"spec_schema\":null,"
		"\"position\":0}"},
	{"category.delete", "{\"id\":\"" U "\"}"},
	{"currency.upsert", "{\"code\":\"RUB\",\"exponent\":2}"},
	{"currency.delete", "{\"code\":\"RUB\"}"},
	{"delivery_line.upsert",
		"{\"id\":\"" U "\",\"delivery_id\":\"" U2 "\","
		"\"kind_id\":\"" U3 "\",\"qty\":500,\"order_line_id\":null,"
		"\"lot\":{\"id\":\"" U4 "\",\"produced_on\":\"2026-12-01\","
		"\"expires_on\":\"2027-06-01\",\"batch_code\":\"B123\","
		"\"unit_cost_minor\":250,\"currency\":\"RUB\"}}"},
	{"delivery_line.delete", "{\"id\":\"" U "\"}"},
	{"delivery.record",
		"{\"id\":\"" U "\",\"on\":\"2026-12-17\",\"inbox\":\"" U2 "\"}"},
	{"device.upsert",
		"{\"id\":\"" U "\",\"kind\":\"client\","
		"\"public_key\":\"ed25519:abcdef\",\"user_id\":null,"
		"\"name\":null,\"last_seq\":null,\"revoked_at\":null}"},
	{"device.delete", "{\"id\":\"" U "\"}"},
	{"extension_record.upsert",
		"{\"id\":\"" U "\",\"payload\":{\"answer\":42},"
		"\"module\":null,\"type\":null}"},
	{"extension_record.delete", "{\"id\":\"" U "\"}"},
	{"fx_rate.upsert",
		"{\"id\":\"" U "\",\"on\":\"2026-12-17\",\"base_currency\":\"USD\","
		"\"quote_currency\":\"RUB\",\"rate_micro\":82500000,"
		"\"source\":\"manual\",\"note\":null}"},
	{"fx_rate.delete", "{\"id\":\"" U "\"}"},
	{"kind.upsert",
		"{\"id\":\"" U "\",\"base_unit\":\"g\",\"tracking\":\"lot\","
		"\"category_id\":null,\"specs\":null,\"pack_size\":null,"
		"\"pack_unit\":null,\"shelf_life_unopened_days\":null,"
		"\"shelf_life_opened_days\":null,\"storage_class\":null,"
		"\"reorder\":null}"},
	{"kind.delete", "{\"id\":\"" U "\"}"},
	{"kind_alias.upsert",
		"{\"id\":\"" U "\",\"kind_id\":\"" U2 "\",\"scheme\":\"gtin\","
		"\"value\":\"4600000000000\"}"},
	{"kind_alias.delete", "{\"id\":\"" U "\"}"},
	{"kind_part.upsert",
		"{\"kind_id\":\"" U "\",\"part_kind_id\":\"" U2 "\","
		"\"role\":\"consumes\"}"},
	{"kind_part.delete",
		"{\"kind_id\":\"" U "\",\"part_kind_id\":\"" U2 "\"}"},
	{"kind_tag.upsert",
		"{\"kind_id\":\"" U "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}"},
	{"kind_tag.delete",
		"{\"kind_id\":\"" U "\",\"tagset\":\"allergen\",\"tag\":\"gluten\"}"},
	{"kind.merge",
		"{\"survivor\":\"" U "\",\"merged\":[\"" U2 "\",\"" U3 "\"]}"},
	{"location.upsert",
		"{\"id\":\"" U "\",\"code\":\"W1-A-01\",\"type\":\"building\","
		"\"parent_id\":null,\"environment\":null,\"is_inbox\":false,"
		"\"position\":0}"},
	{"location.delete", "{\"id\":\"" U "\"}"},
	{"location.move",
		"{\"location\":\"" U "\",\"to\":\"" U2 "\"}"},
	{"lot.open",
		"{\"lot\":\"" U "\",\"on\":\"2026-12-15\"}"},
	{"lot.upsert",
		"{\"id\":\"" U "\",\"kind_id\":\"" U2 "\",\"qty_initial\":1000,"
		"\"produced_on\":null,\"expires_on\":\"2027-01-01\","
		"\"batch_code\":\"B1\",\"unit_cost_minor\":10,\"currency\":\"RUB\"}"},
	{"lot.delete", "{\"id\":\"" U "\"}"},
	{"measure_unit.upsert",
		"{\"code\":\"g\",\"dimension\":\"mass\",\"factor\":1}"},
	{"measure_unit.delete", "{\"code\":\"g\"}"},
	{"note.upsert",
		"{\"id\":\"" U "\",\"text\":\"a note\",\"entity\":null,"
		"\"entity_id\":null}"},
	{"note.delete", "{\"id\":\"" U "\"}"},
	{"order.cancel", "{\"id\":\"" U "\"}"},
	{"order.create",
		"{\"id\":\"" U "\",\"on\":\"2026-12-17\",\"status\":\"placed\","
		"\"currency\":\"RUB\",\"supplier\":\"" U2 "\",\"origin\":null}"},
	{"order.update", "{\"id\":\"" U "\",\"status\":\"received\"}"},
	{"order_line.upsert",
		"{\"id\":\"" U "\",\"order_id\":\"" U2 "\",\"kind_id\":\"" U3 "\","
		"\"qty\":10,\"unit_price_minor\":9900,\"currency\":\"RUB\","
		"\"expense_account_id\":null,\"received_qty\":null}"},
	{"order_line.delete", "{\"id\":\"" U "\"}"},
	{"order_payment.upsert",
		"{\"order_id\":\"" U "\",\"transaction_id\":\"" U2 "\"}"},
	{"order_payment.delete",
		"{\"order_id\":\"" U "\",\"transaction_id\":\"" U2 "\"}"},
	{"person.upsert",
		"{\"id\":\"" U "\",\"born_on\":null,\"sex\":null,\"height_cm\":null,"
		"\"weight_g\":null,\"activity_level\":null,\"diet_tags\":[],"
		"\"allergens\":[],\"intolerances\":[],\"dislikes\":[]}"},
	{"person.delete", "{\"id\":\"" U "\"}"},
	{"rule.create",
		"{\"id\":\"" U "\",\"template\":{\"payee\":\"ISP\","
		"\"amount_minor\":150000},\"frequency\":\"monthly\","
		"\"next_on\":\"2027-01-05\",\"indexation_ppm\":80000}"},
	{"rule.delete", "{\"id\":\"" U "\"}"},
	{"rule.update", "{\"id\":\"" U "\",\"indexation_ppm\":90000}"},
	{"proposal.create",
		"{\"id\":\"" U "\",\"kind\":\"setup\",\"title\":null,\"note\":null,"
		"\"items\":[{\"op\":\"location.upsert\",\"payload\":{"
		"\"id\":\"" U2 "\",\"code\":\"W1-A-01\",\"type\":\"building\"}}]}"},
	{"proposal.decide",
		"{\"id\":\"" U "\",\"decision\":\"approve\",\"note\":null}"},
	{"conflict.resolve",
		"{\"conflict\":\"" U "\",\"choice\":\"recount\",\"note\":null}"},
	{"scenario.upsert",
		"{\"id\":\"" U "\",\"overrides\":{\"inflation_ppm\":80000}}"},
	{"scenario.delete", "{\"id\":\"" U "\"}"},
	{"setting.upsert",
		"{\"key\":\"time-zone\",\"value\":\"Europe/Berlin\"}"},
	{"setting.delete", "{\"key\":\"time-zone\"}"},
	{"split.upsert",
		"{\"id\":\"" U "\",\"transaction_id\":\"" U2 "\","
		"\"account_id\":\"" U3 "\",\"amount_minor\":-9900,"
		"\"person_id\":null,\"kind_id\":null,\"location_id\":null}"},
	{"split.delete", "{\"id\":\"" U "\"}"},
	{"stock.count",
		"{\"kind\":\"" U "\",\"loc\":\"" U2 "\",\"qty\":950,"
		"\"counted_on\":\"2026-12-14\"}"},
	{"stock.in",
		"{\"kind\":\"" U "\",\"loc\":\"" U2 "\",\"qty\":1000,"
		"\"reason\":\"purchase\",\"ref\":\"" U3 "\"}"},
	{"stock.move",
		"{\"kind\":\"" U "\",\"from\":\"" U2 "\",\"to\":\"" U3 "\","
		"\"qty\":100}"},
	{"stock.out",
		"{\"kind\":\"" U "\",\"loc\":\"" U2 "\",\"qty\":250,"
		"\"reason\":\"consumed\"}"},
	{"stock.transform",
		"{\"inputs\":[{\"kind\":\"" U "\",\"loc\":\"" U2 "\","
		"\"qty\":10000}],\"outputs\":[{\"kind\":\"" U3 "\","
		"\"loc\":\"" U2 "\",\"qty\":7500,\"lot\":\"" U4 "\"}]}"},
	{"supplier.upsert", "{\"id\":\"" U "\"}"},
	{"supplier.delete", "{\"id\":\"" U "\"}"},
	{"translation.upsert",
		"{\"entity\":\"kind\",\"entity_id\":\"" U "\",\"field\":\"name\","
		"\"lang\":\"ru\",\"text\":\"Мука пшеничная, высший сорт\"}"},
	{"translation.delete",
		"{\"entity\":\"kind\",\"entity_id\":\"" U "\",\"field\":\"name\","
		"\"lang\":\"ru\"}"},
	{"transfer.post",
		"{\"id\":\"" U "\",\"on\":\"2026-12-17\",\"from_account\":\"" U2 "\","
		"\"from_amount_minor\":10000,\"to_account\":\"" U3 "\","
		"\"to_amount_minor\":82500,\"fx_rate_id\":\"" U4 "\","
		"\"note\":null}"},
	{"txn.post",
		"{\"id\":\"" U "\",\"on\":\"2026-12-17\",\"currency\":\"RUB\","
		"\"payee\":\"shop\"}"},
	{"unit.move",
		"{\"unit\":\"" U "\",\"to\":\"" U2 "\",\"holder\":\"" U3 "\","
		"\"status\":\"ok\"}"},
	{"wish.update",
		"{\"id\":\"" U "\",\"kind_id\":\"" U2 "\",\"qty\":1,"
		"\"status\":\"wanted\",\"needed_by\":\"2027-01-10\","
		"\"source\":\"manual\",\"order_line_id\":null}"},
};

/* Payloads that must be rejected, and the reason class each exercises. */
static const struct {
	const char *type;
	const char *sample;
} NEGATIVES[] = {
	/* a required key missing */
	{"stock.in",
		"{\"kind\":\"" U "\",\"qty\":1,\"reason\":\"purchase\"}"},
	/* an enum value outside the vocabulary */
	{"stock.in",
		"{\"kind\":\"" U "\",\"loc\":\"" U2 "\",\"qty\":1,"
		"\"reason\":\"stolen\"}"},
	/* an unknown key: strict decode (06 §5.5, versions extend) */
	{"stock.count",
		"{\"kind\":\"" U "\",\"loc\":\"" U2 "\",\"qty\":1,"
		"\"counted_on\":\"2026-12-14\",\"extra\":1}"},
	/* a malformed uuid7 (version nibble) */
	{"kind.merge",
		"{\"survivor\":\"0194d5a2-e1b8-5d10-9f3c-2a6b8e4d1c70\","
		"\"merged\":[]}"},
	/* a malformed date */
	{"fx_rate.upsert",
		"{\"id\":\"" U "\",\"on\":\"2026-13-40\",\"base_currency\":\"USD\","
		"\"quote_currency\":\"RUB\",\"rate_micro\":1,\"source\":\"x\"}"},
	/* null where the field is not nullable */
	{"stock.in",
		"{\"kind\":\"" U "\",\"loc\":\"" U2 "\",\"qty\":1,"
		"\"reason\":null}"},
	/* an integer below its bound */
	{"stock.move",
		"{\"kind\":\"" U "\",\"from\":\"" U2 "\",\"to\":\"" U3 "\","
		"\"qty\":-1}"},
	/* a string where a string-typed enum was declared */
	{"device.upsert",
		"{\"id\":\"" U "\",\"kind\":1,\"public_key\":\"k\"}"},
	/* a malformed language tag */
	{"translation.upsert",
		"{\"entity\":\"kind\",\"entity_id\":\"" U "\",\"field\":\"name\","
		"\"lang\":\" toolongsubtag\",\"text\":\"x\"}"},
	/* a wrong type inside a nested object */
	{"delivery_line.upsert",
		"{\"id\":\"" U "\",\"delivery_id\":\"" U2 "\","
		"\"kind_id\":\"" U3 "\",\"qty\":1,"
		"\"lot\":{\"id\":7}}"},
	/* unknown key inside a nested object */
	{"delivery_line.upsert",
		"{\"id\":\"" U "\",\"delivery_id\":\"" U2 "\","
		"\"kind_id\":\"" U3 "\",\"qty\":1,"
		"\"lot\":{\"id\":\"" U4 "\",\"nope\":1}}"},
};

static int failures;

static void fail(const char *what, const char *detail)
{
	failures++;
	(void)printf("FAIL: %s (%s)\n", what, detail);
}

static bool decode_encode(const hc_codec_t * c, hc_arena * a,
	const char *json, size_t len, hc_buf * out)
{
	void *ev = NULL;
	if(!hc_ev_decode(c, a, json, len, &ev)) {
		return false;
	}
	return hc_ev_encode(c, out, ev);
}

static void test_case(const hc_codec_t * c, const char *sample)
{
	hc_arena a;
	hc_buf first, second;

	hc_arena_init(&a, 8u * 1024u, 512u * 1024u);
	if(!hc_buf_init(&first, 512) || !hc_buf_init(&second, 512)) {
		fail(c->type, "out of memory");
		goto done;
	}

	if(!decode_encode(c, &a, sample, strlen(sample), &first)) {
		fail(c->type, "the sample did not decode and encode");
		goto done;
	}
	if(!decode_encode(c, &a, first.data, first.len, &second)) {
		fail(c->type, "the encoding did not decode again");
		goto done;
	}
	if(first.len != second.len
		|| memcmp(first.data, second.data, first.len) != 0) {
		fail(c->type, "encode(decode(encode)) is not byte-identical");
		goto done;
	}
done:
	hc_buf_free(&first);
	hc_buf_free(&second);
	hc_arena_free(&a);
}

int main(void)
{
	/* Every generated codec is present in the dispatch and round-trips. */
	if(HC_EV_CODEC_COUNT != (int)(sizeof(CASES) / sizeof(CASES[0]))) {
		(void)printf("FAIL: %d codecs but %d samples — the case table"
			" is out of date\n", HC_EV_CODEC_COUNT,
			(int)(sizeof(CASES) / sizeof(CASES[0])));
		return 1;
	}
	for(size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
		const hc_codec_t *c = hc_ev_find(CASES[i].type, 1);
		if(c == NULL) {
			fail(CASES[i].type, "not in the dispatch");
			continue;
		}
		test_case(c, CASES[i].sample);
	}
	/* Version 2 of a type does not exist yet. */
	if(hc_ev_find("stock.in", 2) != NULL) {
		fail("hc_ev_find", "version 2 answered");
	}
	if(hc_ev_find("no.such.type", 1) != NULL) {
		fail("hc_ev_find", "unknown type answered");
	}
	for(size_t i = 0; i < sizeof(NEGATIVES) / sizeof(NEGATIVES[0]); i++) {
		const hc_codec_t *c = hc_ev_find(NEGATIVES[i].type, 1);
		if(c == NULL) {
			fail(NEGATIVES[i].type, "not in the dispatch");
			continue;
		}
		hc_arena a;
		void *ev = NULL;
		hc_arena_init(&a, 8u * 1024u, 512u * 1024u);
		if(hc_ev_decode(c, &a, NEGATIVES[i].sample,
			strlen(NEGATIVES[i].sample), &ev)) {
			fail(NEGATIVES[i].type, "accepted a payload it must reject");
		}
		hc_arena_free(&a);
	}
	/* Truncated and non-object payloads are refused everywhere. */
	for(size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
		const hc_codec_t *c = hc_ev_find(CASES[i].type, 1);
		if(c == NULL) {
			continue;
		}
		hc_arena a;
		void *ev = NULL;
		hc_arena_init(&a, 8u * 1024u, 512u * 1024u);
		if(hc_ev_decode(c, &a, "[1,2,3]", 6u, &ev)) {
			fail(c->type, "accepted an array payload");
		}
		if(hc_ev_decode(c, &a, CASES[i].sample,
			strlen(CASES[i].sample) - 1u, &ev)) {
			fail(c->type, "accepted a truncated payload");
		}
		hc_arena_free(&a);
	}
	if(failures == 0) {
		(void)printf("round-trip: %d codecs, %d negatives — all pass\n",
			HC_EV_CODEC_COUNT,
			(int)(sizeof(NEGATIVES) / sizeof(NEGATIVES[0])));
		return 0;
	}
	(void)printf("round-trip: %d failure(s)\n", failures);
	return 1;
}
