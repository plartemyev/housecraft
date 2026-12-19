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

enum {
	PID_GRP = 0,
	PID_ORDER,
	PID_LINE,
	PID_TXN,
	PID_DELIVERY,
	PID_DLINE,
	PID_SPLIT_EXP,
	PID_SPLIT_PAY,
	PID_LOT,
	PID_UNIT,
	PID_COUNT
};

typedef struct {
	hc_store *s;
	uint64_t now_ms;
	const hc_action_purchase_t *p;
	const char *supplier;
	const char *batch;
	const char *expires;
	const char *serial;
	bool lot_tracked;
	bool unit_tracked;
	char tracking[64];
	char currency[64];
	char ids[PID_COUNT][HC_ID_TEXT];
	long long total;
} purchase_ctx;

static bool purchase_check_amounts(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;

	if(p->qty <= 0) {
		set_err(err, errsz, "the quantity must be positive");
		return false;
	}
	if(p->unit_price_minor < 0) {
		set_err(err, errsz, "the price cannot be negative");
		return false;
	}
	if(p->unit_price_minor > 0
		&& p->qty > LLONG_MAX / p->unit_price_minor) {
		set_err(err, errsz, "the total is too large");
		return false;
	}
	c->total = p->unit_price_minor * p->qty;
	if(!hc_valid_date(p->on)) {
		set_err(err, errsz, "the date is not a valid date");
		return false;
	}
	if(c->expires != NULL && !hc_valid_date(c->expires)) {
		set_err(err, errsz, "the expiry date is not a valid date");
		return false;
	}
	return true;
}

static bool purchase_check_tracking(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;

	if(!check_kind_tracking(c->s, p->kind, c->tracking, err, errsz)) {
		return false;
	}
	const bool lot = strcmp(c->tracking, "lot") == 0;
	const bool unit = strcmp(c->tracking, "unit") == 0;
	const bool both = strcmp(c->tracking, "lot+unit") == 0;
	if(!lot && !unit && !both && strcmp(c->tracking, "bulk") != 0) {
		set_err(err, errsz, "the kind's tracking is not known");
		return false;
	}
	c->lot_tracked = lot || both;
	c->unit_tracked = unit || both;
	if(!c->lot_tracked && (c->batch != NULL || c->expires != NULL)) {
		set_err(err, errsz, "the kind is not tracked by lot");
		return false;
	}
	if(!c->unit_tracked && c->serial != NULL) {
		set_err(err, errsz, "the kind is not tracked by unit");
		return false;
	}
	if(c->unit_tracked && p->qty != 1) {
		set_err(err, errsz, "a unit-tracked kind takes one unit at a time");
		return false;
	}
	return true;
}

static bool purchase_check_refs(purchase_ctx *c, char *err, size_t errsz)
{
	static const char SUPPLIER_SQL[] =
		"SELECT count(*) FROM supplier"
		" WHERE id = ?1 AND deleted_at IS NULL";
	const hc_action_purchase_t *p = c->p;
	char expense_currency[64];

	if(!purchase_check_tracking(c, err, errsz)) {
		return false;
	}
	if(!check_location(c->s, p->inbox, err, errsz)) {
		return false;
	}
	if(!check_purchase_account(c->s, p->paying_account, false, c->currency,
		err, errsz)) {
		return false;
	}
	if(!check_purchase_account(c->s, p->expense_account, true,
		expense_currency, err, errsz)) {
		return false;
	}
	if(strcmp(c->currency, expense_currency) != 0) {
		set_err(err, errsz, "the accounts are in different currencies");
		return false;
	}
	if(c->supplier != NULL) {
		const char *args[1] = { c->supplier };
		if(!row_exists(c->s, SUPPLIER_SQL, args, 1u)) {
			set_err(err, errsz, "the supplier is not in the list");
			return false;
		}
	}
	return true;
}

static bool purchase_ids(purchase_ctx *c, char *err, size_t errsz)
{
	for(size_t i = 0; i < (size_t)PID_COUNT; i++) {
		if(!hc_id_uuid7(c->now_ms, c->ids[i])) {
			set_err(err, errsz, "cannot make ids");
			return false;
		}
	}
	return true;
}

static bool emit_order_create(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_order_create_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = c->ids[PID_ORDER];
	ev.on = p->on;
	ev.supplier = c->supplier;
	ev.status = "delivered";
	ev.currency = c->currency;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_create(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the order.create payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP], "order.create",
			&pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_order_line(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_order_line_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = c->ids[PID_LINE];
	ev.order_id = c->ids[PID_ORDER];
	ev.kind_id = p->kind;
	ev.qty = p->qty;
	ev.unit_price_minor = p->unit_price_minor;
	ev.currency = c->currency;
	ev.expense_account_id = p->expense_account;
	ev.has_expense_account_id = true;
	ev.received_qty = p->qty;
	ev.has_received_qty = true;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_line_upsert(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the order_line.upsert payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP], "order_line.upsert",
			&pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_txn_post(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_txn_post_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = c->ids[PID_TXN];
	ev.on = p->on;
	ev.currency = c->currency;
	ev.payee = c->supplier;
	ev.has_payee = (c->supplier != NULL);
	ev.origin = "order";
	ev.has_origin = true;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_txn_post(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the txn.post payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP], "txn.post",
			&pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_order_payment(purchase_ctx *c, char *err, size_t errsz)
{
	hc_ev_order_payment_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.order_id = c->ids[PID_ORDER];
	ev.transaction_id = c->ids[PID_TXN];
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_order_payment_upsert(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the order_payment.upsert payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP],
			"order_payment.upsert", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_split(purchase_ctx *c, size_t id_index, const char *account,
	long long amount, bool with_meaning, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_split_upsert_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = c->ids[id_index];
	ev.transaction_id = c->ids[PID_TXN];
	ev.account_id = account;
	ev.amount_minor = amount;
	if(with_meaning) {
		ev.kind_id = p->kind;
		ev.has_kind_id = true;
		ev.location_id = p->inbox;
		ev.has_location_id = true;
	}
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_split_upsert(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the split.upsert payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP], "split.upsert",
			&pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_delivery(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_delivery_record_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.id = c->ids[PID_DELIVERY];
	ev.on = p->on;
	ev.order = c->ids[PID_ORDER];
	ev.inbox = p->inbox;
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_delivery_record(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the delivery.record payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP], "delivery.record",
			&pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_delivery_line(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_delivery_line_upsert_t ev;
	hc_ev_delivery_line_upsert_lot_t lot;
	hc_ev_delivery_line_upsert_unit_t unit;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	memset(&lot, 0, sizeof(lot));
	memset(&unit, 0, sizeof(unit));
	ev.id = c->ids[PID_DLINE];
	ev.delivery_id = c->ids[PID_DELIVERY];
	ev.order_line_id = c->ids[PID_LINE];
	ev.has_order_line_id = true;
	ev.kind_id = p->kind;
	ev.qty = p->qty;
	if(c->lot_tracked) {
		lot.id = c->ids[PID_LOT];
		lot.expires_on = c->expires;
		lot.batch_code = c->batch;
		lot.unit_cost_minor = p->unit_price_minor;
		lot.has_unit_cost_minor = true;
		lot.currency = c->currency;
		ev.lot = &lot;
	}
	if(c->unit_tracked) {
		unit.id = c->ids[PID_UNIT];
		unit.serial = c->serial;
		unit.price_minor = p->unit_price_minor;
		unit.has_price_minor = true;
		unit.currency = c->currency;
		ev.unit = &unit;
	}
	if(!hc_buf_init(&pay, 512u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_delivery_line_upsert(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the delivery_line.upsert payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP],
			"delivery_line.upsert", &pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

static bool emit_purchase_stock_in(purchase_ctx *c, char *err, size_t errsz)
{
	const hc_action_purchase_t *p = c->p;
	hc_ev_stock_in_t ev;
	hc_buf pay;

	memset(&ev, 0, sizeof(ev));
	ev.kind = p->kind;
	ev.lot = c->lot_tracked ? c->ids[PID_LOT] : NULL;
	ev.loc = p->inbox;
	ev.qty = p->qty;
	ev.reason = "purchase";
	ev.ref = c->ids[PID_LINE];
	if(!hc_buf_init(&pay, 256u)) {
		set_err(err, errsz, "out of memory");
		return false;
	}
	bool ok = hc_ev_encode_stock_in(&pay, &ev);
	if(!ok) {
		set_err(err, errsz, "the stock.in payload did not encode");
	}
	else {
		ok = emit_in_group(c->s, c->now_ms, c->ids[PID_GRP], "stock.in",
			&pay, err, errsz);
	}
	hc_buf_free(&pay);
	return ok;
}

bool hc_action_purchase(hc_store *s, uint64_t now_ms,
	const hc_action_purchase_t *p, char *err, size_t errsz)
{
	purchase_ctx c;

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
	c.p = p;
	c.supplier = optional(p->supplier);
	c.batch = optional(p->batch_code);
	c.expires = optional(p->expires_on);
	c.serial = optional(p->serial);
	if(!purchase_check_amounts(&c, err, errsz)
		|| !purchase_check_refs(&c, err, errsz)
		|| !purchase_ids(&c, err, errsz)) {
		return false;
	}
	if(!hc_store_tx_begin(s)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	bool ok = emit_order_create(&c, err, errsz)
		&& emit_order_line(&c, err, errsz)
		&& emit_txn_post(&c, err, errsz)
		&& emit_order_payment(&c, err, errsz)
		&& emit_split(&c, PID_SPLIT_EXP, p->expense_account, c.total, true,
			err, errsz)
		&& emit_split(&c, PID_SPLIT_PAY, p->paying_account, -c.total, false,
			err, errsz)
		&& emit_delivery(&c, err, errsz)
		&& emit_delivery_line(&c, err, errsz)
		&& (c.unit_tracked || emit_purchase_stock_in(&c, err, errsz));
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
