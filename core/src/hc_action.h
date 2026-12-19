/* hc_action.h — the entry checks and event groups of the domain's common
 * actions (02 §6, §12; 13 §2). The core builds the payloads with the
 * generated codecs and emits them through the store, so the interface and
 * a future hub cannot drift apart; the checks here are the ones the state
 * can answer before a write (a count's kind, lot and place must exist). */
#ifndef HC_ACTION_H
#define HC_ACTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_store.h"

/* Record a stock count (02 §6.1): the kind and the location must exist and
 * not be deleted, and an optional lot must be a live lot of that kind. The
 * count is one group of one event, signed and folded like any other. err
 * (errsz bytes, or NULL not to know) says why when false. */
bool hc_action_count(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *loc, long long qty, const char *counted_on,
	char *err, size_t errsz);

/* Add or remove stock (02 §6.1): the references and the positive quantity
 * are checked as for a count, and reason is one of the event's reasons —
 * purchase, harvest, production, return, found for stock.in; consumed,
 * used, given, sold, lost, spoiled for stock.out. The change is one group
 * of one event, signed and folded like any other. */
bool hc_action_stock_in(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *loc, long long qty, const char *reason,
	char *err, size_t errsz);
bool hc_action_stock_out(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *loc, long long qty, const char *reason,
	char *err, size_t errsz);

/* Move stock between two live locations (02 §6.1, §6.3): the same checks,
 * both places must exist, and a move from a place to itself is refused. */
bool hc_action_move(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *from, const char *to, long long qty,
	char *err, size_t errsz);

#endif /* HC_ACTION_H */
