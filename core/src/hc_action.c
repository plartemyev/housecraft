/* hc_action.c — see hc_action.h. */

#include "hc_action.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hc_buf.h"
#include "hc_events.h"
#include "hc_id.h"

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

static bool emit_group(hc_store *s, uint64_t now_ms, const char *type,
	hc_buf *pay, char *err, size_t errsz)
{
	char grp[HC_ID_TEXT];

	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		return false;
	}
	if(!hc_store_emit(s, now_ms, grp, type, 1, pay->data, pay->len)) {
		set_err(err, errsz, "%s", hc_store_error(s));
		return false;
	}
	return true;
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
