/* state_text.h — the state of a store as text: every state table, every
 * row, in the order of its key. It is what two replicas must hold the
 * same, and how a test sees where two of them differ. Included by the
 * tests that compare stores. */
#ifndef HC_TEST_STATE_TEXT_H
#define HC_TEST_STATE_TEXT_H

#include <stdio.h>
#include <string.h>

#include "hc_buf.h"
#include "hc_store.h"

static const struct {
	const char *table;
	const char *order; /* its key */
} STATE_TABLES[] = {
	{ "account", "id" }, { "app_user", "id" }, { "assumption", "id" }, { "category", "id" },
	{ "currency", "code" }, { "delivery", "id" }, { "delivery_line", "id" }, { "device", "id" },
	{ "extension_record", "id" }, { "fx_rate", "id" }, { "kind", "id" }, { "kind_alias", "id" },
	{ "kind_part", "kind_id, part_kind_id" }, { "kind_tag", "kind_id, tagset, tag" },
	{ "location", "id" }, { "lot", "id" }, { "measure_unit", "code" }, { "note", "id" },
	{ "order_line", "id" }, { "order_payment", "order_id, transaction_id" }, { "person", "id" },
	{ "proposal", "id" }, { "purchase_order", "id" }, { "recurring_rule", "id" },
	{ "scenario", "id" }, { "setting", "key" }, { "split", "id" },
	{ "stock_level", "kind_id, lot_id, location_id" }, { "supplier", "id" },
	{ "transaction", "id" }, { "transfer", "id" },
	{ "translation", "entity, entity_id, field, lang" }, { "unit", "id" }, { "wish_item", "id" },
};

/* Every state table, every row, in the order of its key. */
static bool state_text(hc_store *s, hc_buf *out)
{
	char sql[256];

	for(size_t i = 0; i < sizeof(STATE_TABLES) / sizeof(STATE_TABLES[0]); i++) {
		(void)snprintf(sql, sizeof(sql), "-- %s\nSELECT * FROM \"%s\" ORDER BY %s",
			STATE_TABLES[i].table, STATE_TABLES[i].table, STATE_TABLES[i].order);
		if(!hc_store_dump(s, sql, out)) {
			(void)printf("dump of %s failed: %s\n", STATE_TABLES[i].table, hc_store_error(s));
			return false;
		}
	}
	return true;
}

/* Where two texts part: the line both are on. */
static void first_difference(const char *x, size_t xn, const char *y, size_t yn,
	char *why, size_t cap)
{
	size_t at = 0, from;

	while(at < xn && at < yn && x[at] == y[at]) {
		at++;
	}
	from = at;
	while(from > 0 && x[from - 1u] != '\n') {
		from--;
	}
	(void)snprintf(why, cap, "they part at byte %zu of %zu and %zu:\n    %.160s\n    %.160s",
		at, xn, yn, x + from, (from < yn) ? y + from : "(shorter)");
}

/* The same state from both; when not, why says where they differ. */
static bool state_same(hc_store *a, hc_store *b, char *why, size_t cap)
{
	hc_buf x, y;
	bool same = false;

	(void)hc_buf_init(&x, 64u * 1024u);
	(void)hc_buf_init(&y, 64u * 1024u);
	if(state_text(a, &x) && state_text(b, &y)) {
		same = (x.len == y.len) && (memcmp(x.data, y.data, x.len) == 0);
		if(!same) {
			first_difference(x.data, x.len, y.data, y.len, why, cap);
		}
	}
	else {
		(void)snprintf(why, cap, "the state of a store could not be read");
	}
	hc_buf_free(&x);
	hc_buf_free(&y);
	return same;
}

#endif /* HC_TEST_STATE_TEXT_H */
