/* hc_action.c — see hc_action.h. */

#include "hc_action.h"

#include <assert.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hc_buf.h"
#include "hc_events.h"
#include "hc_id.h"
#include "hc_money.h"
#include "hc_valid.h"

static void set_err(char *err, size_t cap, const char *fmt, ...)
{
	if(err == NULL || cap == 0u) {
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	(void)vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

static bool count_row(void *v, hc_stmt *st)
{
	long long *n = v;

	*n = hc_stmt_int(st, 0);
	return true;
}

static bool row_exists(hc_store *s, const char *sql, const char *const *args,
	size_t n_args)
{
	long long n = 0;

	return hc_store_read(s, sql, args, n_args, count_row, &n) && n > 0;
}

static bool check_kind(hc_store *s, const char *kind, char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT count(*) FROM kind WHERE id = ?1 AND deleted_at IS NULL";
	const char *args[1] = { kind };

	if(!row_exists(s, SQL, args, 1u)) {
		set_err(err, errsz, "the kind is not in the catalog");
		return false;
	}
	return true;
}

static bool check_location(hc_store *s, const char *loc, char *err,
	size_t errsz)
{
	static const char SQL[] =
		"SELECT count(*) FROM location WHERE id = ?1 AND deleted_at IS NULL";
	const char *args[1] = { loc };

	if(!row_exists(s, SQL, args, 1u)) {
		set_err(err, errsz, "the location is not in the list");
		return false;
	}
	return true;
}

static bool location_depth(hc_store *s, const char *id, unsigned *depth_out,
	char *err, size_t errsz)
{
	static const char SQL[] =
		"WITH RECURSIVE up(id, parent_id, depth) AS ("
		" SELECT id, parent_id, 1 FROM location"
		"  WHERE id = ?1 AND deleted_at IS NULL"
		" UNION ALL"
		" SELECT l.id, l.parent_id, up.depth + 1 FROM location l"
		"  JOIN up ON l.id = up.parent_id"
		"  WHERE l.deleted_at IS NULL AND up.depth < 64)"
		" SELECT COALESCE(MAX(depth), 0) FROM up";
	const char *args[1] = { id };
	long long n = 0;

	if(!hc_store_read(s, SQL, args, 1u, count_row, &n)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	if(n <= 0) {
		set_err(err, errsz, "the location is not in the list");
		return false;
	}
	if(n >= 64) {
		set_err(err, errsz, "the place tree has a loop or is too deep");
		return false;
	}
	*depth_out = (unsigned)n;
	return true;
}

static bool location_subtree_height(hc_store *s, const char *id,
	unsigned *height_out, char *err, size_t errsz)
{
	static const char SQL[] =
		"WITH RECURSIVE sub(id, depth) AS ("
		" SELECT id, 1 FROM location"
		"  WHERE id = ?1 AND deleted_at IS NULL"
		" UNION ALL"
		" SELECT l.id, sub.depth + 1 FROM location l"
		"  JOIN sub ON l.parent_id = sub.id"
		"  WHERE l.deleted_at IS NULL AND sub.depth < 64)"
		" SELECT COALESCE(MAX(depth), 0) FROM sub";
	const char *args[1] = { id };
	long long n = 0;

	if(!hc_store_read(s, SQL, args, 1u, count_row, &n)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	if(n <= 0) {
		set_err(err, errsz, "the location is not in the list");
		return false;
	}
	if(n >= 64) {
		set_err(err, errsz, "the place tree has a loop or is too deep");
		return false;
	}
	*height_out = (unsigned)n;
	return true;
}

static bool location_is_inside(hc_store *s, const char *place,
	const char *ancestor, bool *inside, char *err, size_t errsz)
{
	static const char SQL[] =
		"WITH RECURSIVE up(id, parent_id, depth) AS ("
		" SELECT id, parent_id, 1 FROM location"
		"  WHERE id = ?1 AND deleted_at IS NULL"
		" UNION ALL"
		" SELECT l.id, l.parent_id, up.depth + 1 FROM location l"
		"  JOIN up ON l.id = up.parent_id"
		"  WHERE l.deleted_at IS NULL AND up.depth < 64)"
		" SELECT count(*) FROM up WHERE id = ?2";
	const char *args[2] = { place, ancestor };
	long long n = 0;

	if(!hc_store_read(s, SQL, args, 2u, count_row, &n)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	*inside = (n > 0);
	return true;
}

static bool location_env_allowed(const char *type, const char *env)
{
	if(env == NULL) {
		return true;
	}
	if(strcmp(type, "furniture") == 0 || strcmp(type, "equipment") == 0) {
		return false;
	}
	if(strcmp(type, "container") == 0) {
		return strcmp(env, "cold") == 0 || strcmp(env, "freezer") == 0;
	}
	return true;
}

static bool check_lot(hc_store *s, const char *kind, const char *lot,
	char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT count(*) FROM lot"
		" WHERE id = ?1 AND kind_id = ?2 AND deleted_at IS NULL";

	if(lot == NULL || lot[0] == '\0') {
		return true;
	}
	const char *args[2] = { lot, kind };
	if(!row_exists(s, SQL, args, 2u)) {
		set_err(err, errsz, "the lot is not a live lot of that kind");
		return false;
	}
	return true;
}

static bool check_refs(hc_store *s, const char *kind, const char *lot,
	const char *loc, char *err, size_t errsz)
{
	if(!check_kind(s, kind, err, errsz)) {
		return false;
	}
	if(!check_location(s, loc, err, errsz)) {
		return false;
	}
	return check_lot(s, kind, lot, err, errsz);
}

static bool reason_ok(const char *reason, const char *const *allowed, size_t n)
{
	for(size_t i = 0; i < n; i++) {
		if(strcmp(reason, allowed[i]) == 0) {
			return true;
		}
	}
	return false;
}

static bool emit_in_group(hc_store *s, uint64_t now_ms, const char *grp,
	const char *type, hc_buf *pay, char *err, size_t errsz)
{
	if(!hc_store_emit(s, now_ms, grp, type, 1, pay->data, pay->len)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	return true;
}

static bool emit_group(hc_store *s, uint64_t now_ms, const char *type,
	hc_buf *pay, char *err, size_t errsz)
{
	char grp[HC_ID_TEXT];

	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		return false;
	}
	return emit_in_group(s, now_ms, grp, type, pay, err, errsz);
}

bool hc_action_count(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *loc, long long qty, const char *counted_on,
	char *err, size_t errsz)
{
	assert(s != NULL);
	assert(kind != NULL);
	assert(loc != NULL);
	assert(counted_on != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(qty < 0) {
		set_err(err, errsz, "the count cannot be negative");
		return false;
	}
	if(!check_refs(s, kind, lot, loc, err, errsz)) {
		return false;
	}
	hc_ev_stock_count_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.kind = kind;
	ev.lot = (lot != NULL && lot[0] != '\0') ? lot : NULL;
	ev.loc = loc;
	ev.qty = qty;
	ev.counted_on = counted_on;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_count(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the count payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "stock.count", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_stock_in(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *loc, long long qty, const char *reason,
	char *err, size_t errsz)
{
	static const char *const REASONS[] = {
		"purchase", "harvest", "production", "return", "found"
	};
	assert(s != NULL);
	assert(kind != NULL);
	assert(loc != NULL);
	assert(reason != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(qty <= 0) {
		set_err(err, errsz, "the quantity must be positive");
		return false;
	}
	if(!reason_ok(reason, REASONS, sizeof(REASONS) / sizeof(REASONS[0]))) {
		set_err(err, errsz, "the reason is not a stock.in reason");
		return false;
	}
	if(!check_refs(s, kind, lot, loc, err, errsz)) {
		return false;
	}
	hc_ev_stock_in_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.kind = kind;
	ev.lot = (lot != NULL && lot[0] != '\0') ? lot : NULL;
	ev.loc = loc;
	ev.qty = qty;
	ev.reason = reason;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_in(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the stock.in payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "stock.in", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_stock_out(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *loc, long long qty, const char *reason,
	char *err, size_t errsz)
{
	static const char *const REASONS[] = {
		"consumed", "used", "given", "sold", "lost", "spoiled"
	};
	assert(s != NULL);
	assert(kind != NULL);
	assert(loc != NULL);
	assert(reason != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(qty <= 0) {
		set_err(err, errsz, "the quantity must be positive");
		return false;
	}
	if(!reason_ok(reason, REASONS, sizeof(REASONS) / sizeof(REASONS[0]))) {
		set_err(err, errsz, "the reason is not a stock.out reason");
		return false;
	}
	if(!check_refs(s, kind, lot, loc, err, errsz)) {
		return false;
	}
	hc_ev_stock_out_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.kind = kind;
	ev.lot = (lot != NULL && lot[0] != '\0') ? lot : NULL;
	ev.loc = loc;
	ev.qty = qty;
	ev.reason = reason;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_out(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the stock.out payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "stock.out", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_move(hc_store *s, uint64_t now_ms, const char *kind,
	const char *lot, const char *from, const char *to, long long qty,
	char *err, size_t errsz)
{
	assert(s != NULL);
	assert(kind != NULL);
	assert(from != NULL);
	assert(to != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(qty <= 0) {
		set_err(err, errsz, "the quantity must be positive");
		return false;
	}
	if(strcmp(from, to) == 0) {
		set_err(err, errsz, "the two locations are the same");
		return false;
	}
	if(!check_refs(s, kind, lot, from, err, errsz)) {
		return false;
	}
	if(!check_location(s, to, err, errsz)) {
		return false;
	}
	hc_ev_stock_move_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.kind = kind;
	ev.lot = (lot != NULL && lot[0] != '\0') ? lot : NULL;
	ev.from = from;
	ev.to = to;
	ev.qty = qty;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_move(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the stock.move payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "stock.move", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

/* ─────────────────────────── a purchase ─────────────────────────── */

static const char *optional(const char *text)
{
	return (text != NULL && text[0] != '\0') ? text : NULL;
}

static bool copy_field(char *dst, size_t cap, const char *src)
{
	const size_t len = strlen(src);

	if(len + 1u > cap) {
		return false;
	}
	memcpy(dst, src, len + 1u);
	return true;
}

typedef struct {
	char value[64];
	bool found;
} one_text;

static bool one_text_row(void *v, hc_stmt *st)
{
	one_text *c = v;
	const char *text = hc_stmt_text(st, 0);

	if(text != NULL && copy_field(c->value, sizeof(c->value), text)) {
		c->found = true;
	}
	return true;
}

static bool read_one_text(hc_store *s, const char *sql, const char *arg,
	char out[64])
{
	one_text c;
	const char *args[1] = { arg };

	memset(&c, 0, sizeof(c));
	if(!hc_store_read(s, sql, args, 1, one_text_row, &c) || !c.found) {
		return false;
	}
	memcpy(out, c.value, sizeof(c.value));
	return true;
}

static bool check_kind_tracking(hc_store *s, const char *kind, char tracking[64],
	char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT tracking FROM kind WHERE id = ?1 AND deleted_at IS NULL";

	if(!read_one_text(s, SQL, kind, tracking)) {
		set_err(err, errsz, "the kind is not in the catalog");
		return false;
	}
	return true;
}

typedef struct {
	char type[32];
	char currency[64];
	bool found;
} account_info;

static bool account_info_row(void *v, hc_stmt *st)
{
	account_info *c = v;
	const char *type = hc_stmt_text(st, 0);
	const char *currency = hc_stmt_text(st, 1);

	if(type != NULL && currency != NULL
		&& copy_field(c->type, sizeof(c->type), type)
		&& copy_field(c->currency, sizeof(c->currency), currency)) {
		c->found = true;
	}
	return true;
}

static bool check_purchase_account(hc_store *s, const char *id, bool expense,
	char currency[64], char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT type, currency FROM account"
		" WHERE id = ?1 AND deleted_at IS NULL AND closed_on IS NULL";
	account_info info;
	const char *args[1] = { id };

	memset(&info, 0, sizeof(info));
	if(!hc_store_read(s, SQL, args, 1, account_info_row, &info) || !info.found) {
		set_err(err, errsz, "the %s account is not live and open",
			expense ? "expense" : "paying");
		return false;
	}
	if(expense && strcmp(info.type, "expense") != 0) {
		set_err(err, errsz, "the expense account is not an expense account");
		return false;
	}
	if(!expense && strcmp(info.type, "asset") != 0
		&& strcmp(info.type, "liability") != 0) {
		set_err(err, errsz, "the paying account is not an asset or liability account");
		return false;
	}
	memcpy(currency, info.currency, sizeof(info.currency));
	return true;
}

static bool find_transit_account(hc_store *s, const char *currency,
	char out[HC_ID_TEXT], char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT id FROM account"
		" WHERE type = 'in_transit' AND currency = ?1"
		"   AND deleted_at IS NULL AND closed_on IS NULL ORDER BY id";
	one_text c;
	const char *args[1] = { currency };

	memset(&c, 0, sizeof(c));
	if(!hc_store_read(s, SQL, args, 1, one_text_row, &c) || !c.found) {
		set_err(err, errsz, "there is no in-transit account for the currency");
		return false;
	}
	if(!copy_field(out, HC_ID_TEXT, c.value)) {
		set_err(err, errsz, "there is no in-transit account for the currency");
		return false;
	}
	return true;
}

static bool check_supplier(hc_store *s, const char *supplier, char *err,
	size_t errsz)
{
	static const char SQL[] =
		"SELECT count(*) FROM supplier WHERE id = ?1 AND deleted_at IS NULL";
	const char *args[1] = { supplier };

	if(supplier == NULL) {
		return true;
	}
	if(!row_exists(s, SQL, args, 1u)) {
		set_err(err, errsz, "the supplier is not in the list");
		return false;
	}
	return true;
}

/* ─────────────────────────── a sale: single item or basket ─────────────────────────── */

#define SALE_MAX_LINES HC_ACTION_BASKET_MAX

typedef struct {
	const char *kind;
	long long qty;
	long long unit_price_minor;
	const char *expense_account;
	const char *batch_code;
	const char *expires_on;
	const char *serial;
	bool lot_tracked;
	bool unit_tracked;
	char tracking[64];
	char line_id[HC_ID_TEXT];
	char dline_id[HC_ID_TEXT];
	char lot_id[HC_ID_TEXT];
	char unit_id[HC_ID_TEXT];
	char split_exp[HC_ID_TEXT];
	char split_dexp[HC_ID_TEXT];
	long long line_total;
} sale_line_t;

typedef struct {
	hc_store *s;
	uint64_t now_ms;
	const char *on;
	const char *supplier;
	const char *inbox;
	const char *paying;
	sale_line_t lines[SALE_MAX_LINES];
	size_t n_lines;
	char currency[64];
	char transit[HC_ID_TEXT];
	char grp[HC_ID_TEXT];
	char order_id[HC_ID_TEXT];
	char pay_txn[HC_ID_TEXT];
	char del_txn[HC_ID_TEXT];
	char delivery_id[HC_ID_TEXT];
	char split_pay[HC_ID_TEXT];
	char split_tr_pay[HC_ID_TEXT];
	char split_tr_del[HC_ID_TEXT];
	long long total;
} sale_ctx_t;

static bool ev_order_create(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *on, const char *supplier, const char *status,
	const char *currency, char *err, size_t errsz)
{
	hc_ev_order_create_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.on = on;
	ev.supplier = supplier;
	ev.status = status;
	ev.currency = currency;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_create(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "order.create", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the order.create payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_order_update_status(hc_store *s, uint64_t now_ms,
	const char *grp, const char *id, const char *status, char *err, size_t errsz)
{
	hc_ev_order_update_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.status = status;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_update(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "order.update", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the order.update payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_order_line(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *order_id, const char *kind, long long qty,
	long long price, const char *currency, const char *expense,
	bool received, long long received_qty, char *err, size_t errsz)
{
	hc_ev_order_line_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.order_id = order_id;
	ev.kind_id = kind;
	ev.qty = qty;
	ev.unit_price_minor = price;
	ev.currency = currency;
	ev.expense_account_id = expense;
	ev.has_expense_account_id = true;
	ev.received_qty = received_qty;
	ev.has_received_qty = true;
	ev.null_received_qty = !received;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_line_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "order_line.upsert", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the order_line.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_txn(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *on, const char *currency, const char *payee,
	const char *origin, char *err, size_t errsz)
{
	hc_ev_txn_post_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.on = on;
	ev.currency = currency;
	ev.payee = payee;
	ev.has_payee = (payee != NULL);
	ev.null_payee = (payee == NULL);
	ev.origin = origin;
	ev.has_origin = true;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_txn_post(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "txn.post", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the txn.post payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_split(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *txn, const char *account, long long amount,
	const char *kind, const char *loc, char *err, size_t errsz)
{
	hc_ev_split_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.transaction_id = txn;
	ev.account_id = account;
	ev.amount_minor = amount;
	ev.kind_id = kind;
	ev.has_kind_id = true;
	ev.null_kind_id = (kind == NULL);
	ev.location_id = loc;
	ev.has_location_id = true;
	ev.null_location_id = (loc == NULL);
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_split_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "split.upsert", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the split.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_order_payment(hc_store *s, uint64_t now_ms, const char *grp,
	const char *order_id, const char *txn, char *err, size_t errsz)
{
	hc_ev_order_payment_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.order_id = order_id;
	ev.transaction_id = txn;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_payment_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "order_payment.upsert", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the order_payment.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_delivery(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *on, const char *order, const char *inbox,
	char *err, size_t errsz)
{
	hc_ev_delivery_record_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.on = on;
	ev.order = order;
	ev.inbox = inbox;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_delivery_record(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "delivery.record", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the delivery.record payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_delivery_line(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *delivery, const char *order_line,
	const char *kind, long long qty, const char *lot_id, const char *batch,
	const char *expires, long long cost, const char *currency,
	const char *unit_id, const char *serial, const char *home, char *err,
	size_t errsz)
{
	hc_ev_delivery_line_upsert_t ev;
	hc_ev_delivery_line_upsert_lot_t lot;
	hc_ev_delivery_line_upsert_unit_t unit;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	memset(&lot, 0, sizeof(lot));
	memset(&unit, 0, sizeof(unit));
	ev.id = id;
	ev.delivery_id = delivery;
	ev.order_line_id = order_line;
	ev.has_order_line_id = (order_line != NULL);
	ev.null_order_line_id = (order_line == NULL);
	ev.kind_id = kind;
	ev.qty = qty;
	if(lot_id != NULL) {
		lot.id = lot_id;
		lot.expires_on = optional(expires);
		lot.batch_code = optional(batch);
		lot.unit_cost_minor = cost;
		lot.has_unit_cost_minor = true;
		lot.currency = currency;
		ev.lot = &lot;
	}
	if(unit_id != NULL) {
		unit.id = unit_id;
		unit.serial = optional(serial);
		unit.price_minor = cost;
		unit.has_price_minor = true;
		unit.currency = currency;
		unit.home_location_id = optional(home);
		ev.unit = &unit;
	}
	if(!hc_buf_init(&pay, 512u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_delivery_line_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "delivery_line.upsert", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the delivery_line.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_stock_in_purchase(hc_store *s, uint64_t now_ms, const char *grp,
	const char *kind, const char *lot, const char *loc, long long qty,
	const char *ref, char *err, size_t errsz)
{
	hc_ev_stock_in_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.kind = kind;
	ev.lot = (lot != NULL && lot[0] != '\0') ? lot : NULL;
	ev.loc = loc;
	ev.qty = qty;
	ev.reason = "purchase";
	ev.ref = ref;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_in(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "stock.in", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the stock.in payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool sale_validate_line(sale_ctx_t *c, sale_line_t *l, char *err,
	size_t errsz)
{
	const hc_store *s = c->s;

	if(l->qty <= 0) {
		set_err(err, errsz, "the quantity must be positive");
		return false;
	}
	if(l->unit_price_minor < 0) {
		set_err(err, errsz, "the price cannot be negative");
		return false;
	}
	if(l->unit_price_minor > 0
		&& l->qty > LLONG_MAX / l->unit_price_minor) {
		set_err(err, errsz, "the total is too large");
		return false;
	}
	l->line_total = l->qty * l->unit_price_minor;
	if(c->total > LLONG_MAX - l->line_total) {
		set_err(err, errsz, "the total is too large");
		return false;
	}
	c->total += l->line_total;
	if(!check_kind_tracking((hc_store *)s, l->kind, l->tracking, err, errsz)) {
		return false;
	}
	const bool lot = strcmp(l->tracking, "lot") == 0;
	const bool unit = strcmp(l->tracking, "unit") == 0;
	const bool both = strcmp(l->tracking, "lot+unit") == 0;
	if(strcmp(l->tracking, "bulk") != 0 && !lot && !unit && !both) {
		set_err(err, errsz, "the kind's tracking is not known");
		return false;
	}
	l->lot_tracked = lot || both;
	l->unit_tracked = unit || both;
	if(!l->lot_tracked && (l->batch_code != NULL || l->expires_on != NULL)) {
		set_err(err, errsz, "the kind is not tracked by lot");
		return false;
	}
	if(!l->unit_tracked && l->serial != NULL) {
		set_err(err, errsz, "the kind is not tracked by unit");
		return false;
	}
	if(l->unit_tracked && l->qty != 1) {
		set_err(err, errsz, "a unit-tracked kind takes one unit at a time");
		return false;
	}
	if(l->expires_on != NULL && !hc_valid_date(l->expires_on)) {
		set_err(err, errsz, "the expiry date is not a valid date");
		return false;
	}
	char expcur[64];
	if(!check_purchase_account((hc_store *)s, l->expense_account, true, expcur,
		err, errsz)) {
		return false;
	}
	if(strcmp(expcur, c->currency) != 0) {
		set_err(err, errsz, "the accounts are in different currencies");
		return false;
	}
	return true;
}

static bool sale_validate(sale_ctx_t *c, char *err, size_t errsz)
{
	if(c->n_lines == 0) {
		set_err(err, errsz, "a sale needs at least one line");
		return false;
	}
	if(!hc_valid_date(c->on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(!check_location(c->s, c->inbox, err, errsz)) {
		return false;
	}
	if(!check_purchase_account(c->s, c->paying, false, c->currency, err, errsz)) {
		return false;
	}
	if(!find_transit_account(c->s, c->currency, c->transit, err, errsz)) {
		return false;
	}
	if(!check_supplier(c->s, c->supplier, err, errsz)) {
		return false;
	}
	for(size_t i = 0; i < c->n_lines; i++) {
		if(!sale_validate_line(c, &c->lines[i], err, errsz)) {
			return false;
		}
	}
	return true;
}

static bool sale_ids(sale_ctx_t *c, char *err, size_t errsz)
{
	const size_t n = 8u + 4u * c->n_lines;

	for(size_t i = 0; i < n; i++) {
		char id[HC_ID_TEXT];
		if(!hc_id_uuid7(c->now_ms, id)) {
			set_err(err, errsz, "cannot make ids");
			return false;
		}
		if(i == 0) memcpy(c->grp, id, sizeof(id));
		else if(i == 1) memcpy(c->order_id, id, sizeof(id));
		else if(i == 2) memcpy(c->pay_txn, id, sizeof(id));
		else if(i == 3) memcpy(c->del_txn, id, sizeof(id));
		else if(i == 4) memcpy(c->delivery_id, id, sizeof(id));
		else if(i == 5) memcpy(c->split_pay, id, sizeof(id));
		else if(i == 6) memcpy(c->split_tr_pay, id, sizeof(id));
		else if(i == 7) memcpy(c->split_tr_del, id, sizeof(id));
		else {
			const size_t line_i = (i - 8u) / 4u;
			const size_t which = (i - 8u) % 4u;
			sale_line_t *l = &c->lines[line_i];
			if(which == 0) memcpy(l->line_id, id, sizeof(id));
			else if(which == 1) memcpy(l->dline_id, id, sizeof(id));
			else if(which == 2) memcpy(l->split_exp, id, sizeof(id));
			else memcpy(l->split_dexp, id, sizeof(id));
		}
	}
	for(size_t i = 0; i < c->n_lines; i++) {
		sale_line_t *l = &c->lines[i];
		if(l->lot_tracked && !hc_id_uuid7(c->now_ms, l->lot_id)) {
			set_err(err, errsz, "cannot make ids");
			return false;
		}
		if(l->unit_tracked && !hc_id_uuid7(c->now_ms, l->unit_id)) {
			set_err(err, errsz, "cannot make ids");
			return false;
		}
	}
	return true;
}

static bool sale_emit_core(sale_ctx_t *c, char *err, size_t errsz)
{
	hc_store *s = c->s;
	const uint64_t ms = c->now_ms;

	if(!ev_order_create(s, ms, c->grp, c->order_id, c->on, c->supplier,
		"delivered", c->currency, err, errsz)) {
		return false;
	}
	for(size_t i = 0; i < c->n_lines; i++) {
		sale_line_t *l = &c->lines[i];
		if(!ev_order_line(s, ms, c->grp, l->line_id, c->order_id, l->kind,
			l->qty, l->unit_price_minor, c->currency, l->expense_account,
			true, l->qty, err, errsz)) {
			return false;
		}
	}
	if(!ev_txn(s, ms, c->grp, c->pay_txn, c->on, c->currency, c->supplier,
		"order", err, errsz)
		|| !ev_split(s, ms, c->grp, c->split_tr_pay, c->pay_txn, c->transit,
			c->total, NULL, NULL, err, errsz)
		|| !ev_split(s, ms, c->grp, c->split_pay, c->pay_txn, c->paying,
			-c->total, NULL, NULL, err, errsz)
		|| !ev_order_payment(s, ms, c->grp, c->order_id, c->pay_txn, err,
			errsz)) {
		return false;
	}
	return true;
}

static bool sale_emit_delivery(sale_ctx_t *c, char *err, size_t errsz)
{
	hc_store *s = c->s;
	const uint64_t ms = c->now_ms;

	if(!ev_delivery(s, ms, c->grp, c->delivery_id, c->on, c->order_id, c->inbox,
		err, errsz)
		|| !ev_txn(s, ms, c->grp, c->del_txn, c->on, c->currency, c->supplier,
			"delivery", err, errsz)) {
		return false;
	}
	for(size_t i = 0; i < c->n_lines; i++) {
		sale_line_t *l = &c->lines[i];
		if(!ev_delivery_line(s, ms, c->grp, l->dline_id, c->delivery_id,
			l->line_id, l->kind, l->qty, l->lot_tracked ? l->lot_id : NULL,
			l->batch_code, l->expires_on, l->unit_price_minor, c->currency,
			l->unit_tracked ? l->unit_id : NULL, l->serial,
			l->unit_tracked ? c->inbox : NULL, err, errsz)) {
			return false;
		}
		if(!l->unit_tracked && !ev_stock_in_purchase(s, ms, c->grp, l->kind,
			l->lot_tracked ? l->lot_id : NULL, c->inbox, l->qty, l->line_id,
			err, errsz)) {
			return false;
		}
		if(!ev_split(s, ms, c->grp, l->split_dexp, c->del_txn,
			l->expense_account, l->line_total, l->kind, c->inbox, err, errsz)) {
			return false;
		}
	}
	return ev_split(s, ms, c->grp, c->split_tr_del, c->del_txn, c->transit,
		-c->total, NULL, NULL, err, errsz);
}

static bool sale_run(sale_ctx_t *c, char *err, size_t errsz)
{
	if(!sale_validate(c, err, errsz) || !sale_ids(c, err, errsz)) {
		return false;
	}
	if(!hc_store_tx_begin(c->s)) {
		set_err(err, errsz, "%s", hc_store_error(c->s));
		return false;
	}
	bool ok = sale_emit_core(c, err, errsz)
		&& sale_emit_delivery(c, err, errsz);
	if(!ok) {
		hc_store_tx_rollback(c->s);
		return false;
	}
	if(!hc_store_tx_commit(c->s)) {
		set_err(err, errsz, "%s", hc_store_error(c->s));
		return false;
	}
	return true;
}

static void sale_line_fill(sale_line_t *l, const char *kind, long long qty,
	long long price, const char *expense, const char *batch,
	const char *expires, const char *serial)
{
	memset(l, 0, sizeof(*l));
	l->kind = kind;
	l->qty = qty;
	l->unit_price_minor = price;
	l->expense_account = expense;
	l->batch_code = optional(batch);
	l->expires_on = optional(expires);
	l->serial = optional(serial);
}

bool hc_action_purchase(hc_store *s, uint64_t now_ms,
	const hc_action_purchase_t *p, char *err, size_t errsz)
{
	sale_ctx_t c;

	assert(s != NULL);
	assert(p != NULL);
	assert(p->kind != NULL);
	assert(p->paying_account != NULL);
	assert(p->expense_account != NULL);
	assert(p->inbox != NULL);
	assert(p->on != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.now_ms = now_ms;
	c.on = p->on;
	c.supplier = optional(p->supplier);
	c.inbox = p->inbox;
	c.paying = p->paying_account;
	c.n_lines = 1;
	sale_line_fill(&c.lines[0], p->kind, p->qty, p->unit_price_minor,
		p->expense_account, p->batch_code, p->expires_on, p->serial);
	return sale_run(&c, err, errsz);
}

bool hc_action_basket(hc_store *s, uint64_t now_ms,
	const hc_action_basket_t *b, char *err, size_t errsz)
{
	sale_ctx_t c;

	assert(s != NULL);
	assert(b != NULL);
	assert(b->paying_account != NULL);
	assert(b->expense_account != NULL);
	assert(b->inbox != NULL);
	assert(b->on != NULL);
	assert(b->lines != NULL || b->n_lines == 0);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(b->n_lines == 0 || b->n_lines > SALE_MAX_LINES) {
		set_err(err, errsz, "a basket needs one to %u lines",
			(unsigned)SALE_MAX_LINES);
		return false;
	}
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.now_ms = now_ms;
	c.on = b->on;
	c.supplier = optional(b->supplier);
	c.inbox = b->inbox;
	c.paying = b->paying_account;
	c.n_lines = b->n_lines;
	for(size_t i = 0; i < b->n_lines; i++) {
		const hc_action_basket_line_t *in = &b->lines[i];
		if(in->kind == NULL) {
			set_err(err, errsz, "a basket line has no kind");
			return false;
		}
		if(in->qty <= 0) {
			set_err(err, errsz, "the quantity must be positive");
			return false;
		}
		if(in->unit_price_minor < 0) {
			set_err(err, errsz, "the price cannot be negative");
			return false;
		}
		const char *exp = optional(in->expense_account);
		sale_line_fill(&c.lines[i], in->kind, in->qty, in->unit_price_minor,
			exp != NULL ? exp : b->expense_account, in->batch_code,
			in->expires_on, in->serial);
	}
	return sale_run(&c, err, errsz);
}

/* ─────────────────────────── lots and units ─────────────────────────── */

static bool check_person(hc_store *s, const char *person, char *err,
	size_t errsz)
{
	static const char SQL[] =
		"SELECT count(*) FROM person WHERE id = ?1 AND deleted_at IS NULL";
	const char *args[1] = { person };

	if(!row_exists(s, SQL, args, 1u)) {
		set_err(err, errsz, "the holder is not a live person");
		return false;
	}
	return true;
}

bool hc_action_lot_open(hc_store *s, uint64_t now_ms, const char *lot,
	const char *on, char *err, size_t errsz)
{
	static const char LOT_SQL[] =
		"SELECT count(*) FROM lot WHERE id = ?1 AND deleted_at IS NULL";
	assert(s != NULL);
	assert(lot != NULL);
	assert(on != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	const char *args[1] = { lot };
	if(!row_exists(s, LOT_SQL, args, 1u)) {
		set_err(err, errsz, "the lot is not live");
		return false;
	}
	if(!hc_valid_date(on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	hc_ev_lot_open_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.lot = lot;
	ev.on = on;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_lot_open(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the lot.open payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "lot.open", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_unit_move(hc_store *s, uint64_t now_ms, const char *unit,
	const char *to, const char *holder, const char *status,
	char *err, size_t errsz)
{
	static const char *const STATES[] = {
		"unsorted", "ok", "needs-service", "broken", "lent", "lost", "retired"
	};
	static const char UNIT_SQL[] =
		"SELECT count(*) FROM unit WHERE id = ?1 AND deleted_at IS NULL";
	const char *held = optional(holder);
	const char *state = optional(status);

	assert(s != NULL);
	assert(unit != NULL);
	assert(to != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	const char *args[1] = { unit };
	if(!row_exists(s, UNIT_SQL, args, 1u)) {
		set_err(err, errsz, "the unit is not live");
		return false;
	}
	if(!check_location(s, to, err, errsz)) {
		return false;
	}
	if(held != NULL && !check_person(s, held, err, errsz)) {
		return false;
	}
	if(state != NULL
		&& !reason_ok(state, STATES, sizeof(STATES) / sizeof(STATES[0]))) {
		set_err(err, errsz, "the status is not a unit status");
		return false;
	}
	hc_ev_unit_move_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.unit = unit;
	ev.to = to;
	ev.holder = held;
	ev.status = state;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_unit_move(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the unit.move payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "unit.move", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

/* ─────────────────────────── wish list ─────────────────────────── */

bool hc_action_wish_add(hc_store *s, uint64_t now_ms, const char *kind,
	long long qty, const char *needed_by, char *err, size_t errsz)
{
	const char *needed = optional(needed_by);

	assert(s != NULL);
	assert(kind != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(qty <= 0) {
		set_err(err, errsz, "the wish quantity must be positive");
		return false;
	}
	if(!check_kind(s, kind, err, errsz)) {
		return false;
	}
	if(needed != NULL && !hc_valid_date(needed)) {
		set_err(err, errsz, "the needed-by date is not a valid date");
		return false;
	}
	char id[HC_ID_TEXT];
	if(!hc_id_uuid7(now_ms, id)) {
		set_err(err, errsz, "cannot make an id");
		return false;
	}
	hc_ev_wish_update_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.kind_id = kind;
	ev.qty = qty;
	ev.status = "wanted";
	ev.source = "manual";
	ev.needed_by = needed;
	ev.has_needed_by = (needed != NULL);
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_wish_update(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the wish.update payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "wish.update", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

typedef struct {
	char kind[HC_ID_TEXT];
	long long qty;
	bool found;
} wish_row_ctx;

static bool wish_row(void *v, hc_stmt *st)
{
	wish_row_ctx *c = v;
	const char *kind = hc_stmt_text(st, 0);

	if(kind != NULL && copy_field(c->kind, sizeof(c->kind), kind)) {
		c->qty = hc_stmt_int(st, 1);
		c->found = true;
	}
	return true;
}

bool hc_action_wish_status(hc_store *s, uint64_t now_ms, const char *id,
	const char *status, char *err, size_t errsz)
{
	static const char *const STATES[] = {
		"wanted", "ordered", "received", "cancelled"
	};
	static const char SQL[] =
		"SELECT kind_id, qty FROM wish_item WHERE id = ?1";

	assert(s != NULL);
	assert(id != NULL);
	assert(status != NULL);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!reason_ok(status, STATES, sizeof(STATES) / sizeof(STATES[0]))) {
		set_err(err, errsz, "the status is not a wish status");
		return false;
	}
	const char *args[1] = { id };
	wish_row_ctx cur;
	memset(&cur, 0, sizeof(cur));
	if(!hc_store_read(s, SQL, args, 1u, wish_row, &cur) || !cur.found) {
		set_err(err, errsz, "the wish is not in the list");
		return false;
	}
	hc_ev_wish_update_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.kind_id = cur.kind;
	ev.qty = cur.qty;
	ev.status = status;
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_wish_update(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the wish.update payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "wish.update", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

/* ─────────────────────────── stock transform ─────────────────────────── */

static bool check_stock_kind(hc_store *s, const char *kind, bool *lot,
	char *err, size_t errsz)
{
	char tracking[64];

	if(!check_kind_tracking(s, kind, tracking, err, errsz)) {
		return false;
	}
	const bool is_lot = strcmp(tracking, "lot") == 0;
	if(!is_lot && strcmp(tracking, "bulk") != 0) {
		set_err(err, errsz, "stock.transform works on bulk and lot kinds");
		return false;
	}
	*lot = is_lot;
	return true;
}

typedef struct {
	const hc_action_transform_in_t *inputs;
	size_t n_inputs;
	const hc_action_transform_out_t *outputs;
	size_t n_outputs;
	bool out_lot[HC_ACTION_TRANSFORM_MAX];
	char lot_ids[HC_ACTION_TRANSFORM_MAX][HC_ID_TEXT];
} transform_plan;

static bool transform_validate(hc_store *s, transform_plan *plan,
	uint64_t now_ms, char *err, size_t errsz)
{
	if(plan->n_inputs == 0u || plan->n_inputs > HC_ACTION_TRANSFORM_MAX
		|| plan->n_outputs == 0u || plan->n_outputs > HC_ACTION_TRANSFORM_MAX) {
		set_err(err, errsz, "a transform needs one to %u inputs and outputs",
			(unsigned)HC_ACTION_TRANSFORM_MAX);
		return false;
	}
	for(size_t i = 0; i < plan->n_inputs; i++) {
		const hc_action_transform_in_t *in = &plan->inputs[i];
		bool lot = false;
		if(in->qty <= 0) {
			set_err(err, errsz, "the input quantity must be positive");
			return false;
		}
		if(!check_stock_kind(s, in->kind, &lot, err, errsz)
			|| !check_refs(s, in->kind, in->lot, in->loc, err, errsz)) {
			return false;
		}
	}
	for(size_t i = 0; i < plan->n_outputs; i++) {
		const hc_action_transform_out_t *out = &plan->outputs[i];
		const bool has_batch = optional(out->batch_code) != NULL;
		const bool has_expires = optional(out->expires_on) != NULL;
		if(out->qty <= 0) {
			set_err(err, errsz, "the output quantity must be positive");
			return false;
		}
		if(!check_stock_kind(s, out->kind, &plan->out_lot[i], err, errsz)
			|| !check_location(s, out->loc, err, errsz)) {
			return false;
		}
		if(!plan->out_lot[i] && (has_batch || has_expires)) {
			set_err(err, errsz, "the output kind is not tracked by lot");
			return false;
		}
		if(has_expires && !hc_valid_date(out->expires_on)) {
			set_err(err, errsz, "the expiry date is not a valid date");
			return false;
		}
		if(plan->out_lot[i]
			&& !hc_id_uuid7(now_ms, plan->lot_ids[i])) {
			set_err(err, errsz, "cannot make a lot id");
			return false;
		}
	}
	return true;
}

static bool emit_transform_lot(const transform_plan *plan, size_t i,
	hc_store *s, uint64_t now_ms, const char *grp, char *err, size_t errsz)
{
	const hc_action_transform_out_t *out = &plan->outputs[i];
	const char *batch = optional(out->batch_code);
	const char *expires = optional(out->expires_on);
	hc_ev_lot_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = plan->lot_ids[i];
	ev.kind_id = out->kind;
	ev.qty_initial = out->qty;
	ev.batch_code = batch;
	ev.has_batch_code = (batch != NULL);
	ev.expires_on = expires;
	ev.has_expires_on = (expires != NULL);
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_lot_upsert(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the lot.upsert payload did not encode");
	}
	else {
		ok = emit_in_group(s, now_ms, grp, "lot.upsert", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_transform_event(const transform_plan *plan, hc_store *s,
	uint64_t now_ms, const char *grp, char *err, size_t errsz)
{
	hc_ev_stock_transform_inputs_item_t ins[HC_ACTION_TRANSFORM_MAX];
	hc_ev_stock_transform_outputs_item_t outs[HC_ACTION_TRANSFORM_MAX];
	hc_ev_list_t in_list, out_list;
	hc_ev_stock_transform_t ev;
	hc_buf pay;

	memset(ins, 0, sizeof(ins));
	memset(outs, 0, sizeof(outs));
	for(size_t i = 0; i < plan->n_inputs; i++) {
		ins[i].kind = plan->inputs[i].kind;
		ins[i].lot = optional(plan->inputs[i].lot);
		ins[i].loc = plan->inputs[i].loc;
		ins[i].qty = plan->inputs[i].qty;
	}
	for(size_t i = 0; i < plan->n_outputs; i++) {
		outs[i].kind = plan->outputs[i].kind;
		outs[i].loc = plan->outputs[i].loc;
		outs[i].qty = plan->outputs[i].qty;
		outs[i].lot = plan->out_lot[i] ? plan->lot_ids[i] : NULL;
	}
	in_list.data = ins;
	in_list.n = plan->n_inputs;
	out_list.data = outs;
	out_list.n = plan->n_outputs;
	memset(&ev, 0, sizeof(ev));
	ev.inputs = &in_list;
	ev.outputs = &out_list;
	if(!hc_buf_init(&pay, 1024u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_transform(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the stock.transform payload did not encode");
	}
	else {
		ok = emit_in_group(s, now_ms, grp, "stock.transform", &pay,
			err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_transform(hc_store *s, uint64_t now_ms,
	const hc_action_transform_in_t *inputs, size_t n_inputs,
	const hc_action_transform_out_t *outputs, size_t n_outputs,
	char *err, size_t errsz)
{
	transform_plan plan;
	char grp[HC_ID_TEXT];

	assert(s != NULL);
	assert(inputs != NULL || n_inputs == 0u);
	assert(outputs != NULL || n_outputs == 0u);

	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	memset(&plan, 0, sizeof(plan));
	plan.inputs = inputs;
	plan.n_inputs = n_inputs;
	plan.outputs = outputs;
	plan.n_outputs = n_outputs;
	if(!transform_validate(s, &plan, now_ms, err, errsz)
		|| !hc_id_uuid7(now_ms, grp)) {
		if(err != NULL && errsz > 0u && err[0] == '\0') {
			set_err(err, errsz, "cannot make a group id");
		}
		return false;
	}
	if(!hc_store_tx_begin(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	bool ok = true;
	for(size_t i = 0; ok && i < plan.n_outputs; i++) {
		if(plan.out_lot[i]) {
			ok = emit_transform_lot(&plan, i, s, now_ms, grp, err, errsz);
		}
	}
	if(ok) {
		ok = emit_transform_event(&plan, s, now_ms, grp, err, errsz);
	}
	if(!ok) {
		hc_store_tx_rollback(s);
		return false;
	}
	if(!hc_store_tx_commit(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	return true;
}

/* Conflict decision (D54). */
bool hc_action_conflict_resolve(hc_store *s, uint64_t now_ms,
	const char *conflict, const char *choice, const char *note,
	char *err, size_t errsz)
{
	static const char *const CHOICES[] = {
		"recount", "keep", "wait", "fresh_identity", "discard", "review"
	};
	static const char SQL[] =
		"SELECT count(*) FROM conflict WHERE id = ?1 AND state IN ('open', 'waiting')";

	assert(s != NULL);
	assert(conflict != NULL);
	assert(choice != NULL);
	if(err != NULL && errsz > 0) {
		err[0] = '\0';
	}
	if(!reason_ok(choice, CHOICES, sizeof(CHOICES) / sizeof(CHOICES[0]))) {
		set_err(err, errsz, "the choice is not a conflict decision");
		return false;
	}
	const char *args[1] = { conflict };
	if(!row_exists(s, SQL, args, 1u)) {
		set_err(err, errsz, "the conflict is not open");
		return false;
	}
	const char *n = optional(note);
	hc_ev_conflict_resolve_t ev;
	memset(&ev, 0, sizeof(ev));
	ev.conflict = conflict;
	ev.choice = choice;
	ev.note = n;
	ev.has_note = (n != NULL);
	ev.null_note = (n == NULL);
	hc_buf pay;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_conflict_resolve(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the conflict.resolve payload did not encode");
	}
	else {
		ok = emit_group(s, now_ms, "conflict.resolve", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

/* ─────────────────────────── orders and deliveries ─────────────────────────── */

#define ORDER_LINES_MAX 64u

typedef struct {
	char status[32];
	char currency[64];
	char supplier[HC_ID_TEXT];
	bool found;
} order_info_t;

static bool order_info_row(void *v, hc_stmt *st)
{
	order_info_t *c = v;
	const char *status = hc_stmt_text(st, 0);
	const char *currency = hc_stmt_text(st, 1);
	const char *supplier = hc_stmt_text(st, 2);

	if(status != NULL && currency != NULL && supplier != NULL
		&& copy_field(c->status, sizeof(c->status), status)
		&& copy_field(c->currency, sizeof(c->currency), currency)
		&& copy_field(c->supplier, sizeof(c->supplier), supplier)) {
		c->found = true;
	}
	return true;
}

static bool order_read(hc_store *s, const char *order_id, order_info_t *info,
	char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT status, currency, COALESCE(supplier_id, '') FROM purchase_order"
		" WHERE id = ?1";
	const char *args[1] = { order_id };

	memset(info, 0, sizeof(*info));
	if(!hc_store_read(s, SQL, args, 1, order_info_row, info) || !info->found) {
		set_err(err, errsz, "the order is not in the list");
		return false;
	}
	return true;
}

static bool order_open_order(const char *status)
{
	return strcmp(status, "open") == 0
		|| strcmp(status, "partially delivered") == 0;
}

static bool currency_exists(hc_store *s, const char *currency, char *err,
	size_t errsz)
{
	static const char SQL[] =
		"SELECT count(*) FROM currency WHERE code = ?1 AND deleted_at IS NULL";
	const char *args[1] = { currency };

	if(!row_exists(s, SQL, args, 1u)) {
		set_err(err, errsz, "the currency is not in the list");
		return false;
	}
	return true;
}

static bool order_validate_line_in(hc_store *s, const hc_action_order_line_in_t *l,
	const char *currency, char *err, size_t errsz)
{
	char expcur[64];

	if(l->kind == NULL || l->expense_account == NULL) {
		set_err(err, errsz, "an order line needs a kind and an expense account");
		return false;
	}
	if(l->qty <= 0) {
		set_err(err, errsz, "the quantity must be positive");
		return false;
	}
	if(l->unit_price_minor < 0) {
		set_err(err, errsz, "the price cannot be negative");
		return false;
	}
	if(l->unit_price_minor > 0 && l->qty > LLONG_MAX / l->unit_price_minor) {
		set_err(err, errsz, "the total is too large");
		return false;
	}
	if(!check_kind(s, l->kind, err, errsz)) {
		return false;
	}
	if(!check_purchase_account(s, l->expense_account, true, expcur, err, errsz)) {
		return false;
	}
	if(strcmp(expcur, currency) != 0) {
		set_err(err, errsz, "the accounts are in different currencies");
		return false;
	}
	return true;
}

bool hc_action_order_create(hc_store *s, uint64_t now_ms,
	const hc_action_order_create_t *o, char *order_id, size_t order_id_cap,
	char *err, size_t errsz)
{
	char grp[HC_ID_TEXT], oid[HC_ID_TEXT];
	char line_ids[ORDER_LINES_MAX][HC_ID_TEXT];

	assert(s != NULL);
	assert(o != NULL);
	assert(o->on != NULL);
	assert(o->currency != NULL);
	assert(o->lines != NULL || o->n_lines == 0);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(o->n_lines > ORDER_LINES_MAX) {
		set_err(err, errsz, "too many lines in one order");
		return false;
	}
	if(!hc_valid_date(o->on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(!currency_exists(s, o->currency, err, errsz)
		|| !check_supplier(s, optional(o->supplier), err, errsz)) {
		return false;
	}
	for(size_t i = 0; i < o->n_lines; i++) {
		if(!order_validate_line_in(s, &o->lines[i], o->currency, err, errsz)) {
			return false;
		}
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, oid)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	for(size_t i = 0; i < o->n_lines; i++) {
		if(!hc_id_uuid7(now_ms, line_ids[i])) {
			set_err(err, errsz, "cannot make ids");
			return false;
		}
	}
	if(!hc_store_tx_begin(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	bool ok = ev_order_create(s, now_ms, grp, oid, o->on, optional(o->supplier),
		"open", o->currency, err, errsz);
	for(size_t i = 0; ok && i < o->n_lines; i++) {
		ok = ev_order_line(s, now_ms, grp, line_ids[i], oid, o->lines[i].kind,
			o->lines[i].qty, o->lines[i].unit_price_minor, o->currency,
			o->lines[i].expense_account, false, 0, err, errsz);
	}
	if(!ok) {
		hc_store_tx_rollback(s);
		return false;
	}
	if(!hc_store_tx_commit(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	if(order_id != NULL && order_id_cap > 0u) {
		(void)snprintf(order_id, order_id_cap, "%s", oid);
	}
	return true;
}

bool hc_action_order_line_add(hc_store *s, uint64_t now_ms,
	const char *order_id, const hc_action_order_line_in_t *line, char *err,
	size_t errsz)
{
	order_info_t info;
	char grp[HC_ID_TEXT], id[HC_ID_TEXT];

	assert(s != NULL);
	assert(order_id != NULL);
	assert(line != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!order_read(s, order_id, &info, err, errsz)) {
		return false;
	}
	if(!order_open_order(info.status)) {
		set_err(err, errsz, "the order is closed");
		return false;
	}
	if(!order_validate_line_in(s, line, info.currency, err, errsz)) {
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, id)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	return ev_order_line(s, now_ms, grp, id, order_id, line->kind, line->qty,
		line->unit_price_minor, info.currency, line->expense_account, false, 0,
		err, errsz);
}

static bool int64_row(void *v, hc_stmt *st)
{
	*(long long *)v = hc_stmt_int(st, 0);
	return true;
}

static bool read_total(hc_store *s, const char *sql, const char *const *args,
	size_t n, long long *out)
{
	*out = 0;
	return hc_store_read(s, sql, args, n, int64_row, out);
}

bool hc_action_order_pay(hc_store *s, uint64_t now_ms, const char *order_id,
	const char *paying_account, long long amount_minor, const char *on,
	char *err, size_t errsz)
{
	static const char TOTAL_SQL[] =
		"SELECT COALESCE(SUM(qty * unit_price_minor), 0) FROM order_line"
		" WHERE order_id = ?1 AND deleted_at IS NULL";
	static const char PAID_SQL[] =
		"SELECT COALESCE(SUM(sp.amount_minor), 0) FROM order_payment op"
		" JOIN split sp ON sp.transaction_id = op.transaction_id"
		" WHERE op.order_id = ?1 AND sp.account_id = ?2 AND sp.amount_minor > 0";
	order_info_t info;
	char paycur[64], transit[HC_ID_TEXT];
	char grp[HC_ID_TEXT], txn[HC_ID_TEXT], sp_pay[HC_ID_TEXT], sp_tr[HC_ID_TEXT];
	long long amount = amount_minor;

	assert(s != NULL);
	assert(order_id != NULL);
	assert(paying_account != NULL);
	assert(on != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!hc_valid_date(on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(!order_read(s, order_id, &info, err, errsz)) {
		return false;
	}
	if(!order_open_order(info.status)) {
		set_err(err, errsz, "the order is closed");
		return false;
	}
	if(!check_purchase_account(s, paying_account, false, paycur, err, errsz)) {
		return false;
	}
	if(strcmp(paycur, info.currency) != 0) {
		set_err(err, errsz, "the accounts are in different currencies");
		return false;
	}
	if(!find_transit_account(s, info.currency, transit, err, errsz)) {
		return false;
	}
	char supplier[HC_ID_TEXT];
	memcpy(supplier, info.supplier, sizeof(supplier));
	if(amount <= 0) {
		long long total = 0, paid = 0;
		const char *targs[1] = { order_id };
		const char *pargs[2] = { order_id, transit };
		if(!read_total(s, TOTAL_SQL, targs, 1u, &total)
			|| !read_total(s, PAID_SQL, pargs, 2u, &paid)) {
			set_err(err, errsz, "cannot read the order totals");
			return false;
		}
		amount = total - paid;
		if(amount <= 0) {
			set_err(err, errsz, "the order is paid already");
			return false;
		}
	}
	char currency[64];
	memcpy(currency, info.currency, sizeof(currency));
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, txn)
		|| !hc_id_uuid7(now_ms, sp_pay) || !hc_id_uuid7(now_ms, sp_tr)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	if(!hc_store_tx_begin(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	bool ok = ev_txn(s, now_ms, grp, txn, on, currency,
		supplier[0] != '\0' ? supplier : NULL, "order", err, errsz)
		&& ev_split(s, now_ms, grp, sp_tr, txn, transit, amount, NULL, NULL,
			err, errsz)
		&& ev_split(s, now_ms, grp, sp_pay, txn, paying_account, -amount,
			NULL, NULL, err, errsz)
		&& ev_order_payment(s, now_ms, grp, order_id, txn, err, errsz);
	if(!ok) {
		hc_store_tx_rollback(s);
		return false;
	}
	if(!hc_store_tx_commit(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	return true;
}

bool hc_action_order_cancel(hc_store *s, uint64_t now_ms,
	const char *order_id, char *err, size_t errsz)
{
	order_info_t info;
	char grp[HC_ID_TEXT];
	hc_ev_order_cancel_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(order_id != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!order_read(s, order_id, &info, err, errsz)) {
		return false;
	}
	if(strcmp(info.status, "cancelled") == 0
		|| strcmp(info.status, "refunded") == 0
		|| strcmp(info.status, "delivered") == 0) {
		set_err(err, errsz, "the order cannot be cancelled");
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.id = order_id;
	if(!hc_buf_init(&pay, 128u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_cancel(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "order.cancel", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the order.cancel payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

typedef struct {
	char id[HC_ID_TEXT];
	char kind_id[HC_ID_TEXT];
	char currency[64];
	char expense[HC_ID_TEXT];
	long long qty;
	long long price;
	long long received;
} order_line_row_t;

typedef struct {
	order_line_row_t rows[ORDER_LINES_MAX];
	size_t n;
	bool overflow;
} order_lines_t;

static bool order_line_row_cb(void *v, hc_stmt *st)
{
	order_lines_t *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *kind = hc_stmt_text(st, 1);
	const char *currency = hc_stmt_text(st, 2);
	const char *expense = hc_stmt_text(st, 3);

	if(c->n >= ORDER_LINES_MAX) {
		c->overflow = true;
		return true;
	}
	if(id == NULL || kind == NULL || currency == NULL || expense == NULL
		|| !copy_field(c->rows[c->n].id, HC_ID_TEXT, id)
		|| !copy_field(c->rows[c->n].kind_id, HC_ID_TEXT, kind)
		|| !copy_field(c->rows[c->n].currency, 64, currency)
		|| !copy_field(c->rows[c->n].expense, HC_ID_TEXT, expense)) {
		c->overflow = true;
		return true;
	}
	order_line_row_t *r = &c->rows[c->n++];
	r->qty = hc_stmt_int(st, 4);
	r->price = hc_stmt_int(st, 5);
	r->received = hc_stmt_int(st, 6);
	return true;
}

static bool order_lines_read(hc_store *s, const char *order_id,
	order_lines_t *out, char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT id, kind_id, currency, COALESCE(expense_account_id, ''), qty,"
		" unit_price_minor, COALESCE(received_qty, 0) FROM order_line"
		" WHERE order_id = ?1 AND deleted_at IS NULL ORDER BY id";
	const char *args[1] = { order_id };

	memset(out, 0, sizeof(*out));
	if(!hc_store_read(s, SQL, args, 1u, order_line_row_cb, out) || out->overflow) {
		set_err(err, errsz, "cannot read the order lines");
		return false;
	}
	return true;
}

typedef struct {
	char dline_id[HC_ID_TEXT];
	char lot_id[HC_ID_TEXT];
	char unit_id[HC_ID_TEXT];
	char split_id[HC_ID_TEXT];
	long long qty;
} deliver_emit_t;

bool hc_action_order_deliver(hc_store *s, uint64_t now_ms,
	const char *order_id, const hc_action_deliver_t *d, char *err,
	size_t errsz)
{
	order_info_t info;
	order_lines_t lines;
	char transit[HC_ID_TEXT];
	deliver_emit_t emit[ORDER_LINES_MAX];
	size_t targets[ORDER_LINES_MAX];
	size_t n_targets = 0;
	long long grand = 0;

	assert(s != NULL);
	assert(order_id != NULL);
	assert(d != NULL);
	assert(d->on != NULL);
	assert(d->inbox != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!hc_valid_date(d->on) || (optional(d->expires_on) != NULL
		&& !hc_valid_date(optional(d->expires_on)))) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(!order_read(s, order_id, &info, err, errsz)) {
		return false;
	}
	if(!order_open_order(info.status)) {
		set_err(err, errsz, "the order is closed");
		return false;
	}
	if(!check_location(s, d->inbox, err, errsz)
		|| !find_transit_account(s, info.currency, transit, err, errsz)
		|| !order_lines_read(s, order_id, &lines, err, errsz)) {
		return false;
	}
	const char *want = optional(d->order_line_id);
	for(size_t i = 0; i < lines.n; i++) {
		order_line_row_t *l = &lines.rows[i];
		if(want != NULL && strcmp(l->id, want) != 0) {
			continue;
		}
		const long long remaining = l->qty - l->received;
		if(remaining <= 0) {
			continue;
		}
		if(d->qty > remaining) {
			set_err(err, errsz, "the quantity is above what remains");
			return false;
		}
		targets[n_targets++] = i;
	}
	if(n_targets == 0) {
		set_err(err, errsz, "nothing is outstanding on the order");
		return false;
	}
	if(want == NULL && d->qty > 0 && n_targets > 1) {
		set_err(err, errsz, "a partial delivery names one order line");
		return false;
	}
	if(n_targets > 16u) {
		set_err(err, errsz, "deliver at most 16 lines at a time");
		return false;
	}
	for(size_t t = 0; t < n_targets; t++) {
		const order_line_row_t *l = &lines.rows[targets[t]];
		deliver_emit_t *e = &emit[t];
		memset(e, 0, sizeof(*e));
		const long long remaining = l->qty - l->received;
		e->qty = d->qty > 0 ? d->qty : remaining;
		char tracking[64];
		if(!check_kind_tracking(s, l->kind_id, tracking, err, errsz)) {
			return false;
		}
		const bool lot = strcmp(tracking, "lot") == 0
			|| strcmp(tracking, "lot+unit") == 0;
		const bool unit = strcmp(tracking, "unit") == 0
			|| strcmp(tracking, "lot+unit") == 0;
		if(!lot && (optional(d->batch_code) != NULL
			|| optional(d->expires_on) != NULL)) {
			set_err(err, errsz, "the kind is not tracked by lot");
			return false;
		}
		if(!unit && optional(d->serial) != NULL) {
			set_err(err, errsz, "the kind is not tracked by unit");
			return false;
		}
		if(unit && e->qty != 1) {
			set_err(err, errsz, "a unit-tracked kind takes one unit at a time");
			return false;
		}
		if(l->expense[0] == '\0') {
			set_err(err, errsz, "the order line has no expense account");
			return false;
		}
		char expcur[64];
		if(!check_purchase_account(s, l->expense, true, expcur, err, errsz)) {
			return false;
		}
		if(strcmp(expcur, info.currency) != 0) {
			set_err(err, errsz, "the accounts are in different currencies");
			return false;
		}
		if(l->price > 0 && e->qty > LLONG_MAX / l->price) {
			set_err(err, errsz, "the total is too large");
			return false;
		}
		grand += e->qty * l->price;
		if(!hc_id_uuid7(now_ms, e->dline_id)
			|| !hc_id_uuid7(now_ms, e->split_id)
			|| (lot && !hc_id_uuid7(now_ms, e->lot_id))
			|| (unit && !hc_id_uuid7(now_ms, e->unit_id))) {
			set_err(err, errsz, "cannot make ids");
			return false;
		}
	}
	char grp[HC_ID_TEXT], delivery_id[HC_ID_TEXT], txn[HC_ID_TEXT],
		sp_tr[HC_ID_TEXT];
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, delivery_id)
		|| !hc_id_uuid7(now_ms, txn) || !hc_id_uuid7(now_ms, sp_tr)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	if(!hc_store_tx_begin(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	bool ok = ev_delivery(s, now_ms, grp, delivery_id, d->on, order_id, d->inbox,
		err, errsz)
		&& ev_txn(s, now_ms, grp, txn, d->on, info.currency,
			info.supplier[0] != '\0' ? info.supplier : NULL, "delivery",
			err, errsz);
	char status[32];
	size_t n_done = 0;
	for(size_t t = 0; ok && t < n_targets; t++) {
		order_line_row_t *l = &lines.rows[targets[t]];
		deliver_emit_t *e = &emit[t];
		char tracking[64];
		ok = check_kind_tracking(s, l->kind_id, tracking, err, errsz);
		const bool lot = ok && (strcmp(tracking, "lot") == 0
			|| strcmp(tracking, "lot+unit") == 0);
		const bool unit = ok && (strcmp(tracking, "unit") == 0
			|| strcmp(tracking, "lot+unit") == 0);
		ok = ok && ev_delivery_line(s, now_ms, grp, e->dline_id, delivery_id,
			l->id, l->kind_id, e->qty, lot ? e->lot_id : NULL, d->batch_code,
			d->expires_on, l->price, info.currency, unit ? e->unit_id : NULL,
			d->serial, unit ? d->inbox : NULL, err, errsz);
		ok = ok && (unit || ev_stock_in_purchase(s, now_ms, grp, l->kind_id,
			lot ? e->lot_id : NULL, d->inbox, e->qty, l->id, err, errsz));
		l->received += e->qty;
		ok = ok && ev_order_line(s, now_ms, grp, l->id, order_id, l->kind_id,
			l->qty, l->price, l->currency, l->expense, true, l->received, err,
			errsz);
		ok = ok && ev_split(s, now_ms, grp, e->split_id, txn, l->expense,
			e->qty * l->price, l->kind_id, d->inbox, err, errsz);
		n_done++;
	}
	ok = ok && ev_split(s, now_ms, grp, sp_tr, txn, transit, -grand, NULL,
		NULL, err, errsz);
	size_t done_all = 0, done_any = 0;
	for(size_t i = 0; i < lines.n; i++) {
		if(lines.rows[i].received >= lines.rows[i].qty) done_all++;
		if(lines.rows[i].received > 0) done_any++;
	}
	(void)n_done;
	(void)snprintf(status, sizeof(status), "%s",
		done_all == lines.n ? "delivered"
		: done_any > 0 ? "partially delivered" : "open");
	ok = ok && ev_order_update_status(s, now_ms, grp, order_id, status, err,
		errsz);
	if(!ok) {
		hc_store_tx_rollback(s);
		return false;
	}
	if(!hc_store_tx_commit(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	return true;
}

/* ─────────────────────────── ledger: rates and transfers ─────────────────────────── */

bool hc_action_fx_rate_set(hc_store *s, uint64_t now_ms, const char *on,
	const char *base, const char *quote, long long rate_micro,
	const char *source, const char *note, char *err, size_t errsz)
{
	char grp[HC_ID_TEXT], id[HC_ID_TEXT];
	hc_ev_fx_rate_upsert_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(on != NULL);
	assert(base != NULL);
	assert(quote != NULL);
	assert(source != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!hc_valid_date(on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(base[0] == '\0' || quote[0] == '\0' || rate_micro <= 0
		|| source[0] == '\0') {
		set_err(err, errsz, "a rate needs currencies, a positive value and a source");
		return false;
	}
	if(!currency_exists(s, base, err, errsz)
		|| !currency_exists(s, quote, err, errsz)) {
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, id)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.on = on;
	ev.base_currency = base;
	ev.quote_currency = quote;
	ev.rate_micro = rate_micro;
	ev.source = source;
	ev.note = optional(note);
	ev.has_note = true;
	ev.null_note = (ev.note == NULL);
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_fx_rate_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "fx_rate.upsert", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the fx_rate.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

typedef struct {
	char type[32];
	char currency[8];
	long long exponent;
	bool found;
} transfer_acc;

static bool transfer_acc_row(void *v, hc_stmt *st)
{
	transfer_acc *a = v;
	const char *type = hc_stmt_text(st, 0);
	const char *currency = hc_stmt_text(st, 1);

	if(type != NULL && currency != NULL
		&& strlen(type) < sizeof(a->type)
		&& strlen(currency) < sizeof(a->currency)) {
		memcpy(a->type, type, strlen(type) + 1u);
		memcpy(a->currency, currency, strlen(currency) + 1u);
		a->exponent = hc_stmt_int(st, 2);
		a->found = true;
	}
	return true;
}

static bool transfer_account(hc_store *s, const char *id, transfer_acc *out,
	char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT a.type, a.currency, c.exponent FROM account a"
		" JOIN currency c ON c.code = a.currency"
		" WHERE a.id = ?1 AND a.deleted_at IS NULL AND a.closed_on IS NULL";
	const char *args[1] = { id };

	memset(out, 0, sizeof(*out));
	if(!hc_store_read(s, SQL, args, 1u, transfer_acc_row, out) || !out->found) {
		set_err(err, errsz, "the account is not live and open");
		return false;
	}
	if(strcmp(out->type, "asset") != 0 && strcmp(out->type, "liability") != 0
		&& strcmp(out->type, "equity") != 0) {
		set_err(err, errsz, "a transfer takes asset, liability or equity accounts");
		return false;
	}
	return true;
}

static bool find_clearing_account(hc_store *s, const char *currency,
	char out[HC_ID_TEXT], char *err, size_t errsz)
{
	static const char SQL[] =
		"SELECT id FROM account WHERE type = 'equity' AND currency = ?1"
		" AND deleted_at IS NULL AND closed_on IS NULL ORDER BY id LIMIT 1";
	one_text c;
	const char *args[1] = { currency };

	memset(&c, 0, sizeof(c));
	if(!hc_store_read(s, SQL, args, 1u, one_text_row, &c) || !c.found) {
		set_err(err, errsz, "there is no conversion clearing account for %s",
			currency);
		return false;
	}
	if(!copy_field(out, HC_ID_TEXT, c.value)) {
		set_err(err, errsz, "there is no conversion clearing account for %s",
			currency);
		return false;
	}
	return true;
}

static bool ev_transfer_post(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *on, const char *from_account,
	long long from_amount, const char *to_account, long long to_amount,
	const char *fx_rate_id, const char *note, char *err, size_t errsz)
{
	hc_ev_transfer_post_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.on = on;
	ev.from_account = from_account;
	ev.from_amount_minor = from_amount;
	ev.to_account = to_account;
	ev.to_amount_minor = to_amount;
	ev.fx_rate_id = optional(fx_rate_id);
	ev.note = optional(note);
	ev.has_note = true;
	ev.null_note = (ev.note == NULL);
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_transfer_post(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "transfer.post", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the transfer.post payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

static bool ev_txn_transfer(hc_store *s, uint64_t now_ms, const char *grp,
	const char *id, const char *on, const char *currency,
	const char *transfer_id, const char *fx_rate_id, char *err, size_t errsz)
{
	hc_ev_txn_post_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.on = on;
	ev.currency = currency;
	ev.has_payee = true;
	ev.null_payee = true;
	ev.origin = "transfer";
	ev.has_origin = true;
	ev.transfer_id = transfer_id;
	ev.fx_rate_id = optional(fx_rate_id);
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_txn_post(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "txn.post", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the txn.post payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_transfer(hc_store *s, uint64_t now_ms, const char *on,
	const char *from_account, const char *to_account, long long amount_minor,
	long long rate_micro, const char *note, char *err, size_t errsz)
{
	transfer_acc from, to;
	char grp[HC_ID_TEXT], xfer_id[HC_ID_TEXT], txn1[HC_ID_TEXT], txn2[HC_ID_TEXT];
	char rate_id[HC_ID_TEXT] = "";
	char clear_from[HC_ID_TEXT] = "", clear_to[HC_ID_TEXT] = "";
	char split1[HC_ID_TEXT], split2[HC_ID_TEXT], split3[HC_ID_TEXT],
		split4[HC_ID_TEXT];
	long long rate = HC_MONEY_RATE_ONE;
	long long to_amount = amount_minor;
	bool cross;

	assert(s != NULL);
	assert(on != NULL);
	assert(from_account != NULL);
	assert(to_account != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(!hc_valid_date(on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(amount_minor <= 0) {
		set_err(err, errsz, "the amount must be positive");
		return false;
	}
	if(strcmp(from_account, to_account) == 0) {
		set_err(err, errsz, "the two accounts are the same");
		return false;
	}
	if(!transfer_account(s, from_account, &from, err, errsz)
		|| !transfer_account(s, to_account, &to, err, errsz)) {
		return false;
	}
	cross = strcmp(from.currency, to.currency) != 0;
	if(!cross && rate_micro > 0) {
		set_err(err, errsz, "a rate applies only between two currencies");
		return false;
	}
	if(cross) {
		if(!find_clearing_account(s, from.currency, clear_from, err, errsz)
			|| !find_clearing_account(s, to.currency, clear_to, err, errsz)) {
			return false;
		}
		if(rate_micro > 0) {
			rate = rate_micro;
		}
		else {
			char rate_on[11];
			if(!hc_money_rate(s, from.currency, to.currency, on, &rate,
				rate_on, err, errsz)) {
				return false;
			}
		}
		to_amount = hc_money_convert(amount_minor, from.exponent, rate,
			to.exponent);
		if(to_amount <= 0) {
			set_err(err, errsz, "the converted amount is zero");
			return false;
		}
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, xfer_id)
		|| !hc_id_uuid7(now_ms, txn1) || !hc_id_uuid7(now_ms, split1)
		|| !hc_id_uuid7(now_ms, split2)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	if(cross && (!hc_id_uuid7(now_ms, txn2) || !hc_id_uuid7(now_ms, split3)
		|| !hc_id_uuid7(now_ms, split4))) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	if(cross && rate_micro > 0 && !hc_id_uuid7(now_ms, rate_id)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	if(!hc_store_tx_begin(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	bool ok = true;
	if(cross && rate_micro > 0) {
		hc_ev_fx_rate_upsert_t fev;
		hc_buf pay;
		memset(&fev, 0, sizeof(fev));
		fev.id = rate_id;
		fev.on = on;
		fev.base_currency = from.currency;
		fev.quote_currency = to.currency;
		fev.rate_micro = rate_micro;
		fev.source = "manual";
		fev.has_note = true;
		fev.null_note = true;
		if(!hc_buf_init(&pay, 256u)) {
			ok = false;
		}
		else {
			ok = hc_ev_encode_fx_rate_upsert(&pay, &fev)
				&& emit_in_group(s, now_ms, grp, "fx_rate.upsert", &pay, err, errsz);
			hc_buf_free(&pay);
		}
		if(!ok && err[0] == '\0') {
			set_err(err, errsz, "the fx_rate.upsert payload did not encode");
		}
	}
	ok = ok && ev_transfer_post(s, now_ms, grp, xfer_id, on, from_account,
		amount_minor, to_account, to_amount, rate_id[0] ? rate_id : NULL, note,
		err, errsz);
	ok = ok && ev_txn_transfer(s, now_ms, grp, txn1, on, from.currency,
		xfer_id, rate_id[0] ? rate_id : NULL, err, errsz);
	if(ok && !cross) {
		ok = ev_split(s, now_ms, grp, split1, txn1, from_account, -amount_minor,
			NULL, NULL, err, errsz)
			&& ev_split(s, now_ms, grp, split2, txn1, to_account, to_amount,
				NULL, NULL, err, errsz);
	}
	else if(ok) {
		ok = ev_split(s, now_ms, grp, split1, txn1, from_account, -amount_minor,
			NULL, NULL, err, errsz)
			&& ev_split(s, now_ms, grp, split2, txn1, clear_from, amount_minor,
				NULL, NULL, err, errsz)
			&& ev_txn_transfer(s, now_ms, grp, txn2, on, to.currency, xfer_id,
				rate_id[0] ? rate_id : NULL, err, errsz)
			&& ev_split(s, now_ms, grp, split3, txn2, clear_to, -to_amount,
				NULL, NULL, err, errsz)
			&& ev_split(s, now_ms, grp, split4, txn2, to_account, to_amount,
				NULL, NULL, err, errsz);
	}
	if(!ok) {
		hc_store_tx_rollback(s);
		return false;
	}
	if(!hc_store_tx_commit(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	return true;
}

/* ─────────────────────────── kind merge ─────────────────────────── */

static bool kind_is_redirect(hc_store *s, const char *id, bool *is_redir,
	char survivor_out[HC_ID_TEXT])
{
	one_text c;
	const char *args[1] = { id };

	memset(&c, 0, sizeof(c));
	if(!hc_store_read(s, "SELECT kind_id FROM kind_redirect WHERE old_id = ?1",
		args, 1u, one_text_row, &c)) {
		return false;
	}
	*is_redir = c.found;
	if(c.found && survivor_out != NULL) {
		if(!copy_field(survivor_out, HC_ID_TEXT, c.value)) return false;
	}
	return true;
}

bool hc_action_kind_merge(hc_store *s, uint64_t now_ms, const char *survivor,
	const char *const *merged, size_t n, char *err, size_t errsz)
{
	const char *ptrs[HC_ACTION_BASKET_MAX];
	hc_ev_list_t list;
	hc_ev_kind_merge_t ev;
	char grp[HC_ID_TEXT];
	hc_buf pay;
	bool redir = false;
	char root[HC_ID_TEXT];

	assert(s != NULL);
	assert(survivor != NULL);
	assert(merged != NULL || n == 0);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(n == 0 || n > HC_ACTION_BASKET_MAX) {
		set_err(err, errsz, "a merge takes one to %u kinds",
			(unsigned)HC_ACTION_BASKET_MAX);
		return false;
	}
	if(!check_kind(s, survivor, err, errsz)) {
		return false;
	}
	if(!kind_is_redirect(s, survivor, &redir, root)) {
		set_err(err, errsz, "cannot read the kind redirects");
		return false;
	}
	if(redir) {
		set_err(err, errsz, "the survivor is already merged into another kind");
		return false;
	}
	for(size_t i = 0; i < n; i++) {
		if(merged[i] == NULL || strcmp(merged[i], survivor) == 0) {
			set_err(err, errsz, "a kind cannot merge into itself");
			return false;
		}
		if(!check_kind(s, merged[i], err, errsz)) {
			return false;
		}
		if(!kind_is_redirect(s, merged[i], &redir, NULL) || redir) {
			set_err(err, errsz, "a merged kind has to be a live survivor");
			return false;
		}
		for(size_t j = 0; j < i; j++) {
			if(strcmp(merged[j], merged[i]) == 0) {
				set_err(err, errsz, "a merged kind appears twice");
				return false;
			}
		}
		ptrs[i] = merged[i];
	}
	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.survivor = survivor;
	list.data = (void *)ptrs;
	list.n = n;
	ev.merged = &list;
	if(!hc_buf_init(&pay, 512u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_kind_merge(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "kind.merge", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the kind.merge payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

/* ─────────────────────────── catalog and space setup ─────────────────────────── */

static bool ev_translation(hc_store *s, uint64_t now_ms, const char *grp,
	const char *entity, const char *entity_id, const char *lang,
	const char *text, char *err, size_t errsz)
{
	hc_ev_translation_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.entity = entity;
	ev.entity_id = entity_id;
	ev.field = "name";
	ev.lang = lang;
	ev.text = text;
	if(!hc_buf_init(&pay, 512u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_translation_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "translation.upsert", &pay, err, errsz);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the translation.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_currency_add(hc_store *s, uint64_t now_ms, const char *code,
	long long exponent, bool preferred, char *err, size_t errsz)
{
	char grp[HC_ID_TEXT], raw[16];
	hc_ev_currency_upsert_t ev;
	hc_ev_setting_upsert_t sev;
	hc_buf pay;

	assert(s != NULL);
	assert(code != NULL);
	if(err != NULL && errsz > 0u) err[0] = '\0';
	if(strlen(code) != 3u || code[0] < 'A' || code[0] > 'Z'
		|| code[1] < 'A' || code[1] > 'Z' || code[2] < 'A' || code[2] > 'Z') {
		set_err(err, errsz, "the currency code must be three capital letters");
		return false;
	}
	if(exponent < 0 || exponent > 6) {
		set_err(err, errsz, "the currency exponent must be 0 to 6");
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.code = code;
	ev.exponent = exponent;
	if(!hc_buf_init(&pay, 128u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_currency_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "currency.upsert", &pay, err, errsz);
	if(!ok && err != NULL && errsz > 0u && err[0] == '\0') {
		set_err(err, errsz, "the currency.upsert payload did not encode");
	}
	if(ok && preferred) {
		pay.len = 0;
		memset(&sev, 0, sizeof(sev));
		(void)snprintf(raw, sizeof(raw), "\"%s\"", code);
		sev.key = "default_currency";
		sev.value = raw;
		ok = hc_ev_encode_setting_upsert(&pay, &sev)
			&& emit_in_group(s, now_ms, grp, "setting.upsert", &pay, err,
				errsz);
		if(!ok && err != NULL && errsz > 0u && err[0] == '\0') {
			set_err(err, errsz, "the setting.upsert payload did not encode");
		}
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_measure_unit_add(hc_store *s, uint64_t now_ms, const char *code,
	const char *dimension, long long factor, char *err, size_t errsz)
{
	static const char *const DIMS[] = {
		"mass", "volume", "piece", "length", "area", "time", "energy",
		"power", "money"
	};
	char grp[HC_ID_TEXT];
	hc_ev_measure_unit_upsert_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(code != NULL);
	assert(dimension != NULL);
	if(err != NULL && errsz > 0u) err[0] = '\0';
	if(code[0] == '\0' || strlen(code) > 15u) {
		set_err(err, errsz, "the unit code is empty or too long");
		return false;
	}
	if(!reason_ok(dimension, DIMS, sizeof(DIMS) / sizeof(DIMS[0]))) {
		set_err(err, errsz, "the unit dimension is not known");
		return false;
	}
	if(factor < 1) {
		set_err(err, errsz, "the unit factor must be positive");
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.code = code;
	ev.dimension = dimension;
	ev.factor = factor;
	if(!hc_buf_init(&pay, 128u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_measure_unit_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "measure_unit.upsert", &pay, err, errsz);
	if(!ok && err != NULL && errsz > 0u && err[0] == '\0') {
		set_err(err, errsz, "the measure_unit.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_account_add(hc_store *s, uint64_t now_ms, const char *name,
	const char *type, const char *currency, const char *lang, char *id_out,
	size_t id_cap, char *err, size_t errsz)
{
	static const char *const TYPES[] = { "asset", "expense" };
	static const char CURRENCY_SQL[] =
		"SELECT count(*) FROM currency WHERE code = ?1 AND deleted_at IS NULL";
	char grp[HC_ID_TEXT], id[HC_ID_TEXT];
	hc_ev_account_upsert_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(name != NULL);
	assert(type != NULL);
	assert(currency != NULL);
	if(err != NULL && errsz > 0u) err[0] = '\0';
	if(name[0] == '\0') {
		set_err(err, errsz, "the account needs a name");
		return false;
	}
	if(!reason_ok(type, TYPES, sizeof(TYPES) / sizeof(TYPES[0]))) {
		set_err(err, errsz, "the account type is not known");
		return false;
	}
	const char *cargs[1] = { currency };
	if(!row_exists(s, CURRENCY_SQL, cargs, 1u)) {
		set_err(err, errsz, "the currency is not in the list");
		return false;
	}
	if(lang == NULL || !hc_valid_lang(lang)) {
		set_err(err, errsz, "a name needs a valid language tag");
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, id)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.type = type;
	ev.currency = currency;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_account_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "account.upsert", &pay, err, errsz);
	if(!ok && err != NULL && errsz > 0u && err[0] == '\0') {
		set_err(err, errsz, "the account.upsert payload did not encode");
	}
	hc_buf_free(&pay);
	if(ok) {
		ok = ev_translation(s, now_ms, grp, "account", id, lang, name, err,
			errsz);
	}
	if(ok && id_out != NULL && id_cap > 0u) {
		(void)snprintf(id_out, id_cap, "%s", id);
	}
	return ok;
}

bool hc_action_kind_add(hc_store *s, uint64_t now_ms, const char *base_unit,
	const char *tracking, const char *name, const char *lang,
	char *id_out, size_t id_cap, char *err, size_t errsz)
{
	static const char *const TRACKING[] = { "bulk", "lot", "unit", "lot+unit" };
	static const char UNIT_SQL[] =
		"SELECT count(*) FROM measure_unit WHERE code = ?1 AND deleted_at IS NULL";
	char grp[HC_ID_TEXT], id[HC_ID_TEXT];
	const char *n = optional(name);
	const char *l = optional(lang);
	hc_ev_kind_upsert_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(base_unit != NULL);
	assert(tracking != NULL);
	if(err != NULL && errsz > 0u) err[0] = '\0';
	if(base_unit[0] == '\0' || !reason_ok(tracking, TRACKING, 4u)) {
		set_err(err, errsz, "the kind needs a base unit and a known tracking");
		return false;
	}
	const char *uargs[1] = { base_unit };
	if(!row_exists(s, UNIT_SQL, uargs, 1u)) {
		set_err(err, errsz, "the base unit is not in the list");
		return false;
	}
	if((n != NULL) != (l != NULL) || (l != NULL && !hc_valid_lang(l))) {
		set_err(err, errsz, "a name needs a valid language tag");
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, id)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.base_unit = base_unit;
	ev.tracking = tracking;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_kind_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "kind.upsert", &pay, err, errsz);
	hc_buf_free(&pay);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the kind.upsert payload did not encode");
	}
	if(ok && n != NULL) {
		ok = ev_translation(s, now_ms, grp, "kind", id, l, n, err, errsz);
	}
	if(ok && id_out != NULL && id_cap > 0u) {
		(void)snprintf(id_out, id_cap, "%s", id);
	}
	return ok;
}

bool hc_action_location_add(hc_store *s, uint64_t now_ms, const char *parent,
	const char *code, const char *type, const char *environment, bool is_inbox,
	const char *name, const char *lang, char *id_out, size_t id_cap,
	char *err, size_t errsz)
{
	static const char *const TYPES[] = {
		"site", "building", "room", "furniture", "container", "vehicle", "equipment"
	};
	static const char *const ENVS[] = {
		"heated", "ambient", "cold", "freezer", "outdoor"
	};
	static const char CODE_SQL[] =
		"SELECT count(*) FROM location WHERE code = ?1";
	char grp[HC_ID_TEXT], id[HC_ID_TEXT];
	const char *par = optional(parent);
	const char *env = optional(environment);
	const char *n = optional(name);
	const char *l = optional(lang);
	hc_ev_location_upsert_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(code != NULL);
	assert(type != NULL);
	if(err != NULL && errsz > 0u) err[0] = '\0';
	if(!hc_valid_location_code(code)) {
		set_err(err, errsz,
			"the location code must be 3-16 uppercase letters/digits with a digit");
		return false;
	}
	if(!reason_ok(type, TYPES, sizeof(TYPES) / sizeof(TYPES[0]))) {
		set_err(err, errsz, "the location type is not known");
		return false;
	}
	if(env != NULL
		&& !reason_ok(env, ENVS, sizeof(ENVS) / sizeof(ENVS[0]))) {
		set_err(err, errsz, "the environment is not known");
		return false;
	}
	if(!location_env_allowed(type, env)) {
		set_err(err, errsz,
			"furniture, equipment and ordinary containers take the environment of the enclosing place");
		return false;
	}
	if(par != NULL) {
		unsigned pdepth = 0;
		if(!check_location(s, par, err, errsz)
			|| !location_depth(s, par, &pdepth, err, errsz)) {
			return false;
		}
		if(pdepth >= HC_LOCATION_MAX_DEPTH) {
			set_err(err, errsz,
				"the place tree is too deep (maximum 12 levels)");
			return false;
		}
	}
	const char *cargs[1] = { code };
	if(row_exists(s, CODE_SQL, cargs, 1u)) {
		set_err(err, errsz, "the location code is already used");
		return false;
	}
	if((n != NULL) != (l != NULL) || (l != NULL && !hc_valid_lang(l))) {
		set_err(err, errsz, "a name needs a valid language tag");
		return false;
	}
	if(!hc_id_uuid7(now_ms, grp) || !hc_id_uuid7(now_ms, id)) {
		set_err(err, errsz, "cannot make ids");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.id = id;
	ev.parent_id = par;
	ev.has_parent_id = true;
	ev.null_parent_id = (par == NULL);
	ev.code = code;
	ev.type = type;
	ev.environment = env;
	ev.has_environment = true;
	ev.null_environment = (env == NULL);
	ev.is_inbox = is_inbox;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_location_upsert(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "location.upsert", &pay, err, errsz);
	hc_buf_free(&pay);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the location.upsert payload did not encode");
	}
	if(ok && n != NULL) {
		ok = ev_translation(s, now_ms, grp, "location", id, l, n, err, errsz);
	}
	if(ok && id_out != NULL && id_cap > 0u) {
		(void)snprintf(id_out, id_cap, "%s", id);
	}
	return ok;
}

bool hc_action_location_move(hc_store *s, uint64_t now_ms, const char *location,
	const char *to, char *err, size_t errsz)
{
	char grp[HC_ID_TEXT];
	hc_ev_location_move_t ev;
	hc_buf pay;

	assert(s != NULL);
	assert(location != NULL);
	assert(to != NULL);
	if(err != NULL && errsz > 0u) err[0] = '\0';
	if(!check_location(s, location, err, errsz)
		|| !check_location(s, to, err, errsz)) {
		return false;
	}
	if(strcmp(location, to) == 0) {
		set_err(err, errsz, "the place cannot be moved into itself");
		return false;
	}
	bool inside = false;
	if(!location_is_inside(s, to, location, &inside, err, errsz)) {
		return false;
	}
	if(inside) {
		set_err(err, errsz, "the place cannot be moved inside itself");
		return false;
	}
	unsigned dest_depth = 0, height = 0;
	if(!location_depth(s, to, &dest_depth, err, errsz)
		|| !location_subtree_height(s, location, &height, err, errsz)) {
		return false;
	}
	if(dest_depth + height > HC_LOCATION_MAX_DEPTH) {
		set_err(err, errsz,
			"the place tree is too deep (maximum 12 levels)");
		return false;
	}
	memset(&ev, 0, sizeof(ev));
	ev.location = location;
	ev.to = to;
	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		return false;
	}
	if(!hc_buf_init(&pay, 128u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_location_move(&pay, &ev)
		&& emit_in_group(s, now_ms, grp, "location.move", &pay, err, errsz);
	hc_buf_free(&pay);
	if(!ok && err[0] == '\0') {
		set_err(err, errsz, "the location.move payload did not encode");
	}
	return ok;
}
