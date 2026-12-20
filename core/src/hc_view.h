/* hc_view.h — the read side the interface's lists are built from (09 §4,
 * 14 §6): the folded state as localized rows, in pages.
 *
 * A view is a query over the state tables, not a new projection. Names come
 * from the translation table with the fallback chain of 09 §4 — the
 * caller's locales in order, then English, then any translation, then the
 * record's own key. A kind's on-hand figure is the sum of its stock levels,
 * plus the units of a kind tracked as units; the places count is what
 * distinct locations hold some of it. Rows are paged so a phone can hold a
 * catalog of thousands without one query putting all of it on a screen.
 *
 * The rows and their strings live in the caller's arena until it is freed;
 * a store shared between threads is the caller's to lock around the call.
 */
#ifndef HC_VIEW_H
#define HC_VIEW_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_arena.h"
#include "hc_store.h"

#define HC_VIEW_LANGS_MAX 8u
#define HC_VIEW_PAGE_MAX 256u

typedef struct {
	const char *langs[HC_VIEW_LANGS_MAX]; /* the caller's locales, best first */
	size_t n_langs;
	size_t offset;
	size_t limit; /* 0, or more than HC_VIEW_PAGE_MAX: HC_VIEW_PAGE_MAX */
} hc_view_query;

/* Live currencies in code order, for pickers. */
typedef struct {
	const char *code;
	long long exponent;
} hc_view_currency;

bool hc_view_currencies(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_currency **rows, size_t *n, size_t *total);

typedef struct {
	const char *id;
	const char *name;      /* the translation chosen, or the id when none */
	const char *name_lang; /* the language of name; empty when none existed */
	const char *base_unit;
	const char *tracking;
	long long on_hand;     /* stock levels summed; units for a unit-tracked kind */
	size_t places;         /* distinct locations holding some of it */
	const char *place_name; /* localized name of one place holding it, or its code */
} hc_view_kind;

typedef struct {
	const char *id;
	const char *code;
	const char *name;
	const char *name_lang;
	const char *parent_id; /* empty when root */
	const char *type;
	const char *environment; /* own environment, empty when inherited */
	bool is_inbox;
} hc_view_location;

/* A live, open account with its localized name, minor-unit exponent and
 * current balance (the sum of its splits, positive increasing the account). */
typedef struct {
	const char *id;
	const char *name;
	const char *name_lang;
	const char *type;
	const char *currency;
	long long exponent;
	long long balance_minor;
} hc_view_account;

/* An order, newest first: its supplier's localized name when it names one,
 * its currency exponent, the totals of its live lines (ordered and
 * received) and how many lines it has. */
typedef struct {
	const char *id;
	const char *on;
	const char *status;
	const char *currency;
	long long exponent;
	const char *supplier_id;
	const char *supplier_name;
	const char *supplier_name_lang;
	long long total_minor;
	long long received_minor;
	size_t lines;
} hc_view_order;

/* One live line of an order: its kind's localized name, ordered and
 * received quantities, unit price and currency. */
typedef struct {
	const char *id;
	const char *kind_id;
	const char *kind_name;
	const char *kind_name_lang;
	const char *currency;
	long long exponent;
	const char *base_unit;
	long long qty;
	long long received_qty;
	long long unit_price_minor;
} hc_view_order_line;

/* A wish item with its kind's localized name: active first (wanted,
 * ordered, received, cancelled), then needed-by date and id. */
typedef struct {
	const char *id;
	const char *kind_id;
	const char *kind_name;
	const char *kind_name_lang;
	long long qty;
	const char *base_unit;
	const char *status;
	const char *needed_by; /* empty when none */
	const char *source;    /* empty when none */
} hc_view_wish;

/* One transaction, newest first: its payee's localized supplier name when
 * it names one, its origin, and the positive total of its splits. */
typedef struct {
	const char *id;
	const char *on;
	const char *currency;
	const char *payee_id;
	const char *payee_name;
	const char *payee_name_lang;
	const char *origin;
	long long exponent;
	long long amount_minor;
} hc_view_transaction;

/* One place a kind is: a stock level (lot_id set for a lot key, empty for
 * bulk) or a live unit (unit_id set, qty 1). Unplaced units have an empty
 * location id and code. */
typedef struct {
	const char *lot_id;       /* empty unless a lot key */
	const char *unit_id;      /* empty unless a unit row */
	const char *location_id;  /* empty when a unit has no place */
	const char *location_code;
	const char *location_name;
	const char *location_name_lang;
	const char *lot_batch;
	const char *lot_expires_on;
	const char *unit_serial;
	const char *unit_status;
	long long qty;            /* the level, or 1 for a unit */
} hc_view_stock_row;

/* A page of the live kinds, in the catalog's time order, and how many live
 * kinds there are in all. */
bool hc_view_kinds(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_kind **rows, size_t *n, size_t *total);

/* A page of the live storage locations, in code order, and the total. */
bool hc_view_locations(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_location **rows, size_t *n, size_t *total);

/* Where a kind is: a page of its non-zero stock levels and its live units,
 * in location code order, then lot and unit id, and the total rows. */
bool hc_view_stock(hc_store *s, const hc_view_query *q, const char *kind_id,
	hc_arena *a, const hc_view_stock_row **rows, size_t *n, size_t *total);

/* Live, open accounts in pages ordered by the localized name, then id. */
bool hc_view_accounts(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_account **rows, size_t *n, size_t *total);

/* Find a live, open account by id or by its name in any language, ignoring
 * case for ASCII and Cyrillic; the strings live in a. */
bool hc_view_find_account(hc_store *s, const hc_view_query *q, hc_arena *a,
	const char *text, hc_view_account *out);

/* The first live inbox location by code, into id (a buffer of cap bytes). */
bool hc_view_inbox(hc_store *s, char *id, size_t cap);

/* A page of transactions, newest first (business date, then id), and the
 * total. */
bool hc_view_transactions(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_transaction **rows, size_t *n, size_t *total);

/* The wish list in pages: wanted first, then ordered, received, cancelled;
 * each group ordered by needed-by date (none last) and id. */
bool hc_view_wishes(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_wish **rows, size_t *n, size_t *total);

/* Orders in pages, newest first (business date, then id). */
bool hc_view_orders(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_order **rows, size_t *n, size_t *total);
bool hc_view_order_lines(hc_store *s, const hc_view_query *q,
	const char *order_id, hc_arena *a, const hc_view_order_line **rows,
	size_t *n, size_t *total);

/* Money overview (04 §2.5): available and locked (in-transit) balances per
 * currency, the totals converted to the preferred currency at the rates on
 * or before today (rate_on is the latest rate date used, empty when no
 * conversion was needed), and the open orders' count and oldest age. */
#define HC_VIEW_CURRENCIES_MAX 8u

typedef struct {
	const char *currency;
	long long exponent;
	long long available_minor;
	long long locked_minor;
} hc_view_currency_balance;

typedef struct {
	const char *preferred_currency;
	long long preferred_exponent;
	long long available_preferred_minor;
	long long locked_preferred_minor;
	bool rates_complete;
	const char *rate_on;
	hc_view_currency_balance balances[HC_VIEW_CURRENCIES_MAX];
	size_t n_balances;
	size_t open_orders;
	const char *oldest_order_on; /* empty when none */
	long long oldest_order_days;
	long long flag_days;
	size_t flagged_orders;
} hc_view_money_summary;

bool hc_view_money_overview(hc_store *s, const hc_view_query *q,
	const char *today, const char *preferred, hc_arena *a,
	hc_view_money_summary *out);
bool hc_view_preferred_currency(hc_store *s, char *out, size_t cap);
/* Days from from to to (YYYY-MM-DD); -1 on a bad date. */
long long hc_view_days_between(const char *from, const char *to);

/* Conflicts needing a user's decision (D54): open and waiting ones, oldest
 * first; detail is the JSON the core recorded (kind, devices, fields). */
typedef struct {
	const char *id;
	const char *kind;
	const char *detail;
	const char *state;
	const char *choice;
	const char *note;
	const char *created_hlc;
	const char *resolved_hlc;
} hc_view_conflict;

bool hc_view_conflicts(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_conflict **rows, size_t *n, size_t *total);

/* Kind suggestions while typing (02 §3.1, 10 §5): live kinds ranked by
 * their names and aliases in every language — exact, prefix, substring,
 * then a bounded edit distance; a merged old kind is skipped and its names
 * find the survivor. Up to q->limit rows (capped at HC_VIEW_PAGE_MAX). */
typedef struct {
	const char *id;
	const char *name;
	const char *name_lang;
	const char *base_unit;
	int score;
} hc_view_kind_suggestion;

bool hc_view_suggest_kinds(hc_store *s, const hc_view_query *q, hc_arena *a,
	const char *text, const hc_view_kind_suggestion **rows, size_t *n,
	size_t *total);

/* Find a live kind whose name in any language, or whose alias, equals text,
 * ignoring case for ASCII and Cyrillic; the caller's locales break ties
 * between equal names. Ids end up NUL-terminated in id. */
bool hc_view_find_kind(hc_store *s, const hc_view_query *q, const char *text,
	char *id, size_t cap);
/* The same lookup, also returning the kind's base unit (a buffer of
 * unit_cap bytes, empty when lookup failed). */
bool hc_view_find_kind_unit(hc_store *s, const hc_view_query *q,
	const char *text, char *id, size_t cap,
	char *unit, size_t unit_cap);

/* Find a live location by its code (preferred) or its name in any language,
 * ignoring case alike. */
bool hc_view_find_location(hc_store *s, const char *text, char *id, size_t cap);

/* Find a live lot of kind_id by its id or its batch code, or a live unit of
 * kind_id by its id or serial, ignoring case for ASCII and Cyrillic. */
bool hc_view_find_lot(hc_store *s, const char *kind_id, const char *text,
	char *id, size_t cap);
bool hc_view_find_unit(hc_store *s, const char *kind_id, const char *text,
	char *id, size_t cap);

#endif /* HC_VIEW_H */
