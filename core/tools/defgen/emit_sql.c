/* emit_sql.c — the generated SQL: the record projections (spike 3, 12 §13.3).
 *
 * A record table is written by its *.upsert and *.delete events, and by
 * the events marked hcFields, and by nothing else, property for column
 * (the hcColumns bindings dev_check has already matched against the
 * schema), so its projection is always the same shape and is derived, not
 * written: a statement that recomputes the row the event names from the
 * whole log —
 *
 *   - every column from the latest event, in (hlc, dev, seq) order, that
 *     carries its property (an absent key leaves it, an explicit null
 *     unsets it: last writer wins per field, 02 §11);
 *   - deleted_at from the latest of the field-carrying events and the
 *     deletes: the stamp of the delete when that is the latest, else
 *     nothing (a tombstone by hlc, a later upsert revives: 02 §1, 02 §11).
 *     A table without the column is a link or key-value table: its row
 *     exists while its latest event carries fields.
 *
 * Because each statement reads the log, the result never depends on the
 * order events arrive in. The statements seek through expression indexes
 * on the event table, emitted here too; the rebuild that empties the state
 * tables is emitted last. The hand-written projections of the other event
 * types are in core/projections.sql; both travel into the store as text
 * (gen/hc_sql.c, below).
 */

#include "defgen.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define D_MAX_SRC 8

typedef struct {
	const d_tab_t *tab;
	const d_event_t *ev[D_MAX_SRC + 1]; /* the events that carry its fields, then its delete */
	int n_src; /* how many of the first kind */
	bool has_del; /* whether ev[n_src] is its *.delete event */
	const char *key_prop[D_MAX_SRC + 1][D_MAX_COLS]; /* per event, the wire key of each key column */
	const char *key_col[D_MAX_COLS]; /* the key column itself */
	int n_key;
	bool soft; /* the table carries deleted_at */
} d_rec_t;

static const char ORDER[] = " ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)";

/* ─────────────────────────── lookups ─────────────────────────── */

static const d_tab_t *find_table(const d_ctx_t * schema, const char *name)
{
	for(int i = 0; i < schema->n_tables; i++) {
		if(strcmp(schema->tables[i].name, name) == 0) {
			return &schema->tables[i];
		}
	}
	return NULL;
}

static bool ends_with(const char *s, const char *suffix)
{
	size_t n = strlen(s), m = strlen(suffix);

	return n > m && strcmp(s + n - m, suffix) == 0;
}

/* An event the generator projects onto its table: a *.upsert or *.delete,
 * or one marked hcFields — it carries columns of the table and nothing
 * else (a delivery.record, a location.move). An event with a value of its
 * own, an order.cancel or a proposal.decide, is projected by hand. */
static bool is_record_event(const d_event_t * ev)
{
	return ev->table[0] != '\0' && (ev->fields
		|| ends_with(ev->type, ".upsert") || ends_with(ev->type, ".delete"));
}

/* The column a property binds to. */
static const char *prop_column(const d_prop_t * p)
{
	return (p->hc_column[0] != '\0') ? p->hc_column : p->name;
}

/* The property of ev bound to the column, or NULL. */
static const d_prop_t *find_prop(const d_event_t * ev, const char *col)
{
	for(int j = 0; j < ev->root->n_props; j++) {
		if(strcmp(prop_column(&ev->root->props[j]), col) == 0) {
			return &ev->root->props[j];
		}
	}
	return NULL;
}

static bool has_deleted_at(const d_tab_t * t)
{
	for(int i = 0; i < t->n_cols; i++) {
		if(strcmp(t->cols[i].name, "deleted_at") == 0) {
			return true;
		}
	}
	return false;
}

/* The table's events that carry a column: their indices in r->ev. */
static int column_sources(const d_rec_t * r, int c, int out[D_MAX_SRC])
{
	int n = 0;

	for(int e = 0; e < r->n_src; e++) {
		if(find_prop(r->ev[e], r->tab->cols[c].name) != NULL && n < D_MAX_SRC) {
			out[n++] = e;
		}
	}
	return n;
}

/* Whether a column is one the events write: not a key, not deleted_at,
 * and carried by a property of at least one of them. */
static bool is_written(const d_rec_t * r, int c)
{
	int src[D_MAX_SRC];

	return !r->tab->cols[c].pk && strcmp(r->tab->cols[c].name, "deleted_at") != 0
		&& column_sources(r, c, src) > 0;
}

/* ─────────────────────────── the tables and their keys ─────────────────────────── */

/* Gather the record table ev writes, the first time it is met. The events
 * that carry fields come first, the delete after them. */
static bool note_record(d_rec_t * recs, int *n_recs, const d_ctx_t * schema,
	const d_event_t * ev, char *err, size_t errsz)
{
	for(int i = 0; i < *n_recs; i++) {
		d_rec_t *r = &recs[i];
		if(strcmp(r->tab->name, ev->table) != 0) {
			continue;
		}
		if(ends_with(ev->type, ".delete")) {
			if(r->has_del) {
				snprintf(err, errsz, "%s and %s both delete %s", r->ev[r->n_src]->type,
					ev->type, ev->table);
				return false;
			}
			r->ev[r->n_src] = ev;
			r->has_del = true;
		}
		else {
			if(r->n_src >= D_MAX_SRC) {
				snprintf(err, errsz, "too many events carry fields of %s", ev->table);
				return false;
			}
			r->ev[r->n_src + 1] = r->ev[r->n_src]; /* the delete, if any, moves back one */
			r->ev[r->n_src] = ev;
			r->n_src++;
		}
		return true;
	}
	if(*n_recs >= D_MAX_TABLES) {
		snprintf(err, errsz, "too many record tables");
		return false;
	}
	d_rec_t *r = &recs[(*n_recs)++];
	memset(r, 0, sizeof(*r));
	r->tab = find_table(schema, ev->table);
	if(ends_with(ev->type, ".delete")) {
		r->ev[0] = ev;
		r->has_del = true;
	}
	else {
		r->ev[0] = ev;
		r->n_src = 1;
	}
	return true;
}

/* The key of the table, as each of its events names it on the wire: every
 * record event binds each key column to a property (location.upsert calls
 * the location "id", location.move "location"). */
static bool record_key(d_rec_t * r, char *err, size_t errsz)
{
	const int n = r->n_src + (r->has_del ? 1 : 0);

	for(int c = 0; c < r->tab->n_cols; c++) {
		if(!r->tab->cols[c].pk) {
			continue;
		}
		for(int e = 0; e < n; e++) {
			const d_prop_t *p = find_prop(r->ev[e], r->tab->cols[c].name);
			if(p == NULL) {
				snprintf(err, errsz, "event %s does not name the key %s.%s",
					r->ev[e]->type, r->tab->name, r->tab->cols[c].name);
				return false;
			}
			r->key_prop[e][r->n_key] = p->name;
		}
		r->key_col[r->n_key] = r->tab->cols[c].name;
		r->n_key++;
	}
	if(r->n_key == 0) {
		snprintf(err, errsz, "%s has no primary key", r->tab->name);
		return false;
	}
	return true;
}

/* Whether two of the table's events name the key alike. */
static bool same_key(const d_rec_t * r, int a, int b)
{
	for(int k = 0; k < r->n_key; k++) {
		if(strcmp(r->key_prop[a][k], r->key_prop[b][k]) != 0) {
			return false;
		}
	}
	return true;
}

/* ─────────────────────────── small pieces of SQL ─────────────────────────── */

/* A separator before every element but the first. */
static bool sep(hc_buf * b, bool any)
{
	return !any || hc_buf_puts(b, ", ");
}

/* A name in quotes: table and column names are not always plain words. */
static bool q(hc_buf * b, const char *name)
{
	return hc_buf_puts(b, "\"") && hc_buf_puts(b, name) && hc_buf_puts(b, "\"");
}

static bool put_num(hc_buf * b, int i)
{
	char num[8];
	int n = snprintf(num, sizeof(num), "%d", i);

	return n > 0 && n < (int)sizeof(num) && hc_buf_puts(b, num);
}

/* json_extract(<alias>payload, '$.key'): the value of a wire key. */
static bool jx(hc_buf * b, const char *alias, const char *key)
{
	return hc_buf_puts(b, "json_extract(") && hc_buf_puts(b, alias)
		&& hc_buf_puts(b, "payload, '$.") && hc_buf_puts(b, key)
		&& hc_buf_puts(b, "')");
}

/* json_type(<alias>payload, '$.key') IS NOT NULL: the key is carried. */
static bool carried(hc_buf * b, const char *alias, const char *key)
{
	return hc_buf_puts(b, "json_type(") && hc_buf_puts(b, alias)
		&& hc_buf_puts(b, "payload, '$.") && hc_buf_puts(b, key)
		&& hc_buf_puts(b, "') IS NOT NULL");
}

/* s.type = 'a', or s.type IN ('a', 'b'): the events a subquery scans. */
static bool type_list(hc_buf * b, const d_rec_t * r, const int *evs, int n)
{
	if(n == 1) {
		return hc_buf_puts(b, "s.type = '") && hc_buf_puts(b, r->ev[evs[0]]->type)
			&& hc_buf_puts(b, "'");
	}
	if(!hc_buf_puts(b, "s.type IN (")) {
		return false;
	}
	for(int i = 0; i < n; i++) {
		if(!hc_buf_puts(b, (i == 0) ? "'" : ", '") || !hc_buf_puts(b, r->ev[evs[i]]->type)
			|| !hc_buf_puts(b, "'")) {
			return false;
		}
	}
	return hc_buf_putc(b, ')');
}

/* The placeholder the key is matched against: r.k0… (the event row) or the
 * target table's own column. */
static bool key_side(hc_buf * b, const d_rec_t * r, bool on_r, int k)
{
	if(on_r) {
		return hc_buf_puts(b, "r.k") && put_num(b, k);
	}
	return q(b, r->tab->name) && hc_buf_putc(b, '.') && q(b, r->key_col[k]);
}

/* One event's key, matched on the alias s. */
static bool key_of(hc_buf * b, const d_rec_t * r, bool on_r, int e)
{
	for(int k = 0; k < r->n_key; k++) {
		if((k > 0 && !hc_buf_puts(b, " AND ")) || !jx(b, "s.", r->key_prop[e][k])
			|| !hc_buf_puts(b, " = ") || !key_side(b, r, on_r, k)) {
			return false;
		}
	}
	return true;
}

/* The key of the table as the events evs name it, matched on the alias s:
 * one match when they all name it alike, else one per event. */
static bool key_pred(hc_buf * b, const d_rec_t * r, bool on_r, const int *evs,
	int n)
{
	bool alike = true;

	for(int i = 1; i < n && alike; i++) {
		alike = same_key(r, evs[0], evs[i]);
	}
	if(!alike && !hc_buf_putc(b, '(')) {
		return false;
	}
	const int n_out = alike ? 1 : n; /* named alike: one match serves them all */
	for(int i = 0; i < n_out; i++) {
		if(i > 0 && !hc_buf_puts(b, " OR ")) {
			return false;
		}
		if(!alike) {
			if(!hc_buf_puts(b, "(s.type = '") || !hc_buf_puts(b, r->ev[evs[i]]->type)
				|| !hc_buf_puts(b, "' AND ")) {
				return false;
			}
		}
		if(!key_of(b, r, on_r, evs[i])) {
			return false;
		}
		if(!alike && !hc_buf_putc(b, ')')) {
			return false;
		}
	}
	return alike || hc_buf_putc(b, ')');
}

/* The latest of the key's events, in (hlc, dev, seq) order: the stamp of
 * the delete (a soft table) or a 1 standing for "it is the delete", and
 * nothing when the latest carries fields. */
static bool latest(hc_buf * b, const d_rec_t * r, bool on_r, bool stamp)
{
	int evs[D_MAX_SRC + 1];
	const int n = r->n_src + 1; /* the caller makes sure the delete is there */

	for(int i = 0; i < n; i++) {
		evs[i] = i;
	}
	if(!hc_buf_puts(b, "(SELECT CASE s.type WHEN '") || !hc_buf_puts(b, r->ev[r->n_src]->type)
		|| !hc_buf_puts(b, "' THEN ") || !hc_buf_puts(b, stamp ? "s.hlc" : "1")
		|| !hc_buf_puts(b, " END FROM event s WHERE ") || !type_list(b, r, evs, n)
		|| !hc_buf_puts(b, " AND ") || !key_pred(b, r, on_r, evs, n)) {
		return false;
	}
	return hc_buf_puts(b, ORDER);
}

/* The value of a property as SQL: scalars through json_extract, raw JSON,
 * lists and objects as their JSON text (the -> operator), a nested object
 * bound to a column by the id inside it. */
static bool value(hc_buf * b, const d_prop_t * p, char *err, size_t errsz)
{
	const int t = p->schema->type;

	if(t == D_S_OBJECT && p->hc_column[0] != '\0') {
		return hc_buf_puts(b, "json_extract(s.payload, '$.") && hc_buf_puts(b, p->name)
			&& hc_buf_puts(b, ".id')");
	}
	if(t == D_S_ARRAY || t == D_S_OBJECT || t == D_S_RAW) {
		/* the JSON text of the value; an explicit null is nothing (the ->
		 * operator of the engine gives the text 'null' for one) */
		return hc_buf_puts(b, "CASE WHEN json_type(s.payload, '$.") && hc_buf_puts(b, p->name)
			&& hc_buf_puts(b, "') = 'null' THEN NULL ELSE s.payload -> '$.")
			&& hc_buf_puts(b, p->name) && hc_buf_puts(b, "' END");
	}
	if(t == D_S_STRING || t == D_S_INT || t == D_S_BOOL) {
		return jx(b, "s.", p->name);
	}
	snprintf(err, errsz, "property %s is of a kind SQL cannot take", p->name);
	return false;
}

/* The WHERE of a column's events: its types, its key and the carriers of
 * the property. */
static bool column_filter(hc_buf * b, const d_rec_t * r, int c,
	const int *evs, int n, bool on_r)
{
	bool ok = hc_buf_puts(b, " FROM event s WHERE ") && type_list(b, r, evs, n)
		&& hc_buf_puts(b, " AND ") && key_pred(b, r, on_r, evs, n);

	/* what carries it: each event with its own property test, the list as
	 * a whole in parentheses — an OR binds looser than the ANDs around it */
	ok = ok && hc_buf_puts(b, " AND ");
	if(n > 1) {
		ok = ok && hc_buf_putc(b, '(');
	}
	for(int i = 0; ok && i < n; i++) {
		const d_prop_t *p = find_prop(r->ev[evs[i]], r->tab->cols[c].name);
		ok = hc_buf_puts(b, (i == 0) ? "" : " OR ");
		if(n > 1) {
			ok = ok && hc_buf_puts(b, "(s.type = '") && hc_buf_puts(b, r->ev[evs[i]]->type)
				&& hc_buf_puts(b, "' AND ");
		}
		ok = ok && carried(b, "s.", p->name);
		if(n > 1) {
			ok = ok && hc_buf_putc(b, ')');
		}
	}
	if(n > 1) {
		ok = ok && hc_buf_putc(b, ')');
	}
	return ok;
}

/* One written column of the select list: a subquery over the events that
 * carry it, the latest first. A fault says which (err). */
static bool column_value(hc_buf * b, const d_rec_t * r, int c, char *err,
	size_t errsz)
{
	int evs[D_MAX_SRC];
	const int n = column_sources(r, c, evs);
	bool ok;

	if(n == 0) {
		snprintf(err, errsz, "column %s of %s is written by nothing", r->tab->cols[c].name,
			r->tab->name);
		return false;
	}
	ok = hc_buf_puts(b, ",\n\t(SELECT ");
	if(n == 1) {
		ok = ok && value(b, find_prop(r->ev[evs[0]], r->tab->cols[c].name), err, errsz);
	}
	else {
		/* the column from more than one event: from the latest of them */
		ok = ok && hc_buf_puts(b, "CASE s.type");
		for(int i = 0; ok && i < n; i++) {
			ok = hc_buf_puts(b, " WHEN '") && hc_buf_puts(b, r->ev[evs[i]]->type)
				&& hc_buf_puts(b, "' THEN ")
				&& value(b, find_prop(r->ev[evs[i]], r->tab->cols[c].name), err, errsz);
		}
		ok = ok && hc_buf_puts(b, " END");
	}
	return ok && column_filter(b, r, c, evs, n, true) && hc_buf_puts(b, ORDER);
}

/* The key of the event being folded, as the row r: FROM (SELECT
 * json_extract(payload, '$.id') AS k0 … FROM event WHERE dev = ?1 AND
 * seq = ?2) AS r, the key as the event names it. */
static bool event_row(hc_buf * b, const d_rec_t * r, int e)
{
	if(!hc_buf_puts(b, "FROM (SELECT ")) {
		return false;
	}
	for(int k = 0; k < r->n_key; k++) {
		if(!sep(b, k > 0) || !jx(b, "", r->key_prop[e][k]) || !hc_buf_puts(b, " AS k")
			|| !put_num(b, k)) {
			return false;
		}
	}
	return hc_buf_puts(b, " FROM event WHERE dev = ?1 AND seq = ?2) AS r");
}

/* (SELECT json_extract(payload, '$.id')[, …] FROM event WHERE dev = ?1 AND
 * seq = ?2): the key of the event being folded, as a value. */
static bool event_key(hc_buf * b, const d_rec_t * r, int e)
{
	if(!hc_buf_puts(b, "(SELECT ")) {
		return false;
	}
	for(int k = 0; k < r->n_key; k++) {
		if(!sep(b, k > 0) || !jx(b, "", r->key_prop[e][k])) {
			return false;
		}
	}
	return hc_buf_puts(b, " FROM event WHERE dev = ?1 AND seq = ?2)");
}

/* The key columns of the target table, as "table"."column". */
static bool table_key(hc_buf * b, const d_rec_t * r, bool parens)
{
	if(parens && !hc_buf_putc(b, '(')) {
		return false;
	}
	for(int k = 0; k < r->n_key; k++) {
		if(!sep(b, k > 0) || !q(b, r->tab->name) || !hc_buf_putc(b, '.')
			|| !q(b, r->key_col[k])) {
			return false;
		}
	}
	return !parens || hc_buf_putc(b, ')');
}

/* ─────────────────────────── the statements ─────────────────────────── */

/* The columns of the insert, and the select list that fills them, written
 * side by side so they cannot drift apart. */
static bool upsert_lists(hc_buf * cols, hc_buf * sel, const d_rec_t * r,
	int *n_written, char *err, size_t errsz)
{
	bool ok = true;

	for(int k = 0; ok && k < r->n_key; k++) {
		ok = sep(cols, k > 0) && q(cols, r->key_col[k]) && sep(sel, k > 0)
			&& hc_buf_puts(sel, "r.k") && put_num(sel, k);
	}
	for(int c = 0; ok && c < r->tab->n_cols; c++) {
		if(is_written(r, c)) {
			ok = sep(cols, cols->len > 0u) && q(cols, r->tab->cols[c].name)
				&& column_value(sel, r, c, err, errsz);
			(*n_written)++;
		}
	}
	if(ok && r->soft && r->has_del) {
		ok = sep(cols, cols->len > 0u) && q(cols, "deleted_at")
			&& hc_buf_puts(sel, ",\n\t") && latest(sel, r, true, true);
	}
	return ok;
}

static bool upsert_tail(hc_buf * out, const d_rec_t * r, int n_written,
	bool snap)
{
	bool ok = hc_buf_puts(out, "\nON CONFLICT (");

	for(int k = 0; ok && k < r->n_key; k++) {
		ok = sep(out, k > 0) && q(out, r->key_col[k]);
	}
	if(!ok) {
		return false;
	}
	if(n_written == 0 && (!r->soft || !r->has_del)) {
		return hc_buf_puts(out, ") DO NOTHING;\n\n"); /* a table of keys alone */
	}
	ok = hc_buf_puts(out, ") DO UPDATE SET ");
	bool any = false;
	for(int c = 0; ok && c < r->tab->n_cols; c++) {
		if(is_written(r, c)) {
			ok = sep(out, any) && q(out, r->tab->cols[c].name)
				&& hc_buf_puts(out, " = ");
			if(snap) {
				int evs[D_MAX_SRC];
				const int n = column_sources(r, c, evs);
				ok = ok && hc_buf_puts(out, "CASE WHEN EXISTS (SELECT 1");
				ok = ok && column_filter(out, r, c, evs, n, false)
					&& hc_buf_puts(out, ") THEN excluded.")
					&& q(out, r->tab->cols[c].name)
					&& hc_buf_puts(out, " ELSE ") && q(out, r->tab->cols[c].name)
					&& hc_buf_puts(out, " END");
			}
			else {
				ok = ok && hc_buf_puts(out, "excluded.") && q(out, r->tab->cols[c].name);
			}
			any = true;
		}
	}
	if(ok && r->soft && r->has_del) {
		ok = sep(out, any)
			&& hc_buf_puts(out, "\"deleted_at\" = excluded.\"deleted_at\"");
	}
	return ok && hc_buf_puts(out, ";\n\n");
}

static bool emit_upsert(hc_buf * out, const d_rec_t * r, int e, bool snap,
	char *err, size_t errsz)
{
	hc_buf cols, sel;
	int n_written = 0;
	bool ok = hc_buf_init(&cols, 1024u) && hc_buf_init(&sel, 4096u);

	if(ok) {
		ok = hc_buf_puts(out, "-- hc: ") && hc_buf_puts(out, r->ev[e]->type)
			&& hc_buf_puts(out, "\nINSERT INTO ") && q(out, r->tab->name)
			&& upsert_lists(&cols, &sel, r, &n_written, err, errsz)
			&& hc_buf_puts(out, " (") && hc_buf_putb(out, cols.data, cols.len)
			&& hc_buf_puts(out, ")\nSELECT ") && hc_buf_putb(out, sel.data, sel.len)
			&& hc_buf_putc(out, '\n') && event_row(out, r, e);
	}
	if(ok && !r->soft && r->has_del) {
		/* a link or key-value table: the row exists while the latest event carries fields */
		ok = hc_buf_puts(out, "\nWHERE ") && latest(out, r, true, false)
			&& hc_buf_puts(out, " IS NULL");
	}
	else if(ok) {
		/* the engine wants a WHERE clause in front of an upsert clause that
		 * follows a select (its parsing rule), even an empty one */
		ok = hc_buf_puts(out, "\nWHERE true");
	}
	ok = ok && upsert_tail(out, r, n_written, snap);
	hc_buf_free(&cols);
	hc_buf_free(&sel);
	return ok;
}

static bool emit_delete(hc_buf * out, const d_rec_t * r)
{
	const int del = r->n_src; /* the delete event */
	const bool many = (r->n_key > 1);
	bool ok = hc_buf_puts(out, "-- hc: ") && hc_buf_puts(out, r->ev[del]->type)
		&& hc_buf_putc(out, '\n');

	if(r->soft) {
		ok = ok && hc_buf_puts(out, "UPDATE ") && q(out, r->tab->name)
			&& hc_buf_puts(out, " SET \"deleted_at\" = ") && latest(out, r, false, true);
	}
	else {
		ok = ok && hc_buf_puts(out, "DELETE FROM ") && q(out, r->tab->name);
	}
	ok = ok && hc_buf_puts(out, "\nWHERE ") && table_key(out, r, many)
		&& hc_buf_puts(out, " = ") && event_key(out, r, del);
	if(!r->soft) {
		ok = ok && hc_buf_puts(out, " AND ") && latest(out, r, false, false)
			&& hc_buf_puts(out, " IS NOT NULL");
	}
	return ok && hc_buf_puts(out, ";\n\n");
}

/* One expression index per distinct way a record event names its key: what
 * the statements above seek with. */
static bool same_shape(const d_rec_t * a, int ea, const d_rec_t * b, int eb)
{
	if(a->n_key != b->n_key) {
		return false;
	}
	for(int k = 0; k < a->n_key; k++) {
		if(strcmp(a->key_prop[ea][k], b->key_prop[eb][k]) != 0) {
			return false;
		}
	}
	return true;
}

/* The number of a table's events, field carriers and delete together. */
static int n_events(const d_rec_t * r)
{
	return r->n_src + (r->has_del ? 1 : 0);
}

/* Whether an earlier record event — in an earlier table, or earlier in the
 * same one — already names its key this way. */
static bool shape_seen(const d_rec_t * recs, int table, int e)
{
	for(int j = 0; j <= table; j++) {
		const int m = (j < table) ? n_events(&recs[j]) : e;
		for(int f = 0; f < m; f++) {
			if(same_shape(&recs[j], f, &recs[table], e)) {
				return true;
			}
		}
	}
	return false;
}

static bool emit_indexes(hc_buf * out, const d_rec_t * recs, int n_recs)
{
	if(!hc_buf_puts(out, "-- hc: objects\n")) {
		return false;
	}
	for(int i = 0; i < n_recs; i++) {
		const int n = n_events(&recs[i]);
		for(int e = 0; e < n; e++) {
			if(shape_seen(recs, i, e)) {
				continue;
			}
			if(!hc_buf_puts(out, "CREATE INDEX IF NOT EXISTS \"idx_event_key_")) {
				return false;
			}
			for(int k = 0; k < recs[i].n_key; k++) {
				if((k > 0 && !hc_buf_puts(out, "_"))
					|| !hc_buf_puts(out, recs[i].key_prop[e][k])) {
					return false;
				}
			}
			if(!hc_buf_puts(out, "\" ON event (type")) {
				return false;
			}
			for(int k = 0; k < recs[i].n_key; k++) {
				if(!hc_buf_puts(out, ", ") || !jx(out, "", recs[i].key_prop[e][k])) {
					return false;
				}
			}
			if(!hc_buf_puts(out, ");\n")) {
				return false;
			}
		}
	}
	return hc_buf_puts(out, "\n");
}

/* Every table but the log and the two the fold leaves alone. */
static bool emit_rebuild(hc_buf * out, const d_ctx_t * schema)
{
	if(!hc_buf_puts(out, "-- hc: rebuild\n")) {
		return false;
	}
	for(int i = 0; i < schema->n_tables; i++) {
		const char *n = schema->tables[i].name;
		if(strcmp(n, "event") == 0 || strcmp(n, "blob") == 0
			|| strcmp(n, "projection_cache") == 0
			|| strcmp(n, "snapshot_boundary") == 0
			|| strcmp(n, "snapshot_stock") == 0
			|| strcmp(n, "snapshot_meta") == 0) {
			continue;
		}
		if(!hc_buf_puts(out, "DELETE FROM ") || !q(out, n) || !hc_buf_puts(out, ";\n")) {
			return false;
		}
	}
	return true;
}

/* A column nothing can leave empty must be filled by what writes it: no
 * property that binds to it may be nullable, and one event at least must
 * require its property — else the fold of a good event fails on it. */
static bool check_not_null(const d_rec_t * r, char *err, size_t errsz)
{
	for(int c = 0; c < r->tab->n_cols; c++) {
		const d_col_t *col = &r->tab->cols[c];
		int src[D_MAX_SRC];
		const int n = column_sources(r, c, src);
		if(!col->not_null || col->pk || n == 0) {
			continue;
		}
		bool required = false;
		for(int i = 0; i < n; i++) {
			const d_prop_t *p = find_prop(r->ev[src[i]], col->name);
			if(p->schema->nullable) {
				snprintf(err, errsz, "property %s of %s may be null and %s.%s is NOT NULL",
					p->name, r->ev[src[i]]->type, r->tab->name, col->name);
				return false;
			}
			required = required || p->required;
		}
		if(!required) {
			snprintf(err, errsz, "%s.%s is NOT NULL and no event that writes it requires"
				" its property", r->tab->name, col->name);
			return false;
		}
	}
	return true;
}

static bool emit_records(const d_ctx_t * schema, const d_evctx_t * events,
	hc_buf * out, bool snap, char *err, size_t errsz)
{
	assert(schema != NULL);
	assert(events != NULL);
	assert(out != NULL);
	assert(errsz > 0);

	d_rec_t *recs = calloc((size_t)schema->n_tables + 1u, sizeof(*recs));
	if(recs == NULL) {
		snprintf(err, errsz, "out of memory");
		return false;
	}
	int n_recs = 0;
	bool ok = hc_buf_puts(out,
		"-- hc_records.sql — generated by defgen (D49) from the column bindings of\n"
		"-- core/events/*.json. Do not edit; run the generator.\n"
		"--\n"
		"-- What the *.upsert, *.delete and hcFields events do to their record\n"
		"-- tables, and nothing else: the other event types are projected by hand\n"
		"-- in core/projections.sql. Every statement recomputes the row the event\n"
		"-- names from the log — keeping what a snapshot baseline left in the row\n"
		"-- for fields no event after the boundary carries — so the result does not\n"
		"-- depend on the order events arrive in. ?1 is the device of the event,\n"
		"-- ?2 its sequence.\n\n");
	for(int i = 0; ok && i < events->n_events; i++) {
		const d_event_t *ev = &events->events[i];
		if(is_record_event(ev)) {
			ok = note_record(recs, &n_recs, schema, ev, err, errsz);
		}
	}
	for(int i = 0; ok && i < n_recs; i++) {
		recs[i].soft = has_deleted_at(recs[i].tab);
		ok = record_key(&recs[i], err, errsz) && check_not_null(&recs[i], err, errsz);
	}
	ok = ok && emit_indexes(out, recs, n_recs);
	for(int i = 0; ok && i < n_recs; i++) {
		ok = !recs[i].has_del || emit_delete(out, &recs[i]);
		for(int e = 0; ok && e < recs[i].n_src; e++) {
			ok = emit_upsert(out, &recs[i], e, snap, err, errsz);
		}
	}
	ok = ok && emit_rebuild(out, schema);
	if(!ok && err[0] == '\0') {
		snprintf(err, errsz, "out of memory writing the record projections");
	}
	free(recs);
	return ok;
}

bool dsql_emit_records(const d_ctx_t * schema, const d_evctx_t * events,
	hc_buf * out, char *err, size_t errsz)
{
	return emit_records(schema, events, out, false, err, errsz);
}

bool dsql_emit_records_snap(const d_ctx_t * schema, const d_evctx_t * events,
	hc_buf * out, char *err, size_t errsz)
{
	return emit_records(schema, events, out, true, err, errsz);
}

/* ─────────────────────────── the embedded text ─────────────────────────── */

/* One text as the array of its lines — a string literal each — and their
 * number: the store joins them (hc_sql_join). One long literal is not an
 * option, for the standard promises a compiler no more than 4,095
 * characters in one (and -Wpedantic says so). Backslash, quote and
 * question mark are escaped; the UTF-8 of the comments passes on. */
static bool emit_lines(hc_buf * out, const char *name, const char *text,
	size_t len)
{
	hc_buf esc;
	size_t lines = 0;
	bool ok = hc_buf_init(&esc, 1024u);

	if(ok) {
		ok = hc_buf_puts(out, "const char *const ") && hc_buf_puts(out, name)
			&& hc_buf_puts(out, "[] = {\n");
	}
	for(size_t i = 0; ok && i <= len; i++) {
		const bool last = (i == len);
		const char c = last ? '\n' : text[i];
		if(c != '\n') {
			if(c == '\\' || c == '"' || c == '?') {
				ok = hc_buf_putc(&esc, '\\');
			}
			ok = ok && hc_buf_putc(&esc, c);
			continue;
		}
		if(last && esc.len == 0u) {
			break; /* the text ended with its newline: nothing is pending */
		}
		ok = hc_buf_puts(out, "\t\"") && hc_buf_putb(out, esc.data, esc.len)
			&& hc_buf_puts(out, "\\n\",\n");
		esc.len = 0u;
		lines++;
	}
	if(ok) {
		char tail[64];
		(void)snprintf(tail, sizeof(tail), "};\nconst size_t %s_lines = %u;\n\n", name,
			(unsigned)lines);
		ok = hc_buf_puts(out, tail);
	}
	hc_buf_free(&esc);
	return ok;
}

bool dsql_emit_embed(const char *dir, const char *schema_sql, size_t schema_len,
	const char *records_sql, size_t records_len,
	const char *records_snap_sql, size_t records_snap_len,
	const char *projections_sql, size_t projections_len,
	const char *projections_snap_sql, size_t projections_snap_len,
	char *err, size_t errsz)
{
	hc_buf h, c;
	char path[512];
	bool ok = hc_buf_init(&h, 1024u) && hc_buf_init(&c, 64u * 1024u);

	if(ok) {
		ok = hc_buf_puts(&h,
			"/* hc_sql.h — generated by defgen (D49). Do not edit; run the generator.\n"
			" *\n"
			" * The SQL the store executes, as text (the NDK's compiler takes no\n"
			" * #embed, 12 §5): the physical schema, the record projections derived\n"
			" * from the column bindings (hc_records.sql, in this directory to read)\n"
			" * and the hand-written projections (core/projections.sql, and the\n"
			" * baseline-aware variants of core/projections_snap.sql). Each is the\n"
			" * array of its lines, a string literal each (the standard promises no\n"
			" * more than 4,095 characters in one); hc_sql_join makes a text of it.\n"
			" */\n"
			"#ifndef HC_SQL_H\n"
			"#define HC_SQL_H\n\n"
			"#include <stddef.h>\n\n")
			&& hc_buf_puts(&c,
			"/* hc_sql.c — generated by defgen (D49). Do not edit; run the generator. */\n\n"
			"#include \"hc_sql.h\"\n\n")
			&& emit_lines(&c, "hc_schema_sql", schema_sql, schema_len)
			&& emit_lines(&c, "hc_records_sql", records_sql, records_len)
			&& emit_lines(&c, "hc_records_snap_sql", records_snap_sql,
				records_snap_len)
			&& emit_lines(&c, "hc_projections_sql", projections_sql, projections_len)
			&& emit_lines(&c, "hc_projections_snap_sql", projections_snap_sql,
				projections_snap_len)
			&& hc_buf_puts(&h,
			"extern const char *const hc_schema_sql[];\n"
			"extern const size_t hc_schema_sql_lines;\n"
			"extern const char *const hc_records_sql[];\n"
			"extern const size_t hc_records_sql_lines;\n"
			"extern const char *const hc_records_snap_sql[];\n"
			"extern const size_t hc_records_snap_sql_lines;\n"
			"extern const char *const hc_projections_sql[];\n"
			"extern const size_t hc_projections_sql_lines;\n\n"
			"extern const char *const hc_projections_snap_sql[];\n"
			"extern const size_t hc_projections_snap_sql_lines;\n\n"
			"#endif /* HC_SQL_H */\n");
	}
	if(ok) {
		snprintf(path, sizeof(path), "%s/hc_sql.h", dir);
		ok = d_write_file(path, h.data, h.len, err, errsz);
	}
	if(ok) {
		snprintf(path, sizeof(path), "%s/hc_sql.c", dir);
		ok = d_write_file(path, c.data, c.len, err, errsz);
	}
	if(!ok && err[0] == '\0') {
		snprintf(err, errsz, "out of memory embedding the SQL");
	}
	hc_buf_free(&h);
	hc_buf_free(&c);
	return ok;
}
