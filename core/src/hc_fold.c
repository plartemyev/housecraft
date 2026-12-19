/* hc_fold.c — see hc_fold.h. */

#include "hc_fold.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_events.h"
#include "hc_sql.h"

#define FOLD_MAX_SECTIONS 128u
#define FOLD_MAX_NAMES 16u /* the names on one section line */
#define FOLD_NAME_MAX 64u  /* a name and its terminator; HC_SYNC_TYPE_MAX + 1 fits */
#define FOLD_SEC_PER_TYPE 4u
#define FOLD_STMTS 8u /* the statements one event type may have */

typedef struct {
	char names[FOLD_MAX_NAMES][FOLD_NAME_MAX];
	size_t n_names;
	size_t start;
	size_t len; /* the statements, a span of the text */
	bool objects;
	bool rebuild;
	bool deferred;
} fold_section;

typedef struct {
	const char *type;
	uint8_t sec[FOLD_SEC_PER_TYPE];
	uint8_t n_sec;
	hc_stmt *stmt[FOLD_STMTS];
	uint8_t n_stmt;
	bool prepared;
} fold_type;

struct hc_fold {
	hc_db *db;
	char *text[2]; /* the generated text, the hand-written one: joined, ours */
	size_t gen_sections; /* how many of the sections are the generated text's */
	fold_section sec[FOLD_MAX_SECTIONS];
	size_t n_sec;
	fold_type type[HC_EV_CODEC_COUNT];
	size_t n_type;
	char err[256];
};

/* ─────────────────────────── the sections ─────────────────────────── */

static bool is_ignorable(const char *s, size_t n)
{
	return n == 0 || (n >= 2 && s[0] == '-' && s[1] == '-');
}

/* The names on a '-- hc: …' line. The generator has checked the text. */
static void marker_names(fold_section *s, const char *line, size_t n)
{
	size_t i = 6;

	while(i < n && s->n_names < FOLD_MAX_NAMES) {
		while(i < n && line[i] == ' ') {
			i++;
		}
		size_t start = i;
		while(i < n && line[i] != ' ' && line[i] != '\r') {
			i++;
		}
		size_t len = i - start;
		if(len == 0 || len >= FOLD_NAME_MAX) {
			break;
		}
		memcpy(s->names[s->n_names], line + start, len);
		s->names[s->n_names][len] = '\0';
		s->n_names++;
	}
	s->objects = (s->n_names == 1 && strcmp(s->names[0], "objects") == 0);
	s->rebuild = (s->n_names == 1 && strcmp(s->names[0], "rebuild") == 0);
	s->deferred = (s->n_names > 0 && strcmp(s->names[0], "deferred") == 0);
}

/* Cut one text into its sections: the names on each marker line, and the
 * statements up to the next marker. */
static bool scan(hc_fold * f, size_t which)
{
	const char *text = f->text[which];
	const size_t len = strlen(text);
	size_t i = 0;
	bool open = false;
	size_t start = 0;

	while(i <= len) {
		size_t end = i;
		while(end < len && text[end] != '\n') {
			end++;
		}
		const size_t n = end - i;
		if(n >= 6 && memcmp(text + i, "-- hc:", 6) == 0) {
			if(open) {
				f->sec[f->n_sec - 1u].len = i - f->sec[f->n_sec - 1u].start;
			}
			if(f->n_sec >= FOLD_MAX_SECTIONS) {
				(void)snprintf(f->err, sizeof(f->err), "the projections hold more than %u sections",
					(unsigned)FOLD_MAX_SECTIONS);
				return false;
			}
			fold_section *s = &f->sec[f->n_sec++];
			memset(s, 0, sizeof(*s));
			marker_names(s, text + i, n);
			s->start = (end < len) ? end + 1u : len;
			open = true;
			start = s->start;
		}
		else if(!open && !is_ignorable(text + i, n)) {
			(void)snprintf(f->err, sizeof(f->err), "statements before the first section");
			return false;
		}
		if(end >= len) {
			break;
		}
		i = end + 1u;
	}
	if(open) {
		f->sec[f->n_sec - 1u].len = len - start;
	}
	else if(len > 0) {
		(void)snprintf(f->err, sizeof(f->err), "a projections text has no section");
		return false;
	}
	return true;
}

/* Run one section's statements as a script. */
static bool exec_section(hc_fold * f, const fold_section *s, size_t which)
{
	char *copy = malloc(s->len + 1u);
	bool ok;

	if(copy == NULL) {
		(void)snprintf(f->err, sizeof(f->err), "out of memory");
		return false;
	}
	memcpy(copy, f->text[which] + s->start, s->len);
	copy[s->len] = '\0';
	ok = hc_db_exec(f->db, copy);
	if(!ok) {
		(void)snprintf(f->err, sizeof(f->err), "the objects of the projections do not"
			" execute: %s", hc_db_error(f->db));
	}
	free(copy);
	return ok;
}

/* ─────────────────────────── the types and their statements ─────────────────────────── */

/* Every event type this build knows, once; for each, the sections that
 * project it. */
static bool index_types(hc_fold * f)
{
	for(size_t i = 0; i < HC_EV_CODEC_COUNT && f->err[0] == '\0'; i++) {
		const char *type = hc_ev_codecs[i]->type;
		bool known = false;
		for(size_t t = 0; t < f->n_type && !known; t++) {
			known = (strcmp(f->type[t].type, type) == 0);
		}
		if(known) {
			continue;
		}
		fold_type *ty = &f->type[f->n_type++];
		memset(ty, 0, sizeof(*ty));
		ty->type = type;
		for(size_t s = 0; s < f->n_sec; s++) {
			const fold_section *sec = &f->sec[s];
			if(sec->objects || sec->rebuild || sec->deferred) {
				continue;
			}
			for(size_t n = 0; n < sec->n_names; n++) {
				if(strcmp(sec->names[n], type) == 0) {
					if(ty->n_sec >= FOLD_SEC_PER_TYPE) {
						(void)snprintf(f->err, sizeof(f->err),
							"event type %s is projected in more than %u sections", type,
							(unsigned)FOLD_SEC_PER_TYPE);
						return false;
					}
					ty->sec[ty->n_sec++] = (uint8_t)s;
				}
			}
		}
	}
	return f->err[0] == '\0';
}

static fold_type *find_type(hc_fold * f, const char *type)
{
	for(size_t t = 0; t < f->n_type; t++) {
		if(strcmp(f->type[t].type, type) == 0) {
			return &f->type[t];
		}
	}
	return NULL;
}

/* Prepare the statements of a type's sections, the first time one of its
 * events is folded. */
static bool prepare_type(hc_fold * f, fold_type *ty)
{
	/* the sections of a type live in one text: they follow the marker of
	 * the generated file or of the hand-written one */
	for(size_t i = 0; i < ty->n_sec; i++) {
		const fold_section *s = &f->sec[ty->sec[i]];
		size_t which = (ty->sec[i] < f->gen_sections) ? 0u : 1u;
		char *copy = malloc(s->len + 1u);
		if(copy == NULL) {
			(void)snprintf(f->err, sizeof(f->err), "out of memory");
			return false;
		}
		memcpy(copy, f->text[which] + s->start, s->len);
		copy[s->len] = '\0';
		const char *cursor = copy;
		bool ok = true;
		while(ok && *cursor != '\0') {
			hc_stmt *st = NULL;
			if(ty->n_stmt >= FOLD_STMTS) {
				(void)snprintf(f->err, sizeof(f->err),
					"event type %s has more than %u statements", ty->type,
					(unsigned)FOLD_STMTS);
				ok = false;
				break;
			}
			ok = hc_db_prepare(f->db, cursor, &cursor, &st);
			if(ok && st != NULL) {
				ty->stmt[ty->n_stmt++] = st;
			}
			else if(!ok) {
				(void)snprintf(f->err, sizeof(f->err),
					"a statement of event type %s does not prepare: %s", ty->type,
					hc_db_error(f->db));
			}
		}
		free(copy);
		if(!ok) {
			return false;
		}
	}
	ty->prepared = true;
	return true;
}

/* ─────────────────────────── open, apply, close ─────────────────────────── */

char *hc_sql_join(const char *const *lines, size_t n)
{
	size_t len = 0;

	for(size_t i = 0; i < n; i++) {
		len += strlen(lines[i]);
	}
	char *text = malloc(len + 1u);
	if(text == NULL) {
		return NULL;
	}
	size_t at = 0;
	for(size_t i = 0; i < n; i++) {
		const size_t l = strlen(lines[i]);
		memcpy(text + at, lines[i], l);
		at += l;
	}
	text[at] = '\0';
	return text;
}

bool hc_fold_open(hc_fold ** out, hc_db *db, const char *const *records,
	size_t n_records, const char *const *projections, size_t n_projections)
{
	assert(out != NULL);
	assert(db != NULL);

	*out = NULL;
	hc_fold *f = calloc(1u, sizeof(*f));
	if(f == NULL) {
		return false;
	}
	f->db = db;
	f->text[0] = hc_sql_join(records, n_records);
	f->text[1] = hc_sql_join(projections, n_projections);
	bool ok = (f->text[0] != NULL) && (f->text[1] != NULL);
	if(!ok) {
		(void)snprintf(f->err, sizeof(f->err), "out of memory");
		*out = f;
		return false;
	}
	ok = scan(f, 0);
	f->gen_sections = f->n_sec;
	ok = ok && scan(f, 1);
	/* the objects first: indexes, carriers, views — the generated ones,
	 * then the hand-written ones */
	for(size_t s = 0; ok && s < f->n_sec; s++) {
		if(f->sec[s].objects) {
			ok = exec_section(f, &f->sec[s], (s < f->gen_sections) ? 0u : 1u);
		}
	}
	ok = ok && index_types(f);
	if(!ok) {
		*out = f; /* left open for its message; the caller closes it */
		return false;
	}
	*out = f;
	return true;
}

/* Drop the temporary views and carrier tables the objects sections made
 * (the store's own queue tables stay), so the other projection text can
 * open on the same connection. */
static void drop_objects(hc_fold *f)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;
	char names[128][64];
	char types[128];
	size_t n = 0;

	if(!hc_db_prepare(f->db,
		"SELECT type, name FROM sqlite_temp_master"
		" WHERE type IN ('view', 'table')"
		"   AND name NOT IN ('hc_queue', 'hc_folded')"
		"   AND name NOT LIKE 'sqlite_%'", &tail, &st) || st == NULL) {
		return;
	}
	while(n < 128u && hc_stmt_step(st)) {
		const char *type = hc_stmt_text(st, 0);
		const char *name = hc_stmt_text(st, 1);
		if(type == NULL || name == NULL || strlen(name) >= 64u || type[0] == '\0') {
			continue;
		}
		types[n] = type[0];
		memcpy(names[n], name, strlen(name) + 1u);
		n++;
	}
	(void)hc_stmt_reset(st);
	hc_stmt_free(st);
	for(size_t i = 0; i < n; i++) {
		char sql[128];
		(void)snprintf(sql, sizeof(sql), "DROP %s IF EXISTS \"%.60s\"",
			types[i] == 'v' ? "VIEW" : "TABLE", names[i]);
		(void)hc_db_exec(f->db, sql);
	}
}

void hc_fold_close(hc_fold *f)
{
	if(f == NULL) {
		return;
	}
	for(size_t t = 0; t < f->n_type; t++) {
		for(size_t i = 0; i < f->type[t].n_stmt; i++) {
			hc_stmt_free(f->type[t].stmt[i]);
		}
	}
	drop_objects(f);
	free(f->text[0]);
	free(f->text[1]);
	free(f);
}

hc_fold_result hc_fold_apply(hc_fold *f, const char *type, const char *dev,
	uint64_t seq)
{
	assert(f != NULL);
	assert(type != NULL);
	assert(dev != NULL);

	fold_type *ty = find_type(f, type);
	if(ty == NULL || ty->n_sec == 0) {
		return HC_FOLD_SKIPPED;
	}
	if(!ty->prepared && !prepare_type(f, ty)) {
		return HC_FOLD_FAILED;
	}
	if(!hc_db_exec(f->db, "SAVEPOINT hc_event")) {
		return HC_FOLD_FAILED;
	}
	for(size_t i = 0; i < ty->n_stmt; i++) {
		hc_stmt *st = ty->stmt[i];
		const int np = hc_stmt_params(st);
		bool ok = true;
		if(np >= 1) {
			ok = hc_stmt_bind_text(st, 1, dev);
		}
		if(ok && np >= 2) {
			ok = hc_stmt_bind_int(st, 2, (int64_t)seq);
		}
		ok = ok && hc_stmt_run(st);
		if(!ok) {
			(void)snprintf(f->err, sizeof(f->err), "%s %.12s:%llu: %s", type, dev,
				(unsigned long long)seq, hc_db_error(f->db));
			(void)hc_db_exec(f->db, "ROLLBACK TO hc_event; RELEASE hc_event");
			return HC_FOLD_FAILED;
		}
	}
	if(!hc_db_exec(f->db, "RELEASE hc_event")) {
		return HC_FOLD_FAILED;
	}
	return HC_FOLD_DONE;
}

bool hc_fold_clear(hc_fold *f)
{
	assert(f != NULL);

	for(size_t s = 0; s < f->n_sec; s++) {
		if(f->sec[s].rebuild
			&& !exec_section(f, &f->sec[s], (s < f->gen_sections) ? 0u : 1u)) {
			return false;
		}
	}
	return true;
}

size_t hc_fold_types(const hc_fold *f)
{
	assert(f != NULL);

	size_t n = 0;
	for(size_t t = 0; t < f->n_type; t++) {
		if(f->type[t].n_sec > 0) {
			n++;
		}
	}
	return n;
}

const char *hc_fold_type(const hc_fold *f, size_t i)
{
	assert(f != NULL);

	size_t n = 0;
	for(size_t t = 0; t < f->n_type; t++) {
		if(f->type[t].n_sec > 0) {
			if(n == i) {
				return f->type[t].type;
			}
			n++;
		}
	}
	return NULL;
}

const char *hc_fold_error(const hc_fold *f)
{
	assert(f != NULL);

	return f->err;
}
