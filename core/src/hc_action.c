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

static bool check_count_refs(hc_store *s, const char *kind, const char *lot,
	const char *loc, char *err, size_t errsz)
{
	static const char KIND_SQL[] =
		"SELECT count(*) FROM kind WHERE id = ?1 AND deleted_at IS NULL";
	static const char LOC_SQL[] =
		"SELECT count(*) FROM location WHERE id = ?1 AND deleted_at IS NULL";
	static const char LOT_SQL[] =
		"SELECT count(*) FROM lot"
		" WHERE id = ?1 AND kind_id = ?2 AND deleted_at IS NULL";
	const char *one[1] = { kind };

	if(!row_exists(s, KIND_SQL, one, 1u)) {
		set_err(err, errsz, "the kind is not in the catalog");
		return false;
	}
	const char *loc_arg[1] = { loc };
	if(!row_exists(s, LOC_SQL, loc_arg, 1u)) {
		set_err(err, errsz, "the location is not in the list");
		return false;
	}
	if(lot != NULL && lot[0] != '\0') {
		const char *lot_arg[2] = { lot, kind };
		if(!row_exists(s, LOT_SQL, lot_arg, 2u)) {
			set_err(err, errsz, "the lot is not a live lot of that kind");
			return false;
		}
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
	if(!check_count_refs(s, kind, lot, loc, err, errsz)) {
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
		hc_buf_free(&pay);
		return false;
	}
	char grp[HC_ID_TEXT];
	if(!hc_id_uuid7(now_ms, grp)) {
		set_err(err, errsz, "cannot make a group id");
		hc_buf_free(&pay);
		return false;
	}
	ok = hc_store_emit(s, now_ms, grp, "stock.count", 1, pay.data, pay.len);
	if(!ok) {
		set_err(err, errsz, "%s", hc_store_error(s));
	}
	hc_buf_free(&pay);
	return ok;
}
