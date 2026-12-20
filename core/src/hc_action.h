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

/* One thing bought over the counter, paid and delivered in one group of
 * events (02 §7.2, 07 §2–3): the order, its line, the payment transaction
 * and two splits (expense and paying account, in the paying account's
 * currency), the delivery and its line, and the stock.in of a bulk or lot
 * kind into inbox. A lot kind gets a lot (optional batch_code and
 * expires_on); a unit kind gets one unit (optional serial; qty must be 1);
 * a lot+unit kind gets both. Optional fields may be NULL or empty. The
 * check fails before writing when an account is not live and open, has the
 * wrong type, or differs in currency; a supplier is named only if it is
 * live. err (errsz bytes, or NULL) says why when false. */
typedef struct {
	const char *kind;
	long long qty;
	long long unit_price_minor;
	const char *paying_account;
	const char *expense_account;
	const char *supplier;   /* optional */
	const char *inbox;      /* where the delivery lands */
	const char *on;         /* YYYY-MM-DD */
	const char *batch_code; /* optional, lot-tracked kinds */
	const char *expires_on; /* optional, lot-tracked kinds */
	const char *serial;     /* optional, unit-tracked kinds */
} hc_action_purchase_t;

bool hc_action_purchase(hc_store *s, uint64_t now_ms,
	const hc_action_purchase_t *p, char *err, size_t errsz);

/* A basket: several lines, one order, one payment transaction (paying
 * account to the in-transit account) and one delivery transaction (each
 * line's expense account from in-transit), and the stock received, all in
 * one group of events (07 §4). The per-line expense account is optional
 * and falls back to the basket's; batch/expiry only on a lot-tracked kind,
 * a serial only on a unit-tracked one (qty 1 per line, as for a single
 * purchase). */
#define HC_ACTION_BASKET_MAX 64u
typedef struct {
	const char *kind;
	long long qty;
	long long unit_price_minor;
	const char *expense_account; /* optional: the basket's */
	const char *batch_code;      /* optional */
	const char *expires_on;      /* optional */
	const char *serial;          /* optional */
} hc_action_basket_line_t;

typedef struct {
	const char *paying_account;
	const char *expense_account;
	const char *supplier; /* optional */
	const char *inbox;
	const char *on;       /* YYYY-MM-DD */
	const hc_action_basket_line_t *lines;
	size_t n_lines;
} hc_action_basket_t;

bool hc_action_basket(hc_store *s, uint64_t now_ms,
	const hc_action_basket_t *b, char *err, size_t errsz);

/* Orders paid before delivery (07 §2–3): create an open order with one or
 * more lines, pay it (money into the in-transit account; amount_minor 0
 * pays what is still unpaid), deliver all outstanding lines or one line
 * and a quantity (one delivery with stock, lots/units and the expense from
 * in-transit), or cancel it. */
typedef struct {
	const char *kind;
	long long qty;
	long long unit_price_minor;
	const char *expense_account;
} hc_action_order_line_in_t;

typedef struct {
	const char *on;
	const char *supplier; /* optional */
	const char *currency;
	const hc_action_order_line_in_t *lines;
	size_t n_lines;
} hc_action_order_create_t;

bool hc_action_order_create(hc_store *s, uint64_t now_ms,
	const hc_action_order_create_t *o, char *order_id, size_t order_id_cap,
	char *err, size_t errsz);
bool hc_action_order_line_add(hc_store *s, uint64_t now_ms,
	const char *order_id, const hc_action_order_line_in_t *line, char *err,
	size_t errsz);
bool hc_action_order_pay(hc_store *s, uint64_t now_ms, const char *order_id,
	const char *paying_account, long long amount_minor, const char *on,
	char *err, size_t errsz);
typedef struct {
	const char *order_line_id; /* NULL or empty: all outstanding lines */
	long long qty;             /* 0: all remaining of the line */
	const char *on;
	const char *inbox;
	const char *batch_code; /* optional */
	const char *expires_on; /* optional */
	const char *serial;     /* optional */
} hc_action_deliver_t;

bool hc_action_order_deliver(hc_store *s, uint64_t now_ms,
	const char *order_id, const hc_action_deliver_t *d, char *err,
	size_t errsz);
bool hc_action_order_cancel(hc_store *s, uint64_t now_ms,
	const char *order_id, char *err, size_t errsz);

/* Start a lot's opened shelf life (02 §6.1) and move a durable unit to a
 * live location (02 §4.2): the optional holder must be a live person and
 * the optional status one of the unit states; both emit one signed event. */
bool hc_action_lot_open(hc_store *s, uint64_t now_ms, const char *lot,
	const char *on, char *err, size_t errsz);
bool hc_action_unit_move(hc_store *s, uint64_t now_ms, const char *unit,
	const char *to, const char *holder, const char *status,
	char *err, size_t errsz);

/* Wish list (02 §7.3): add a wanted item (a live kind, a positive quantity,
 * an optional needed_by date) or change an existing wish's status. Each
 * emits one signed wish.update; absent optional fields are left alone. */
bool hc_action_wish_add(hc_store *s, uint64_t now_ms, const char *kind,
	long long qty, const char *needed_by, char *err, size_t errsz);
bool hc_action_wish_status(hc_store *s, uint64_t now_ms, const char *id,
	const char *status, char *err, size_t errsz);

/* Convert stock (02 §6.1): one group of a lot.upsert per lot-tracked output
 * (the lot id the transform names) and one stock.transform event. Inputs
 * and outputs are limited to HC_ACTION_TRANSFORM_MAX entries; every kind
 * must be bulk or lot tracked, every location and optional input lot live,
 * quantities positive, and batch/expiry only on a lot-tracked output. */
#define HC_ACTION_TRANSFORM_MAX 16u
typedef struct {
	const char *kind;
	const char *lot; /* optional */
	const char *loc;
	long long qty;
} hc_action_transform_in_t;

typedef struct {
	const char *kind;
	const char *loc;
	long long qty;
	const char *batch_code; /* optional */
	const char *expires_on; /* optional */
} hc_action_transform_out_t;

bool hc_action_transform(hc_store *s, uint64_t now_ms,
	const hc_action_transform_in_t *inputs, size_t n_inputs,
	const hc_action_transform_out_t *outputs, size_t n_outputs,
	char *err, size_t errsz);

/* Record a user's decision on a conflict (D54): one of the choices of
 * conflict.resolve — recount, keep, wait, fresh_identity, discard, review.
 * The conflict must be open or waiting. The decision is one signed event
 * of this device; the app carries out what the choice means. */
bool hc_action_conflict_resolve(hc_store *s, uint64_t now_ms,
	const char *conflict, const char *choice, const char *note,
	char *err, size_t errsz);

/* Ledger: record an exchange rate (micro units of quote per one base;
 * source is provider or "manual"), and transfer between two accounts at
 * the rate of the transfer date — a same-currency transfer is one
 * transaction; a cross-currency one links two transactions through the
 * per-currency equity clearing accounts, with rate_micro 0 taking the
 * stored rate or another value recording a manual rate first. */
bool hc_action_fx_rate_set(hc_store *s, uint64_t now_ms, const char *on,
	const char *base, const char *quote, long long rate_micro,
	const char *source, const char *note, char *err, size_t errsz);
bool hc_action_transfer(hc_store *s, uint64_t now_ms, const char *on,
	const char *from_account, const char *to_account, long long amount_minor,
	long long rate_micro, const char *note, char *err, size_t errsz);

/* Merge duplicate kinds (02 §3.1): survivor stays, merged ids become
 * redirects in the projection; aliases/names and stock of merged kinds
 * find the survivor. */
bool hc_action_kind_merge(hc_store *s, uint64_t now_ms, const char *survivor,
	const char *const *merged, size_t n, char *err, size_t errsz);

/* The place tree is bounded: a place at any level is 1, its child 2, and
 * no chain may pass 12 levels (02 §5.1). */
#define HC_LOCATION_MAX_DEPTH 12u

/* Catalog and space setup typed on the phone: create a kind (a live base
 * unit and tracking; a name in lang) or a location (the code checked by
 * 02 §5.1 and unique even among deleted rows; type and environment of the
 * enums; optional parent and name). Environment belongs to enclosing
 * places (site, building, room, vehicle); furniture and equipment inherit
 * it, and a container only sets it when it is a cool or freezer container
 * (cold, freezer). The new id is written to id_out. */
bool hc_action_kind_add(hc_store *s, uint64_t now_ms, const char *base_unit,
	const char *tracking, const char *name, const char *lang,
	char *id_out, size_t id_cap, char *err, size_t errsz);
bool hc_action_location_add(hc_store *s, uint64_t now_ms, const char *parent,
	const char *code, const char *type, const char *environment, bool is_inbox,
	const char *name, const char *lang, char *id_out, size_t id_cap,
	char *err, size_t errsz);

/* Move a place under another one (02 §5.1): the subtree follows, stock
 * and units keep their places. Both places must be live; a place cannot be
 * moved into itself or its own subtree, and the resulting tree may not
 * pass HC_LOCATION_MAX_DEPTH levels. */
bool hc_action_location_move(hc_store *s, uint64_t now_ms, const char *location,
	const char *to, char *err, size_t errsz);

/* Installation setup typed on the phone: add or update a currency (code
 * three uppercase letters, exponent 0..6; preferred records it as the
 * default currency), a measure unit (a base unit of a kind), or an account
 * (asset or expense, named in lang, in an existing currency). */
bool hc_action_currency_add(hc_store *s, uint64_t now_ms, const char *code,
	long long exponent, bool preferred, char *err, size_t errsz);
bool hc_action_measure_unit_add(hc_store *s, uint64_t now_ms, const char *code,
	const char *dimension, long long factor, char *err, size_t errsz);
bool hc_action_account_add(hc_store *s, uint64_t now_ms, const char *name,
	const char *type, const char *currency, const char *lang, char *id_out,
	size_t id_cap, char *err, size_t errsz);

#endif /* HC_ACTION_H */
