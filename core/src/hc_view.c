/* hc_view.c — see hc_view.h. */

#include "hc_view.h"

#include "hc_i18n.h"
#include "hc_money.h"

#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIEW_TEXT_MAX 256u
#define VIEW_RANK_EN 1000
#define VIEW_RANK_ANY 2000
#define VIEW_RANK_ALIAS 3000
#define VIEW_RANK_NONE 4000

/* ─────────────────────────── names and locales ─────────────────────────── */

static int lang_rank(const hc_view_query *q, const char *lang)
{
	for(size_t i = 0; i < q->n_langs && i < HC_VIEW_LANGS_MAX; i++) {
		if(strcmp(q->langs[i], lang) == 0) {
			return (int)i;
		}
	}
	if(strcmp(lang, "en") == 0) {
		return VIEW_RANK_EN;
	}
	return VIEW_RANK_ANY;
}

typedef struct {
	const hc_view_query *q;
	hc_arena *a;
	int best;
	const char *lang;
	const char *text;
	bool failed;
} name_ctx;

static bool name_row(void *v, hc_stmt *st)
{
	name_ctx *c = v;
	const char *lang = hc_stmt_text(st, 0);
	const char *text = hc_stmt_text(st, 1);

	if(lang == NULL || text == NULL) {
		return true;
	}
	const int rank = lang_rank(c->q, lang);
	if(rank >= c->best) {
		return true;
	}
	const char *l = hc_arena_strdup(c->a, lang, strlen(lang));
	const char *t = hc_arena_strdup(c->a, text, strlen(text));
	if(l == NULL || t == NULL) {
		c->failed = true;
		return false;
	}
	c->best = rank;
	c->lang = l;
	c->text = t;
	return true;
}

/* The name of one record in the caller's locales (09 §4), or its id when
 * it has none. */
static bool lookup_name(hc_store *s, const hc_view_query *q, hc_arena *a,
	const char *entity, const char *id, const char **name, const char **lang)
{
	static const char SQL[] =
		"SELECT lang, text FROM translation"
		" WHERE entity = ?1 AND entity_id = ?2 AND field = 'name' ORDER BY lang";
	name_ctx c;
	const char *args[2] = { entity, id };

	memset(&c, 0, sizeof(c));
	c.q = q;
	c.a = a;
	c.best = VIEW_RANK_NONE;
	if(!hc_store_read(s, SQL, args, 2, name_row, &c) || c.failed) {
		return false;
	}
	if(c.text == NULL) {
		*name = hc_arena_strdup(a, id, strlen(id));
		*lang = hc_arena_strdup(a, "", 0);
		return *name != NULL && *lang != NULL;
	}
	*name = c.text;
	*lang = c.lang;
	return true;
}

/* A kind's name, including the names of the kinds merged into it (02 §3.1). */
static bool lookup_kind_name(hc_store *s, const hc_view_query *q, hc_arena *a,
	const char *id, const char **name, const char **lang)
{
	static const char SQL[] =
		"SELECT t.lang, t.text FROM translation t"
		" JOIN kind k ON k.id = t.entity_id"
		" WHERE t.entity = 'kind' AND t.field = 'name' AND k.deleted_at IS NULL"
		"   AND (t.entity_id = ?1 OR t.entity_id IN"
		"        (SELECT r.old_id FROM kind_redirect r WHERE r.kind_id = ?1))"
		" ORDER BY t.lang";
	name_ctx c;
	const char *args[1] = { id };

	memset(&c, 0, sizeof(c));
	c.q = q;
	c.a = a;
	c.best = VIEW_RANK_NONE;
	if(!hc_store_read(s, SQL, args, 1u, name_row, &c) || c.failed) {
		return false;
	}
	if(c.text == NULL) {
		*name = hc_arena_strdup(a, id, strlen(id));
		*lang = hc_arena_strdup(a, "", 0);
		return *name != NULL && *lang != NULL;
	}
	*name = c.text;
	*lang = c.lang;
	return true;
}

static bool copy_str(char *dst, size_t cap, const char *src)
{
	const size_t len = strlen(src);

	if(len + 1u > cap) {
		return false;
	}
	memcpy(dst, src, len + 1u);
	return true;
}

/* ─────────────────────────── kinds and locations ─────────────────────────── */

typedef struct {
	long long total;
} count_ctx;

static bool count_row(void *v, hc_stmt *st)
{
	count_ctx *c = v;

	c->total = hc_stmt_int(st, 0);
	return true;
}

static bool count_query(hc_store *s, const char *sql, long long *out)
{
	count_ctx c = { 0 };

	if(!hc_store_read(s, sql, NULL, 0, count_row, &c)) {
		return false;
	}
	*out = c.total;
	return true;
}

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_kind *rows;
	size_t n, limit;
	bool failed;
} kind_ctx;

static bool kind_row(void *v, hc_stmt *st)
{
	kind_ctx *c = v;
	const char *id, *unit, *tracking;
	char id_buf[HC_ID_TEXT];

	if(c->n >= c->limit) {
		return true;
	}
	id = hc_stmt_text(st, 0);
	unit = hc_stmt_text(st, 1);
	tracking = hc_stmt_text(st, 2);
	if(id == NULL || unit == NULL || tracking == NULL
		|| !copy_str(id_buf, sizeof(id_buf), id)) {
		c->failed = true;
		return false;
	}
	hc_view_kind *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = hc_arena_strdup(c->a, id, strlen(id));
	r->base_unit = hc_arena_strdup(c->a, unit, strlen(unit));
	r->tracking = hc_arena_strdup(c->a, tracking, strlen(tracking));
	r->on_hand = hc_stmt_int(st, 3);
	r->places = (size_t)hc_stmt_int(st, 4);
	const char *pc = hc_stmt_text(st, 5);
	const char *pid = hc_stmt_text(st, 6);
	const char *place = pc != NULL ? pc : "";
	if(pid != NULL && pid[0] != '\0') {
		char pid_buf[HC_ID_TEXT];
		const char *nm = NULL, *nlang = NULL;
		if(!copy_str(pid_buf, sizeof(pid_buf), pid)
			|| !lookup_name(c->s, c->q, c->a, "location", pid_buf,
				&nm, &nlang)) {
			c->failed = true;
			return false;
		}
		if(nm != NULL && nlang != NULL && nlang[0] != '\0') place = nm;
	}
	r->place_name = hc_arena_strdup(c->a, place, strlen(place));
	if(r->id == NULL || r->base_unit == NULL || r->tracking == NULL
		|| r->place_name == NULL
		|| !lookup_kind_name(c->s, c->q, c->a, id_buf, &r->name, &r->name_lang)) {
		c->failed = true;
		return false;
	}
	c->n++;
	return true;
}

static bool catf(char *out, size_t cap, size_t *used, const char *fmt, ...)
{
	va_list ap;
	int w;

	if(*used >= cap) {
		return false;
	}
	va_start(ap, fmt);
	w = vsnprintf(out + *used, cap - *used, fmt, ap);
	va_end(ap);
	if(w < 0 || (size_t)w >= cap - *used) {
		return false;
	}
	*used += (size_t)w;
	return true;
}

/* The kinds page, ordered by the name the caller's locales pick (09 §4),
 * then the id, so the list reads like a catalog rather than an id table. */
static bool kind_page_sql(char *sql, size_t cap, const hc_view_query *q,
	const char **args, size_t *n_args, size_t limit, size_t offset)
{
	size_t used = 0, n = 0;

	bool ok = catf(sql, cap, &used,
		"SELECT k.id, k.base_unit, k.tracking,"
		" (SELECT COALESCE(SUM(sl.qty), 0) FROM stock_level sl"
		"   WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = sl.kind_id),"
		"                 sl.kind_id) = k.id)"
		" + CASE WHEN k.tracking IN ('unit', 'lot+unit') THEN"
		"   (SELECT COUNT(*) FROM unit u"
		"     WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = u.kind_id),"
		"                   u.kind_id) = k.id AND u.deleted_at IS NULL)"
		"   ELSE 0 END,"
		" (SELECT COUNT(*) FROM ("
		"   SELECT sl.location_id AS loc FROM stock_level sl"
		"    WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = sl.kind_id),"
		"                  sl.kind_id) = k.id AND sl.qty <> 0"
		"   UNION"
		"   SELECT u.current_location_id AS loc FROM unit u"
		"    WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = u.kind_id),"
		"                  u.kind_id) = k.id AND u.deleted_at IS NULL"
		"      AND u.current_location_id IS NOT NULL)),"
		" (SELECT l.code FROM stock_level sl"
		"   JOIN location l ON l.id = sl.location_id"
		"   WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = sl.kind_id),"
		"                 sl.kind_id) = k.id AND sl.qty <> 0"
		"     AND l.deleted_at IS NULL ORDER BY l.code LIMIT 1),"
		" (SELECT l.id FROM stock_level sl"
		"   JOIN location l ON l.id = sl.location_id"
		"   WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = sl.kind_id),"
		"                 sl.kind_id) = k.id AND sl.qty <> 0"
		"     AND l.deleted_at IS NULL ORDER BY l.code LIMIT 1)"
		" FROM kind k WHERE k.deleted_at IS NULL"
		"   AND NOT EXISTS (SELECT 1 FROM kind_redirect r WHERE r.old_id = k.id)"
		" ORDER BY COALESCE(");
	for(size_t i = 0; ok && i < q->n_langs && i < HC_VIEW_LANGS_MAX; i++) {
		ok = catf(sql, cap, &used, "%s(SELECT t.text FROM translation t"
			" WHERE t.entity = 'kind' AND t.entity_id = k.id"
			" AND t.field = 'name' AND t.lang = ?%zu LIMIT 1)", (n > 0) ? "," : "",
			n + 1u);
		if(ok) {
			args[n++] = q->langs[i];
		}
	}
	ok = ok && catf(sql, cap, &used, "%s(SELECT t.text FROM translation t"
		" WHERE t.entity = 'kind' AND t.entity_id = k.id"
		" AND t.field = 'name' AND t.lang = ?%zu LIMIT 1)", (n > 0) ? "," : "",
		n + 1u);
	if(ok) {
		args[n++] = "en";
	}
	ok = ok && catf(sql, cap, &used, ",(SELECT t.text FROM translation t"
		" WHERE t.entity = 'kind' AND t.entity_id = k.id"
		" AND t.field = 'name' ORDER BY t.lang LIMIT 1), k.id) COLLATE NOCASE,"
		" k.id LIMIT %zu OFFSET %zu", limit, offset);
	if(ok) {
		*n_args = n;
	}
	return ok;
}

bool hc_view_kinds(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_kind **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT count(*) FROM kind k WHERE k.deleted_at IS NULL"
		" AND NOT EXISTS (SELECT 1 FROM kind_redirect r WHERE r.old_id = k.id)";
	long long total_ll = 0;
	char sql[8192];
	const char *args[HC_VIEW_LANGS_MAX + 1u];
	size_t n_args = 0;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_kind *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	if(!kind_page_sql(sql, sizeof(sql), q, args, &n_args, limit, q->offset)) {
		return false;
	}
	kind_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, args, n_args, kind_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_location *rows;
	size_t n, limit;
	bool failed;
} loc_ctx;

static bool loc_row(void *v, hc_stmt *st)
{
	loc_ctx *c = v;
	const char *id, *code, *parent, *type, *environment;
	char id_buf[HC_ID_TEXT];

	if(c->n >= c->limit) {
		return true;
	}
	id = hc_stmt_text(st, 0);
	code = hc_stmt_text(st, 1);
	parent = hc_stmt_text(st, 3);
	type = hc_stmt_text(st, 4);
	environment = hc_stmt_text(st, 5);
	if(id == NULL || code == NULL || parent == NULL || type == NULL
		|| environment == NULL
		|| !copy_str(id_buf, sizeof(id_buf), id)) {
		c->failed = true;
		return false;
	}
	hc_view_location *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = hc_arena_strdup(c->a, id, strlen(id));
	r->code = hc_arena_strdup(c->a, code, strlen(code));
	r->parent_id = hc_arena_strdup(c->a, parent, strlen(parent));
	r->type = hc_arena_strdup(c->a, type, strlen(type));
	r->environment = hc_arena_strdup(c->a, environment,
		strlen(environment));
	r->is_inbox = (hc_stmt_int(st, 2) != 0);
	if(r->id == NULL || r->code == NULL || r->parent_id == NULL
		|| r->type == NULL || r->environment == NULL
		|| !lookup_name(c->s, c->q, c->a, "location", id_buf, &r->name, &r->name_lang)) {
		c->failed = true;
		return false;
	}
	c->n++;
	return true;
}

bool hc_view_locations(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_location **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT count(*) FROM location WHERE deleted_at IS NULL";
	static const char PAGE_SQL[] =
		"SELECT id, code, is_inbox, COALESCE(parent_id, ''), type,"
		" COALESCE(environment, '')"
		" FROM location WHERE deleted_at IS NULL ORDER BY code LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[320];
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_location *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	loc_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, NULL, 0, loc_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── where a kind is ─────────────────────────── */

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_stock_row *rows;
	size_t n, limit;
	bool failed;
} stock_ctx;

static const char *dup_text(hc_arena *a, const char *text)
{
	return hc_arena_strdup(a, text, strlen(text));
}

static bool stock_row(void *v, hc_stmt *st)
{
	stock_ctx *c = v;
	const char *text[8];
	char loc_buf[HC_ID_TEXT];

	if(c->n >= c->limit) {
		return true;
	}
	for(size_t i = 0; i < 8u; i++) {
		text[i] = hc_stmt_text(st, (int)i);
		if(text[i] == NULL) {
			c->failed = true;
			return false;
		}
	}
	hc_view_stock_row *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->lot_id = dup_text(c->a, text[0]);
	r->unit_id = dup_text(c->a, text[1]);
	r->location_id = dup_text(c->a, text[2]);
	r->location_code = dup_text(c->a, text[3]);
	r->lot_batch = dup_text(c->a, text[4]);
	r->lot_expires_on = dup_text(c->a, text[5]);
	r->unit_serial = dup_text(c->a, text[6]);
	r->unit_status = dup_text(c->a, text[7]);
	r->qty = hc_stmt_int(st, 8);
	if(r->lot_id == NULL || r->unit_id == NULL || r->location_id == NULL
		|| r->location_code == NULL || r->lot_batch == NULL
		|| r->lot_expires_on == NULL || r->unit_serial == NULL
		|| r->unit_status == NULL) {
		c->failed = true;
		return false;
	}
	if(text[2][0] != '\0') {
		if(!copy_str(loc_buf, sizeof(loc_buf), text[2])
			|| !lookup_name(c->s, c->q, c->a, "location", loc_buf,
				&r->location_name, &r->location_name_lang)) {
			c->failed = true;
			return false;
		}
	}
	else {
		r->location_name = dup_text(c->a, "");
		r->location_name_lang = dup_text(c->a, "");
		if(r->location_name == NULL || r->location_name_lang == NULL) {
			c->failed = true;
			return false;
		}
	}
	c->n++;
	return true;
}

bool hc_view_stock(hc_store *s, const hc_view_query *q, const char *kind_id,
	hc_arena *a, const hc_view_stock_row **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT (SELECT count(*) FROM stock_level sl"
		"         WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                          WHERE r.old_id = sl.kind_id), sl.kind_id)"
		"             = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                          WHERE r.old_id = ?1), ?1)"
		"           AND sl.qty <> 0)"
		" + (SELECT count(*) FROM unit u"
		"     WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                      WHERE r.old_id = u.kind_id), u.kind_id)"
		"         = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                      WHERE r.old_id = ?1), ?1)"
		"       AND u.deleted_at IS NULL)";
	static const char PAGE_SQL[] =
		"SELECT lot_id, unit_id, location_id, location_code,"
		" lot_batch, lot_expires_on, unit_serial, unit_status, qty FROM ("
		" SELECT sl.lot_id AS lot_id, '' AS unit_id,"
		"   sl.location_id AS location_id,"
		"   COALESCE(l.code, '') AS location_code, sl.qty AS qty,"
		"   COALESCE(lo.batch_code, '') AS lot_batch,"
		"   COALESCE(lo.expires_on, '') AS lot_expires_on,"
		"   '' AS unit_serial, '' AS unit_status"
		" FROM stock_level sl"
		" LEFT JOIN location l ON l.id = sl.location_id"
		" LEFT JOIN lot lo ON lo.id = sl.lot_id"
		" WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = sl.kind_id),"
		"               sl.kind_id) = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                                       WHERE r.old_id = ?1), ?1)"
		"   AND sl.qty <> 0"
		" UNION ALL"
		" SELECT '', u.id, COALESCE(u.current_location_id, ''),"
		"   COALESCE(l.code, ''), 1, '', '',"
		"   COALESCE(u.serial, ''), u.status"
		" FROM unit u"
		" LEFT JOIN location l ON l.id = u.current_location_id"
		" WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = u.kind_id),"
		"               u.kind_id) = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                                       WHERE r.old_id = ?1), ?1)"
		"   AND u.deleted_at IS NULL"
		") ORDER BY location_code, lot_id, unit_id LIMIT %zu OFFSET %zu";
	const char *args[1] = { kind_id };
	count_ctx cc = { 0 };
	char sql[2048];
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(kind_id != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!hc_store_read(s, COUNT_SQL, args, 1u, count_row, &cc)) {
		return false;
	}
	*total = (size_t)cc.total;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_stock_row *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	stock_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, args, 1u, stock_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── money overview ─────────────────────────── */

typedef struct {
	hc_store *s;
	hc_arena *a;
	long long preferred_exp;
	bool rates_complete;
	char rate_on[11];
	hc_view_currency_balance *bal;
	size_t n;
} money_ctx;

static int balance_index(money_ctx *c, const char *currency)
{
	for(size_t i = 0; i < c->n; i++) {
		if(strcmp(c->bal[i].currency, currency) == 0) {
			return (int)i;
		}
	}
	if(c->n >= HC_VIEW_CURRENCIES_MAX) {
		return -1;
	}
	hc_view_currency_balance *b = &c->bal[c->n++];
	memset(b, 0, sizeof(*b));
	b->currency = dup_text(c->a, currency);
	return b->currency == NULL ? -1 : (int)(c->n - 1u);
}

static bool money_accounts_row(void *v, hc_stmt *st)
{
	money_ctx *c = v;
	const char *currency = hc_stmt_text(st, 0);
	const char *type = hc_stmt_text(st, 2);

	if(currency == NULL || type == NULL) {
		return true;
	}
	const int i = balance_index(c, currency);
	if(i < 0) return true;
	hc_view_currency_balance *b = &c->bal[i];
	b->exponent = hc_stmt_int(st, 1);
	const long long amount = hc_stmt_int(st, 3);
	if(strcmp(type, "in_transit") == 0) {
		b->locked_minor += amount;
	}
	else if(strcmp(type, "asset") == 0 || strcmp(type, "liability") == 0) {
		b->available_minor += amount;
	}
	return true;
}

static bool count_int_cb(void *v, hc_stmt *st)
{
	*(long long *)v = hc_stmt_int(st, 0);
	return true;
}

static long long setting_int(hc_store *s, const char *key, long long def)
{
	char sql[160], got[64];
	hc_buf b;
	long long v = def;

	(void)snprintf(sql, sizeof(sql), "SELECT value FROM setting WHERE key = '%.80s'", key);
	if(!hc_buf_init(&b, 128u)) return def;
	if(hc_store_dump(s, sql, &b) && b.len > 0 && b.len < sizeof(got)) {
		memcpy(got, b.data, b.len);
		got[b.len] = '\0';
		char *end = NULL;
		long long p = strtoll(got, &end, 10);
		if(end != got) v = p;
	}
	hc_buf_free(&b);
	return v;
}

bool hc_view_money_overview(hc_store *s, const hc_view_query *q,
	const char *today, const char *preferred, hc_arena *a,
	hc_view_money_summary *out)
{
	static const char ACC_SQL[] =
		"SELECT a.currency, c.exponent, a.type, COALESCE(SUM(sp.amount_minor), 0)"
		" FROM account a JOIN currency c ON c.code = a.currency"
		" LEFT JOIN split sp ON sp.account_id = a.id AND sp.deleted_at IS NULL"
		" WHERE a.deleted_at IS NULL"
		" GROUP BY a.id ORDER BY a.currency, a.id";
	hc_view_currency_balance bal[HC_VIEW_CURRENCIES_MAX];
	money_ctx c;
	char pref[8], err[128];
	long long pref_exp = 0;

	(void)q;
	assert(s != NULL);
	assert(today != NULL);
	assert(a != NULL);
	assert(out != NULL);
	memset(out, 0, sizeof(*out));
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.a = a;
	c.bal = bal;
	c.rates_complete = true;
	if(preferred == NULL || preferred[0] == '\0') {
		if(!hc_money_preferred(s, pref, &pref_exp, err, sizeof(err))) {
			return false;
		}
		preferred = pref;
	}
	else if(!hc_money_exponent(s, preferred, &pref_exp)) {
		return false;
	}
	c.preferred_exp = pref_exp;
	if(!hc_store_read(s, ACC_SQL, NULL, 0, money_accounts_row, &c)) {
		return false;
	}
	out->preferred_currency = dup_text(a, preferred);
	out->preferred_exponent = pref_exp;
	out->n_balances = c.n;
	for(size_t i = 0; i < c.n; i++) {
		out->balances[i] = bal[i];
		long long rate = HC_MONEY_RATE_ONE;
		char rate_on[11];
		if(strcmp(bal[i].currency, preferred) == 0) {
			memcpy(rate_on, today, 11u);
		}
		else if(!hc_money_rate(s, bal[i].currency, preferred, today, &rate,
			rate_on, err, sizeof(err))) {
			c.rates_complete = false;
			continue;
		}
		else if(strcmp(rate_on, c.rate_on) > 0) {
			memcpy(c.rate_on, rate_on, 11u);
		}
		out->available_preferred_minor += hc_money_convert(bal[i].available_minor,
			bal[i].exponent, rate, pref_exp);
		out->locked_preferred_minor += hc_money_convert(bal[i].locked_minor,
			bal[i].exponent, rate, pref_exp);
	}
	out->rates_complete = c.rates_complete;
	if(c.rate_on[0] == '\0') {
		memcpy(c.rate_on, today, 11u);
	}
	out->rate_on = dup_text(a, c.rate_on);
	if(out->rate_on == NULL) return false;

	out->flag_days = setting_int(s, "money.locked_flag_days", 30);
	long long open_n = 0;
	if(!hc_store_read(s,
		"SELECT count(*) FROM purchase_order WHERE status IN ('open', 'partially delivered')",
		NULL, 0, count_int_cb, &open_n)) {
		return false;
	}
	out->open_orders = (size_t)open_n;
	char oldest[11] = "";
	if(open_n > 0) {
		long long oldest_days = 0;
		/* read the open orders' dates: the oldest and the flagged count */
		char sql[160];
		(void)snprintf(sql, sizeof(sql),
			"SELECT 'x', COALESCE(MIN(\"on\"), '') FROM purchase_order"
			" WHERE status IN ('open', 'partially delivered')");
		char buf[64];
		hc_buf b;
		if(!hc_buf_init(&b, 128u)) return false;
		bool ok = hc_store_dump(s, sql, &b) && b.len < sizeof(buf);
		if(ok) {
			memcpy(buf, b.data, b.len);
			buf[b.len] = '\0';
			char *tab = strchr(buf, '\t');
			if(tab != NULL) {
				(void)snprintf(oldest, sizeof(oldest), "%.10s", tab + 1);
			}
		}
		hc_buf_free(&b);
		if(!ok) return false;
		oldest_days = hc_money_days_between(oldest, today);
		out->oldest_order_on = dup_text(a, oldest);
		out->oldest_order_days = oldest_days < 0 ? 0 : oldest_days;
		/* flagged: count over the open orders' dates */
		hc_buf fb;
		if(!hc_buf_init(&fb, 256u)) return false;
		if(hc_store_dump(s,
			"SELECT \"on\" FROM purchase_order WHERE status IN ('open', 'partially delivered')",
			&fb)) {
			char *p = fb.data;
			char *end = fb.data + fb.len;
			while(p < end) {
				char *nl = memchr(p, '\n', (size_t)(end - p));
				size_t len = nl != NULL ? (size_t)(nl - p) : (size_t)(end - p);
				if(len >= 10u) {
					char d[11];
					memcpy(d, p, 10u);
					d[10] = '\0';
					const long long days = hc_money_days_between(d, today);
					if(days > out->flag_days) out->flagged_orders++;
				}
				if(nl == NULL) break;
				p = nl + 1;
			}
		}
		hc_buf_free(&fb);
	}
	if(out->oldest_order_on == NULL) {
		out->oldest_order_on = dup_text(a, "");
		if(out->oldest_order_on == NULL) return false;
	}
	return true;
}

bool hc_view_preferred_currency(hc_store *s, char *out, size_t cap)
{
	char cur[8];
	long long exp = 0;
	char err[128];

	if(!hc_money_preferred(s, cur, &exp, err, sizeof(err))) {
		return false;
	}
	const size_t n = strlen(cur);
	if(n + 1u > cap) {
		return false;
	}
	memcpy(out, cur, n + 1u);
	return true;
}

long long hc_view_days_between(const char *from, const char *to)
{
	return hc_money_days_between(from, to);
}

/* ─────────────────────────── conflicts ─────────────────────────── */

typedef struct {
	hc_arena *a;
	hc_view_conflict *rows;
	size_t n, limit;
	bool failed;
} conflict_ctx;

static bool conflict_row(void *v, hc_stmt *st)
{
	conflict_ctx *c = v;

	if(c->n >= c->limit) {
		return true;
	}
	const char *f[8];
	for(int i = 0; i < 8; i++) {
		f[i] = hc_stmt_text(st, i);
		if(f[i] == NULL) {
			c->failed = true;
			return false;
		}
	}
	hc_view_conflict *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = dup_text(c->a, f[0]);
	r->kind = dup_text(c->a, f[1]);
	r->detail = dup_text(c->a, f[2]);
	r->state = dup_text(c->a, f[3]);
	r->choice = dup_text(c->a, f[4]);
	r->note = dup_text(c->a, f[5]);
	r->created_hlc = dup_text(c->a, f[6]);
	r->resolved_hlc = dup_text(c->a, f[7]);
	if(r->id == NULL || r->kind == NULL || r->detail == NULL
		|| r->state == NULL || r->choice == NULL || r->note == NULL
		|| r->created_hlc == NULL || r->resolved_hlc == NULL) {
		c->failed = true;
		return false;
	}
	c->n++;
	return true;
}

bool hc_view_conflicts(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_conflict **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT count(*) FROM conflict WHERE state IN ('open', 'waiting')";
	static const char PAGE_SQL[] =
		"SELECT id, kind, detail, state, COALESCE(choice, ''), COALESCE(note, ''),"
		" COALESCE(created_hlc, ''), COALESCE(resolved_hlc, '') FROM conflict"
		" WHERE state IN ('open', 'waiting')"
		" ORDER BY COALESCE(created_hlc, ''), id LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[512];

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_conflict *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	const int w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	conflict_ctx c;
	memset(&c, 0, sizeof(c));
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, NULL, 0, conflict_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── lookup by name or code ─────────────────────────── */

/* Fold a UTF-8 string with the full Unicode NFKC case folding of ICU4C
 * (09 §5, D55). False when the string is malformed or its folded form does
 * not fit. */
static bool fold_utf8(const char *s, char *out, size_t cap)
{
	return hc_i18n_fold(NULL, s, out, cap);
}

static bool fold_equal(const char *a, const char *b)
{
	char fa[VIEW_TEXT_MAX], fb[VIEW_TEXT_MAX];

	return fold_utf8(a, fa, sizeof(fa)) && fold_utf8(b, fb, sizeof(fb))
		&& strcmp(fa, fb) == 0;
}

typedef struct {
	const hc_view_query *q;
	char qfold[VIEW_TEXT_MAX];
	char best_id[HC_ID_TEXT];
	int best_rank;
	bool failed;
} find_ctx;

static void find_consider(find_ctx *c, const char *id, int rank)
{
	const size_t len = strlen(id);

	if(len >= sizeof(c->best_id)) {
		return;
	}
	if(rank < c->best_rank || (rank == c->best_rank
		&& (c->best_id[0] == '\0' || strcmp(id, c->best_id) < 0))) {
		memcpy(c->best_id, id, len + 1u);
		c->best_rank = rank;
	}
}

static bool find_kind_tr_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *lang = hc_stmt_text(st, 1);
	const char *text = hc_stmt_text(st, 2);

	if(id == NULL || lang == NULL || text == NULL || !fold_equal(text, c->qfold)) {
		return true;
	}
	find_consider(c, id, lang_rank(c->q, lang));
	return true;
}

static bool find_kind_alias_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *value = hc_stmt_text(st, 1);

	if(id != NULL && value != NULL && fold_equal(value, c->qfold)) {
		find_consider(c, id, VIEW_RANK_ALIAS);
	}
	return true;
}

typedef struct {
	char id[HC_ID_TEXT];
	bool found;
} redirect_row;

static bool redirect_row_cb(void *v, hc_stmt *st)
{
	redirect_row *r = v;
	const char *id = hc_stmt_text(st, 0);
	if(id != NULL && strlen(id) < sizeof(r->id)) {
		memcpy(r->id, id, strlen(id) + 1u);
		r->found = true;
	}
	return true;
}

bool hc_view_find_kind(hc_store *s, const hc_view_query *q, const char *text,
	char *id, size_t cap)
{
	static const char NAME_SQL[] =
		"SELECT t.entity_id, t.lang, t.text"
		" FROM translation t JOIN kind k ON k.id = t.entity_id"
		" WHERE t.entity = 'kind' AND t.field = 'name' AND k.deleted_at IS NULL"
		" ORDER BY t.entity_id, t.lang";
	static const char ALIAS_SQL[] =
		"SELECT a.kind_id, a.value FROM kind_alias a JOIN kind k ON k.id = a.kind_id"
		" WHERE a.deleted_at IS NULL AND k.deleted_at IS NULL"
		" ORDER BY a.kind_id, a.id";
	find_ctx c;

	assert(s != NULL);
	assert(q != NULL);
	assert(text != NULL);
	assert(id != NULL);
	memset(&c, 0, sizeof(c));
	c.q = q;
	c.best_rank = VIEW_RANK_NONE;
	if(!fold_utf8(text, c.qfold, sizeof(c.qfold))) {
		return false;
	}
	if(!hc_store_read(s, NAME_SQL, NULL, 0, find_kind_tr_row, &c)
		|| !hc_store_read(s, ALIAS_SQL, NULL, 0, find_kind_alias_row, &c)
		|| c.failed) {
		return false;
	}
	if(c.best_id[0] == '\0') {
		return false;
	}
	redirect_row rr;
	const char *rargs[1] = { c.best_id };
	memset(&rr, 0, sizeof(rr));
	if(hc_store_read(s, "SELECT kind_id FROM kind_redirect WHERE old_id = ?1",
		rargs, 1u, redirect_row_cb, &rr) && rr.found) {
		return copy_str(id, cap, rr.id);
	}
	return copy_str(id, cap, c.best_id);
}

typedef struct {
	char unit[16];
	bool found;
} kind_unit_ctx;

static bool kind_unit_row(void *v, hc_stmt *st)
{
	kind_unit_ctx *c = v;
	const char *unit = hc_stmt_text(st, 0);

	if(unit != NULL && copy_str(c->unit, sizeof(c->unit), unit)) {
		c->found = true;
	}
	return true;
}

bool hc_view_find_kind_unit(hc_store *s, const hc_view_query *q,
	const char *text, char *id, size_t cap,
	char *unit, size_t unit_cap)
{
	static const char SQL[] =
		"SELECT base_unit FROM kind WHERE id = ?1 AND deleted_at IS NULL";
	char id_buf[HC_ID_TEXT];
	const char *args[1];
	kind_unit_ctx c;

	assert(s != NULL);
	assert(q != NULL);
	assert(text != NULL);
	assert(unit != NULL);
	if(unit_cap == 0) {
		return false;
	}
	unit[0] = '\0';
	if(!hc_view_find_kind(s, q, text, id_buf, sizeof(id_buf))) {
		return false;
	}
	memset(&c, 0, sizeof(c));
	args[0] = id_buf;
	if(!hc_store_read(s, SQL, args, 1u, kind_unit_row, &c) || !c.found) {
		return false;
	}
	if(id != NULL && !copy_str(id, cap, id_buf)) {
		return false;
	}
	(void)copy_str(unit, unit_cap, c.unit);
	return true;
}

static bool find_loc_code_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *code = hc_stmt_text(st, 1);

	if(id != NULL && code != NULL && fold_equal(code, c->qfold)) {
		find_consider(c, id, 0);
	}
	return true;
}

static bool find_loc_tr_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *text = hc_stmt_text(st, 1);

	if(id != NULL && text != NULL && fold_equal(text, c->qfold)) {
		find_consider(c, id, VIEW_RANK_EN);
	}
	return true;
}

bool hc_view_find_location(hc_store *s, const char *text, char *id, size_t cap)
{
	static const char CODE_SQL[] =
		"SELECT id, code FROM location WHERE deleted_at IS NULL ORDER BY code";
	static const char NAME_SQL[] =
		"SELECT t.entity_id, t.text"
		" FROM translation t JOIN location l ON l.id = t.entity_id"
		" WHERE t.entity = 'location' AND t.field = 'name' AND l.deleted_at IS NULL"
		" ORDER BY t.entity_id, t.lang";
	find_ctx c;

	assert(s != NULL);
	assert(text != NULL);
	assert(id != NULL);
	memset(&c, 0, sizeof(c));
	c.best_rank = VIEW_RANK_NONE;
	if(!fold_utf8(text, c.qfold, sizeof(c.qfold))) {
		return false;
	}
	if(!hc_store_read(s, CODE_SQL, NULL, 0, find_loc_code_row, &c)
		|| !hc_store_read(s, NAME_SQL, NULL, 0, find_loc_tr_row, &c)
		|| c.failed) {
		return false;
	}
	return c.best_id[0] != '\0' && copy_str(id, cap, c.best_id);
}

static bool find_lot_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *batch = hc_stmt_text(st, 1);

	if(id == NULL || batch == NULL) {
		return true;
	}
	if(fold_equal(id, c->qfold)) {
		find_consider(c, id, 0);
	}
	else if(batch[0] != '\0' && fold_equal(batch, c->qfold)) {
		find_consider(c, id, 1);
	}
	return true;
}

bool hc_view_find_lot(hc_store *s, const char *kind_id, const char *text,
	char *id, size_t cap)
{
	static const char SQL[] =
		"SELECT id, COALESCE(batch_code, '') FROM lot"
		" WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = lot.kind_id),"
		"               lot.kind_id) = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                                       WHERE r.old_id = ?1), ?1)"
		"   AND deleted_at IS NULL ORDER BY id";
	find_ctx c;
	const char *args[1] = { kind_id };

	assert(s != NULL);
	assert(kind_id != NULL);
	assert(text != NULL);
	assert(id != NULL);
	memset(&c, 0, sizeof(c));
	c.best_rank = VIEW_RANK_NONE;
	if(!fold_utf8(text, c.qfold, sizeof(c.qfold))
		|| !hc_store_read(s, SQL, args, 1u, find_lot_row, &c)) {
		return false;
	}
	return c.best_id[0] != '\0' && copy_str(id, cap, c.best_id);
}

static bool find_unit_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *serial = hc_stmt_text(st, 1);

	if(id == NULL || serial == NULL) {
		return true;
	}
	if(fold_equal(id, c->qfold)) {
		find_consider(c, id, 0);
	}
	else if(serial[0] != '\0' && fold_equal(serial, c->qfold)) {
		find_consider(c, id, 1);
	}
	return true;
}

bool hc_view_find_unit(hc_store *s, const char *kind_id, const char *text,
	char *id, size_t cap)
{
	static const char SQL[] =
		"SELECT id, COALESCE(serial, '') FROM unit"
		" WHERE COALESCE((SELECT r.kind_id FROM kind_redirect r WHERE r.old_id = unit.kind_id),"
		"               unit.kind_id) = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"                                       WHERE r.old_id = ?1), ?1)"
		"   AND deleted_at IS NULL ORDER BY id";
	find_ctx c;
	const char *args[1] = { kind_id };

	assert(s != NULL);
	assert(kind_id != NULL);
	assert(text != NULL);
	assert(id != NULL);
	memset(&c, 0, sizeof(c));
	c.best_rank = VIEW_RANK_NONE;
	if(!fold_utf8(text, c.qfold, sizeof(c.qfold))
		|| !hc_store_read(s, SQL, args, 1u, find_unit_row, &c)) {
		return false;
	}
	return c.best_id[0] != '\0' && copy_str(id, cap, c.best_id);
}

/* ─────────────────────────── kind suggestions ─────────────────────────── */

#define SUGG_MAX 48u
#define SUGG_LEN 192u

typedef struct {
	char id[HC_ID_TEXT];
	char unit[16];
	int score;
} sugg_entry;

typedef struct {
	const char *qfold;
	sugg_entry best[SUGG_MAX];
	size_t n;
	size_t scored;
} sugg_ctx;

static int lev_distance(const char *a, const char *b)
{
	const size_t la = strlen(a), lb = strlen(b);
	int prev[SUGG_LEN + 1], cur[SUGG_LEN + 1];
	const size_t n = la < SUGG_LEN ? la : SUGG_LEN;
	const size_t m = lb < SUGG_LEN ? lb : SUGG_LEN;

	for(size_t j = 0; j <= m; j++) prev[j] = (int)j;
	for(size_t i = 1; i <= n; i++) {
		cur[0] = (int)i;
		for(size_t j = 1; j <= m; j++) {
			const int cost = (a[i - 1] != b[j - 1]);
			int x = prev[j] + 1, y = cur[j - 1] + 1, z = prev[j - 1] + cost;
			if(y < x) x = y;
			if(z < x) x = z;
			cur[j] = x;
		}
		for(size_t j = 0; j <= m; j++) prev[j] = cur[j];
	}
	return prev[m];
}

static int sugg_score(const char *q, const char *cand)
{
	const size_t qn = strlen(q), cn = strlen(cand);
	int score = 0;

	if(qn == 0 || cn == 0) return 0;
	if(strcmp(q, cand) == 0) return 1000;
	if(cn >= qn && strncmp(cand, q, qn) == 0) return 860 - (int)(cn - qn);
	const char *sub = strstr(cand, q);
	if(sub != NULL) return 720 - (int)(sub - cand) * 2 - (int)(cn - qn);
	if(qn > SUGG_LEN || cn > SUGG_LEN) return 0;
	const int dist = lev_distance(q, cand);
	const int max_dist = qn >= 5 ? (int)(qn / 3) : (qn >= 3 ? 1 : 0);
	if(dist <= max_dist) {
		score = 520 - dist * 45 - (int)(qn > cn ? qn - cn : cn - qn) * 5;
	}
	return score > 0 ? score : 0;
}

static void sugg_consider(sugg_ctx *c, const char *id, int score,
	const char *unit)
{
	if(score <= 0 || strlen(id) >= HC_ID_TEXT) return;
	for(size_t i = 0; i < c->n; i++) {
		if(strcmp(c->best[i].id, id) == 0) {
			if(score > c->best[i].score) c->best[i].score = score;
			return;
		}
	}
	c->scored++;
	if(c->n < SUGG_MAX) {
		memcpy(c->best[c->n].id, id, strlen(id) + 1u);
		(void)snprintf(c->best[c->n].unit, sizeof(c->best[c->n].unit),
			"%.15s", unit != NULL ? unit : "");
		c->best[c->n].score = score;
		c->n++;
	}
	else {
		size_t worst = 0;
		for(size_t i = 1; i < c->n; i++) {
			if(c->best[i].score < c->best[worst].score) worst = i;
		}
		if(score <= c->best[worst].score) return;
		memcpy(c->best[worst].id, id, strlen(id) + 1u);
		(void)snprintf(c->best[worst].unit, sizeof(c->best[worst].unit),
			"%.15s", unit != NULL ? unit : "");
		c->best[worst].score = score;
	}
}

static bool sugg_row_cb(void *v, hc_stmt *st)
{
	sugg_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *text = hc_stmt_text(st, 1);
	const char *unit = hc_stmt_text(st, 2);
	char folded[SUGG_LEN * 2];

	if(id == NULL || text == NULL) return true;
	if(!fold_utf8(text, folded, sizeof(folded))) return true;
	sugg_consider(c, id, sugg_score(c->qfold, folded), unit);
	return true;
}

bool hc_view_suggest_kinds(hc_store *s, const hc_view_query *q, hc_arena *a,
	const char *text, const hc_view_kind_suggestion **rows, size_t *n,
	size_t *total)
{
	static const char SQL[] =
		"SELECT k.id, t.text, k.base_unit FROM kind k"
		" JOIN translation t ON t.entity = 'kind' AND t.entity_id = k.id"
		"  AND t.field = 'name'"
		" WHERE k.deleted_at IS NULL"
		"   AND NOT EXISTS (SELECT 1 FROM kind_redirect r WHERE r.old_id = k.id)"
		" UNION ALL"
		" SELECT a.kind_id, a.value, k.base_unit FROM kind_alias a"
		" JOIN kind k ON k.id = a.kind_id"
		" WHERE a.deleted_at IS NULL AND k.deleted_at IS NULL"
		"   AND NOT EXISTS (SELECT 1 FROM kind_redirect r WHERE r.old_id = k.id)";
	char qfold[SUGG_LEN * 2];
	sugg_ctx c;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(text != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	memset(&c, 0, sizeof(c));
	if(!fold_utf8(text, qfold, sizeof(qfold))) {
		return true; /* a malformed query matches nothing */
	}
	c.qfold = qfold;
	if(!hc_store_read(s, SQL, NULL, 0, sugg_row_cb, &c)) {
		return false;
	}
	/* rank by score, then id */
	for(size_t i = 0; i < c.n; i++) {
		for(size_t j = i + 1u; j < c.n; j++) {
			if(c.best[j].score > c.best[i].score
				|| (c.best[j].score == c.best[i].score
					&& strcmp(c.best[j].id, c.best[i].id) < 0)) {
				sugg_entry tmp = c.best[i];
				c.best[i] = c.best[j];
				c.best[j] = tmp;
			}
		}
	}
	*total = c.scored;
	const size_t limit = (q->limit == 0u || q->limit > SUGG_MAX)
		? SUGG_MAX : q->limit;
	hc_view_kind_suggestion *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) return false;
	size_t out_n = 0;
	for(size_t i = 0; i < c.n && out_n < limit; i++) {
		hc_view_kind_suggestion *r = &out[out_n];
		memset(r, 0, sizeof(*r));
		r->id = dup_text(a, c.best[i].id);
		r->base_unit = dup_text(a, c.best[i].unit);
		r->score = c.best[i].score;
		if(r->id == NULL || r->base_unit == NULL
			|| !lookup_kind_name(s, q, a, c.best[i].id, &r->name, &r->name_lang)) {
			return false;
		}
		out_n++;
	}
	*rows = out;
	*n = out_n;
	return true;
}

/* ─────────────────────────── accounts and the inbox ─────────────────────────── */

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_account *rows;
	size_t n, limit;
	bool failed;
} account_ctx;

static bool account_fill(account_ctx *c, hc_stmt *st, hc_view_account *r)
{
	const char *id = hc_stmt_text(st, 0);
	const char *type = hc_stmt_text(st, 1);
	const char *currency = hc_stmt_text(st, 2);
	char id_buf[HC_ID_TEXT];

	if(id == NULL || type == NULL || currency == NULL
		|| !copy_str(id_buf, sizeof(id_buf), id)) {
		c->failed = true;
		return false;
	}
	memset(r, 0, sizeof(*r));
	r->id = dup_text(c->a, id);
	r->type = dup_text(c->a, type);
	r->currency = dup_text(c->a, currency);
	r->exponent = hc_stmt_int(st, 3);
	r->balance_minor = hc_stmt_int(st, 4);
	if(r->id == NULL || r->type == NULL || r->currency == NULL
		|| !lookup_name(c->s, c->q, c->a, "account", id_buf,
			&r->name, &r->name_lang)) {
		c->failed = true;
		return false;
	}
	return true;
}

static bool account_row(void *v, hc_stmt *st)
{
	account_ctx *c = v;

	if(c->n >= c->limit) {
		return true;
	}
	if(!account_fill(c, st, &c->rows[c->n])) {
		return false;
	}
	c->n++;
	return true;
}

static bool account_page_sql(char *sql, size_t cap, const hc_view_query *q,
	const char **args, size_t *n_args, size_t limit, size_t offset)
{
	size_t used = 0, n = 0;

	bool ok = catf(sql, cap, &used,
		"SELECT a.id, a.type, a.currency, COALESCE(c.exponent, 0),"
		" COALESCE((SELECT SUM(s.amount_minor) FROM split s"
		" WHERE s.account_id = a.id AND s.deleted_at IS NULL), 0)"
		" FROM account a LEFT JOIN currency c ON c.code = a.currency"
		" WHERE a.deleted_at IS NULL AND a.closed_on IS NULL ORDER BY COALESCE(");
	for(size_t i = 0; ok && i < q->n_langs && i < HC_VIEW_LANGS_MAX; i++) {
		ok = catf(sql, cap, &used, "%s(SELECT t.text FROM translation t"
			" WHERE t.entity = 'account' AND t.entity_id = a.id"
			" AND t.field = 'name' AND t.lang = ?%zu LIMIT 1)", (n > 0) ? "," : "",
			n + 1u);
		if(ok) {
			args[n++] = q->langs[i];
		}
	}
	ok = ok && catf(sql, cap, &used, "%s(SELECT t.text FROM translation t"
		" WHERE t.entity = 'account' AND t.entity_id = a.id"
		" AND t.field = 'name' AND t.lang = ?%zu LIMIT 1)", (n > 0) ? "," : "",
		n + 1u);
	if(ok) {
		args[n++] = "en";
	}
	ok = ok && catf(sql, cap, &used, ",(SELECT t.text FROM translation t"
		" WHERE t.entity = 'account' AND t.entity_id = a.id"
		" AND t.field = 'name' ORDER BY t.lang LIMIT 1), a.id) COLLATE NOCASE,"
		" a.id LIMIT %zu OFFSET %zu", limit, offset);
	if(ok) {
		*n_args = n;
	}
	return ok;
}

bool hc_view_accounts(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_account **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT count(*) FROM account"
		" WHERE deleted_at IS NULL AND closed_on IS NULL";
	long long total_ll = 0;
	char sql[4096];
	const char *args[HC_VIEW_LANGS_MAX + 1u];
	size_t n_args = 0;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_account *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	if(!account_page_sql(sql, sizeof(sql), q, args, &n_args, limit, q->offset)) {
		return false;
	}
	account_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, args, n_args, account_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

static bool find_account_name_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *lang = hc_stmt_text(st, 1);
	const char *text = hc_stmt_text(st, 2);

	if(id == NULL || lang == NULL || text == NULL
		|| !fold_equal(text, c->qfold)) {
		return true;
	}
	find_consider(c, id, lang_rank(c->q, lang));
	return true;
}

static bool find_account_id_row(void *v, hc_stmt *st)
{
	find_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);

	if(id != NULL && fold_equal(id, c->qfold)) {
		find_consider(c, id, 0);
	}
	return true;
}

typedef struct {
	account_ctx *c;
	bool found;
} account_one;

static bool account_one_row(void *v, hc_stmt *st)
{
	account_one *o = v;

	o->found = true;
	return account_fill(o->c, st, o->c->rows);
}

bool hc_view_find_account(hc_store *s, const hc_view_query *q, hc_arena *a,
	const char *text, hc_view_account *out)
{
	static const char NAME_SQL[] =
		"SELECT t.entity_id, t.lang, t.text"
		" FROM translation t JOIN account ac ON ac.id = t.entity_id"
		" WHERE t.entity = 'account' AND t.field = 'name'"
		" AND ac.deleted_at IS NULL AND ac.closed_on IS NULL"
		" ORDER BY t.entity_id, t.lang";
	static const char ID_SQL[] =
		"SELECT id FROM account"
		" WHERE deleted_at IS NULL AND closed_on IS NULL ORDER BY id";
	static const char ONE_SQL[] =
		"SELECT a.id, a.type, a.currency, COALESCE(c.exponent, 0),"
		" COALESCE((SELECT SUM(s.amount_minor) FROM split s"
		" WHERE s.account_id = a.id AND s.deleted_at IS NULL), 0)"
		" FROM account a LEFT JOIN currency c ON c.code = a.currency"
		" WHERE a.id = ?1 AND a.deleted_at IS NULL AND a.closed_on IS NULL";
	find_ctx f;
	account_ctx c;
	account_one o;
	const char *args[1];

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(text != NULL);
	assert(out != NULL);
	memset(&f, 0, sizeof(f));
	memset(&c, 0, sizeof(c));
	memset(&o, 0, sizeof(o));
	f.q = q;
	f.best_rank = VIEW_RANK_NONE;
	if(!fold_utf8(text, f.qfold, sizeof(f.qfold))) {
		return false;
	}
	if(!hc_store_read(s, NAME_SQL, NULL, 0, find_account_name_row, &f)
		|| !hc_store_read(s, ID_SQL, NULL, 0, find_account_id_row, &f) || f.failed) {
		return false;
	}
	if(f.best_id[0] == '\0') {
		return false;
	}
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = 1u;
	args[0] = f.best_id;
	o.c = &c;
	if(!hc_store_read(s, ONE_SQL, args, 1u, account_one_row, &o) || c.failed) {
		return false;
	}
	return o.found;
}

typedef struct {
	char *id;
	size_t cap;
	bool found;
	bool failed;
} inbox_ctx;

static bool inbox_row(void *v, hc_stmt *st)
{
	inbox_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);

	if(id != NULL) {
		c->found = true;
		if(!copy_str(c->id, c->cap, id)) {
			c->failed = true;
		}
	}
	return true;
}

bool hc_view_inbox(hc_store *s, char *id, size_t cap)
{
	static const char SQL[] =
		"SELECT id FROM location"
		" WHERE deleted_at IS NULL AND is_inbox = 1 ORDER BY code LIMIT 1";
	inbox_ctx c;

	assert(s != NULL);
	assert(id != NULL);
	memset(&c, 0, sizeof(c));
	c.id = id;
	c.cap = cap;
	if(!hc_store_read(s, SQL, NULL, 0, inbox_row, &c)) {
		return false;
	}
	return c.found && !c.failed;
}

/* ─────────────────────────── ledger transactions ─────────────────────────── */

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_transaction *rows;
	size_t n, limit;
	bool failed;
} txn_ctx;

static bool txn_row(void *v, hc_stmt *st)
{
	txn_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *on = hc_stmt_text(st, 1);
	const char *currency = hc_stmt_text(st, 2);
	const char *payee = hc_stmt_text(st, 3);
	const char *origin = hc_stmt_text(st, 4);
	char payee_buf[HC_ID_TEXT];

	if(id == NULL || on == NULL || currency == NULL || payee == NULL
		|| origin == NULL || c->n >= c->limit) {
		if(c->n < c->limit) {
			c->failed = true;
			return false;
		}
		return true;
	}
	hc_view_transaction *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = dup_text(c->a, id);
	r->on = dup_text(c->a, on);
	r->currency = dup_text(c->a, currency);
	r->payee_id = dup_text(c->a, payee);
	r->origin = dup_text(c->a, origin);
	r->exponent = hc_stmt_int(st, 5);
	r->amount_minor = hc_stmt_int(st, 6);
	if(r->id == NULL || r->on == NULL || r->currency == NULL
		|| r->payee_id == NULL || r->origin == NULL) {
		c->failed = true;
		return false;
	}
	if(payee[0] != '\0') {
		if(!copy_str(payee_buf, sizeof(payee_buf), payee)
			|| !lookup_name(c->s, c->q, c->a, "supplier", payee_buf,
				&r->payee_name, &r->payee_name_lang)) {
			c->failed = true;
			return false;
		}
	}
	else {
		r->payee_name = dup_text(c->a, "");
		r->payee_name_lang = dup_text(c->a, "");
		if(r->payee_name == NULL || r->payee_name_lang == NULL) {
			c->failed = true;
			return false;
		}
	}
	c->n++;
	return true;
}

bool hc_view_transactions(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_transaction **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] = "SELECT count(*) FROM \"transaction\"";
	static const char PAGE_SQL[] =
		"SELECT t.id, t.\"on\", t.currency, COALESCE(t.payee, ''),"
		" COALESCE(t.origin, ''), COALESCE(c.exponent, 0),"
		" COALESCE((SELECT SUM(s.amount_minor) FROM split s"
		" WHERE s.transaction_id = t.id AND s.deleted_at IS NULL"
		" AND s.amount_minor > 0), 0)"
		" FROM \"transaction\" t"
		" LEFT JOIN currency c ON c.code = t.currency"
		" ORDER BY t.\"on\" DESC, t.id DESC LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[768];
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_transaction *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	txn_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, NULL, 0, txn_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── wish list ─────────────────────────── */

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_wish *rows;
	size_t n, limit;
	bool failed;
} wish_ctx;

static bool wish_row(void *v, hc_stmt *st)
{
	wish_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *kind_id = hc_stmt_text(st, 1);
	const char *status = hc_stmt_text(st, 3);
	const char *needed = hc_stmt_text(st, 4);
	const char *source = hc_stmt_text(st, 5);
	const char *unit = hc_stmt_text(st, 6);
	char kind_buf[HC_ID_TEXT];

	if(c->n >= c->limit) {
		return true;
	}
	if(id == NULL || kind_id == NULL || status == NULL || needed == NULL
		|| source == NULL || unit == NULL
		|| !copy_str(kind_buf, sizeof(kind_buf), kind_id)) {
		c->failed = true;
		return false;
	}
	hc_view_wish *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = dup_text(c->a, id);
	r->kind_id = dup_text(c->a, kind_id);
	r->qty = hc_stmt_int(st, 2);
	r->base_unit = dup_text(c->a, unit);
	r->status = dup_text(c->a, status);
	r->needed_by = dup_text(c->a, needed);
	r->source = dup_text(c->a, source);
	if(r->id == NULL || r->kind_id == NULL || r->status == NULL
		|| r->needed_by == NULL || r->source == NULL || r->base_unit == NULL
		|| !lookup_name(c->s, c->q, c->a, "kind", kind_buf,
			&r->kind_name, &r->kind_name_lang)) {
		c->failed = true;
		return false;
	}
	c->n++;
	return true;
}

bool hc_view_wishes(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_wish **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] = "SELECT count(*) FROM wish_item";
	static const char PAGE_SQL[] =
		"SELECT id, kind_id, qty, status, COALESCE(needed_by, ''),"
		" COALESCE(source, ''), COALESCE((SELECT k.base_unit FROM kind k"
		"   WHERE k.id = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"     WHERE r.old_id = wish_item.kind_id), wish_item.kind_id)), '')"
		" FROM wish_item"
		" ORDER BY CASE status WHEN 'wanted' THEN 0 WHEN 'ordered' THEN 1"
		" WHEN 'received' THEN 2 ELSE 3 END,"
		" CASE WHEN needed_by IS NULL THEN 1 ELSE 0 END, needed_by, id"
		" LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[768];
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_wish *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	wish_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, NULL, 0, wish_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── orders ─────────────────────────── */

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_order *rows;
	size_t n, limit;
	bool failed;
} order_ctx;

static bool order_row(void *v, hc_stmt *st)
{
	order_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *on = hc_stmt_text(st, 1);
	const char *status = hc_stmt_text(st, 2);
	const char *currency = hc_stmt_text(st, 3);
	const char *supplier = hc_stmt_text(st, 5);
	char supplier_buf[HC_ID_TEXT];

	if(c->n >= c->limit) {
		return true;
	}
	if(id == NULL || on == NULL || status == NULL || currency == NULL
		|| supplier == NULL) {
		c->failed = true;
		return false;
	}
	hc_view_order *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = dup_text(c->a, id);
	r->on = dup_text(c->a, on);
	r->status = dup_text(c->a, status);
	r->currency = dup_text(c->a, currency);
	r->exponent = hc_stmt_int(st, 4);
	r->supplier_id = dup_text(c->a, supplier);
	r->total_minor = hc_stmt_int(st, 6);
	r->received_minor = hc_stmt_int(st, 7);
	r->lines = (size_t)hc_stmt_int(st, 8);
	if(r->id == NULL || r->on == NULL || r->status == NULL
		|| r->currency == NULL || r->supplier_id == NULL) {
		c->failed = true;
		return false;
	}
	if(supplier[0] != '\0') {
		if(!copy_str(supplier_buf, sizeof(supplier_buf), supplier)
			|| !lookup_name(c->s, c->q, c->a, "supplier", supplier_buf,
				&r->supplier_name, &r->supplier_name_lang)) {
			c->failed = true;
			return false;
		}
	}
	else {
		r->supplier_name = dup_text(c->a, "");
		r->supplier_name_lang = dup_text(c->a, "");
		if(r->supplier_name == NULL || r->supplier_name_lang == NULL) {
			c->failed = true;
			return false;
		}
	}
	c->n++;
	return true;
}

bool hc_view_orders(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_order **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] = "SELECT count(*) FROM purchase_order";
	static const char PAGE_SQL[] =
		"SELECT o.id, o.\"on\", o.status, o.currency,"
		" COALESCE(c.exponent, 0), COALESCE(o.supplier_id, ''),"
		" COALESCE((SELECT SUM(ol.qty * ol.unit_price_minor)"
		"   FROM order_line ol WHERE ol.order_id = o.id"
		"   AND ol.deleted_at IS NULL), 0),"
		" COALESCE((SELECT SUM(COALESCE(ol.received_qty, 0) * ol.unit_price_minor)"
		"   FROM order_line ol WHERE ol.order_id = o.id"
		"   AND ol.deleted_at IS NULL), 0),"
		" (SELECT COUNT(*) FROM order_line ol WHERE ol.order_id = o.id"
		"   AND ol.deleted_at IS NULL)"
		" FROM purchase_order o LEFT JOIN currency c ON c.code = o.currency"
		" ORDER BY o.\"on\" DESC, o.id DESC LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[1024];
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) {
		return false;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_order *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	order_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, NULL, 0, order_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── order lines ─────────────────────────── */

typedef struct {
	hc_store *s;
	const hc_view_query *q;
	hc_arena *a;
	hc_view_order_line *rows;
	size_t n, limit;
	bool failed;
} order_line_ctx;

static bool order_line_row(void *v, hc_stmt *st)
{
	order_line_ctx *c = v;
	const char *id = hc_stmt_text(st, 0);
	const char *kind = hc_stmt_text(st, 1);
	const char *currency = hc_stmt_text(st, 5);
	const char *unit = hc_stmt_text(st, 7);
	char kind_buf[HC_ID_TEXT];

	if(c->n >= c->limit) {
		return true;
	}
	if(id == NULL || kind == NULL || currency == NULL || unit == NULL
		|| !copy_str(kind_buf, sizeof(kind_buf), kind)) {
		c->failed = true;
		return false;
	}
	hc_view_order_line *r = &c->rows[c->n];
	memset(r, 0, sizeof(*r));
	r->id = dup_text(c->a, id);
	r->kind_id = dup_text(c->a, kind);
	r->currency = dup_text(c->a, currency);
	r->qty = hc_stmt_int(st, 2);
	r->unit_price_minor = hc_stmt_int(st, 3);
	r->received_qty = hc_stmt_int(st, 4);
	r->exponent = hc_stmt_int(st, 6);
	r->base_unit = dup_text(c->a, unit);
	if(r->id == NULL || r->kind_id == NULL || r->currency == NULL
		|| r->base_unit == NULL
		|| !lookup_kind_name(c->s, c->q, c->a, kind_buf, &r->kind_name,
			&r->kind_name_lang)) {
		c->failed = true;
		return false;
	}
	c->n++;
	return true;
}

bool hc_view_order_lines(hc_store *s, const hc_view_query *q,
	const char *order_id, hc_arena *a, const hc_view_order_line **rows,
	size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT count(*) FROM order_line WHERE order_id = ?1 AND deleted_at IS NULL";
	static const char PAGE_SQL[] =
		"SELECT ol.id, ol.kind_id, ol.qty, ol.unit_price_minor,"
		" COALESCE(ol.received_qty, 0), ol.currency,"
		" COALESCE(c.exponent, 0), COALESCE((SELECT k.base_unit FROM kind k"
		"   WHERE k.id = COALESCE((SELECT r.kind_id FROM kind_redirect r"
		"     WHERE r.old_id = ol.kind_id), ol.kind_id)), '')"
		" FROM order_line ol LEFT JOIN currency c ON c.code = ol.currency"
		" WHERE ol.order_id = ?1 AND ol.deleted_at IS NULL"
		" ORDER BY ol.id LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[512];
	const char *args[1] = { order_id };
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(order_id != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	{
		count_ctx cc = { 0 };
		if(!hc_store_read(s, COUNT_SQL, args, 1u, count_row, &cc)) {
			return false;
		}
		total_ll = cc.total;
	}
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_order_line *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) {
		return false;
	}
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) {
		return false;
	}
	order_line_ctx c;
	memset(&c, 0, sizeof(c));
	c.s = s;
	c.q = q;
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, args, 1u, order_line_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}

/* ─────────────────────────── currencies ─────────────────────────── */

typedef struct {
	hc_arena *a;
	hc_view_currency *rows;
	size_t n, limit;
	bool failed;
} currency_ctx;

static bool currency_row(void *v, hc_stmt *st)
{
	currency_ctx *c = v;
	const char *code = hc_stmt_text(st, 0);

	if(c->n >= c->limit) return true;
	if(code == NULL) {
		c->failed = true;
		return false;
	}
	hc_view_currency *r = &c->rows[c->n];
	r->code = dup_text(c->a, code);
	r->exponent = hc_stmt_int(st, 1);
	if(r->code == NULL) {
		c->failed = true;
		return false;
	}
	c->n++;
	return true;
}

bool hc_view_currencies(hc_store *s, const hc_view_query *q, hc_arena *a,
	const hc_view_currency **rows, size_t *n, size_t *total)
{
	static const char COUNT_SQL[] =
		"SELECT count(*) FROM currency WHERE deleted_at IS NULL";
	static const char PAGE_SQL[] =
		"SELECT code, exponent FROM currency WHERE deleted_at IS NULL"
		" ORDER BY code LIMIT %zu OFFSET %zu";
	long long total_ll = 0;
	char sql[256];
	int w;

	assert(s != NULL);
	assert(q != NULL);
	assert(a != NULL);
	assert(rows != NULL);
	assert(n != NULL);
	assert(total != NULL);
	*rows = NULL;
	*n = 0;
	*total = 0;
	if(!count_query(s, COUNT_SQL, &total_ll)) return false;
	*total = (size_t)total_ll;
	const size_t limit = (q->limit == 0u || q->limit > HC_VIEW_PAGE_MAX)
		? HC_VIEW_PAGE_MAX : q->limit;
	hc_view_currency *out = hc_arena_alloc(a, limit * sizeof(*out));
	if(out == NULL) return false;
	w = snprintf(sql, sizeof(sql), PAGE_SQL, limit, q->offset);
	if(w < 0 || (size_t)w >= sizeof(sql)) return false;
	currency_ctx c;
	memset(&c, 0, sizeof(c));
	c.a = a;
	c.rows = out;
	c.limit = limit;
	if(!hc_store_read(s, sql, NULL, 0, currency_row, &c) || c.failed) {
		return false;
	}
	*rows = out;
	*n = c.n;
	return true;
}
