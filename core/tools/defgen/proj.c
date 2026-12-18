/* proj.c — the projections as the store reads them (spike 3, 12 §13.3):
 * the '-- hc:' sections of core/projections.sql and of the generated
 * hc_records.sql, the checks on them, and a preparation of every statement
 * on the bundled engine.
 *
 * The dialect is written at the head of core/projections.sql. What is
 * checked here, so that nothing is found on a phone:
 *
 *   - every section names known event types, or is one of the three
 *     reserved ones; a type is hand-written at most once;
 *   - every event type is projected — by the generator, by hand, or by
 *     both — or deferred, and a deferred type is projected nowhere;
 *   - on a database that holds the schema and the objects, every statement
 *     prepares, and takes no more than the two parameters the fold binds.
 *
 * This is the generator's one file that calls SQLite (the core's is
 * src/hc_db.c).
 */

#include "defgen.h"

#include <sqlite3.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PRJ_MAX_STATEMENTS 64

static const char RESERVED[][D_NAMESZ] = { "objects", "rebuild", "deferred" };

/* ─────────────────────────── reading the sections ─────────────────────────── */

/* A section name: a dotted lowercase identifier, at most D_NAMESZ. */
static bool is_type_name(const char *s, size_t n)
{
	if(n == 0 || n >= D_NAMESZ) {
		return false;
	}
	for(size_t i = 0; i < n; i++) {
		const char c = s[i];
		if((c >= 'a' && c <= 'z') || c == '_' || (i > 0 && c >= '0' && c <= '9')) {
			continue;
		}
		if(c == '.' && i > 0 && i + 1u < n) {
			continue;
		}
		return false;
	}
	return true;
}

/* Whether a line is blank or a comment. */
static bool is_ignorable(const char *s, size_t n)
{
	return n == 0 || (n >= 2 && s[0] == '-' && s[1] == '-');
}

/* A deferred list has nothing to run: comments and blank lines only. */
static bool only_comments(const d_prj * p, const d_prj_section * s)
{
	size_t i = s->start;
	const char *text = p->text;

	while(i < s->start + s->len) {
		size_t end = i;
		while(end < s->start + s->len && text[end] != '\n') {
			end++;
		}
		size_t n = end - i;
		if(n > 0 && text[end - 1] == '\r') {
			n--;
		}
		if(!is_ignorable(text + i, n)) {
			return false;
		}
		i = end + 1u;
	}
	return true;
}

/* The names on a '-- hc: …' line. */
static bool marker_names(d_prj_section * s, const char *line, size_t len,
	const char *file, int number, char *err, size_t errsz)
{
	size_t i = 6;

	while(i < len && s->n_types < D_PRJ_MAX_TYPES) {
		while(i < len && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
			i++;
		}
		size_t start = i;
		while(i < len && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
			i++;
		}
		if(i == start) {
			break;
		}
		if(!is_type_name(line + start, i - start)) {
			snprintf(err, errsz, "%s:%d: \"%.*s\" is not a section name", file, number,
				(int)(i - start), line + start);
			return false;
		}
		memcpy(s->types[s->n_types], line + start, i - start);
		s->types[s->n_types][i - start] = '\0';
		s->n_types++;
	}
	if(i < len) {
		snprintf(err, errsz, "%s:%d: more than %d names on a section line", file, number,
			D_PRJ_MAX_TYPES);
		return false;
	}
	if(s->n_types == 0) {
		snprintf(err, errsz, "%s:%d: a section line names nothing", file, number);
		return false;
	}
	s->deferred = (strcmp(s->types[0], "deferred") == 0);
	return true;
}

bool dprj_parse(d_prj * p, char *text, size_t len, const char *file, char *err,
	size_t errsz)
{
	size_t i = 0;
	int line = 1;
	bool open = false;
	size_t start = 0;

	assert(p != NULL);
	assert(text != NULL);
	assert(file != NULL);
	assert(errsz > 0);

	memset(p, 0, sizeof(*p));
	p->text = text;
	p->len = len;
	while(i <= len) {
		size_t end = i;
		while(end < len && text[end] != '\n') {
			end++;
		}
		const size_t n = end - i;
		if(n >= 6 && memcmp(text + i, "-- hc:", 6) == 0) {
			if(open) {
				p->sec[p->n_sec - 1].len = i - p->sec[p->n_sec - 1].start;
			}
			if(p->n_sec >= D_PRJ_MAX_SECTIONS) {
				snprintf(err, errsz, "%s: more than %d sections", file, D_PRJ_MAX_SECTIONS);
				return false;
			}
			d_prj_section *s = &p->sec[p->n_sec];
			memset(s, 0, sizeof(*s));
			s->line = line;
			s->start = (end < len) ? end + 1u : len;
			if(!marker_names(s, text + i, n, file, line, err, errsz)) {
				return false;
			}
			p->n_sec++;
			open = true;
			start = s->start;
		}
		else if(!open && !is_ignorable(text + i, n)) {
			snprintf(err, errsz, "%s:%d: statements before the first section line", file, line);
			return false;
		}
		if(end >= len) {
			break;
		}
		i = end + 1u;
		line++;
	}
	if(open) {
		p->sec[p->n_sec - 1].len = len - start;
	}
	else if(len > 0) {
		snprintf(err, errsz, "%s: no '-- hc:' section", file);
		return false;
	}
	return true;
}

/* ─────────────────────────── checks against the events ─────────────────────────── */

static bool known_type(const d_evctx_t * events, const char *type)
{
	for(int i = 0; i < events->n_events; i++) {
		if(strcmp(events->events[i].type, type) == 0) {
			return true;
		}
	}
	return false;
}

static bool is_reserved(const char *name)
{
	for(int i = 0; i < (int)(sizeof(RESERVED) / sizeof(RESERVED[0])); i++) {
		if(strcmp(RESERVED[i], name) == 0) {
			return true;
		}
	}
	return false;
}

/* What a file may carry: the hand-written one its objects and its deferred
 * list; the generated one its objects and the rebuild. */
static bool allowed(const char *name, bool hand)
{
	if(strcmp(name, "objects") == 0) {
		return true;
	}
	return hand ? (strcmp(name, "deferred") == 0) : (strcmp(name, "rebuild") == 0);
}

bool dprj_check(const d_prj * p, const d_evctx_t * events, bool hand, char *err,
	size_t errsz)
{
	assert(p != NULL);
	assert(events != NULL);
	assert(errsz > 0);

	for(int i = 0; i < p->n_sec; i++) {
		const d_prj_section *s = &p->sec[i];
		for(int t = 0; t < s->n_types; t++) {
			const char *name = s->types[t];
			if(strcmp(name, "deferred") == 0) {
				if(t != 0 || !hand || s->n_types < 2) {
					snprintf(err, errsz, "section %d: the deferred list is written in this"
						" file as '-- hc: deferred <type>…', types and nothing else", s->line);
					return false;
				}
				continue;
			}
			if(is_reserved(name)) {
				if(t != 0 || s->n_types != 1) {
					snprintf(err, errsz, "section %d: '%s' stands alone on its line",
						s->line, name);
					return false;
				}
				if(!allowed(name, hand)) {
					snprintf(err, errsz, "section %d: '%s' is not written in this file",
						s->line, name);
					return false;
				}
				continue;
			}
			if(!known_type(events, name)) {
				snprintf(err, errsz, "section %d: %s is not an event type", s->line, name);
				return false;
			}
			if(hand && !s->deferred && dprj_find(p, name) != s) {
				snprintf(err, errsz, "section %d: %s is projected twice by hand", s->line, name);
				return false;
			}
		}
		if(hand && s->deferred && !only_comments(p, s)) {
			snprintf(err, errsz, "section %d: the deferred list carries statements", s->line);
			return false;
		}
	}
	return true;
}

const d_prj_section *dprj_find(const d_prj * p, const char *type)
{
	for(int i = 0; i < p->n_sec; i++) {
		const d_prj_section *s = &p->sec[i];
		if(s->deferred) {
			continue;
		}
		for(int t = 0; t < s->n_types; t++) {
			if(strcmp(s->types[t], type) == 0) {
				return s;
			}
		}
	}
	return NULL;
}

bool dprj_is_deferred(const d_prj * p, const char *type)
{
	for(int i = 0; i < p->n_sec; i++) {
		const d_prj_section *s = &p->sec[i];
		if(!s->deferred) {
			continue;
		}
		for(int t = 1; t < s->n_types; t++) {
			if(strcmp(s->types[t], type) == 0) {
				return true;
			}
		}
	}
	return false;
}

bool dprj_coverage(const d_prj * hand, const d_prj * generated,
	const d_evctx_t * events, char *err, size_t errsz)
{
	for(int i = 0; i < events->n_events; i++) {
		const char *type = events->events[i].type;
		const bool deferred = dprj_is_deferred(hand, type);
		const bool projected = (dprj_find(hand, type) != NULL)
			|| (dprj_find(generated, type) != NULL);
		if(deferred && projected) {
			snprintf(err, errsz, "event %s is deferred and projected", type);
			return false;
		}
		if(!deferred && !projected) {
			snprintf(err, errsz, "event %s has no projection: write one in"
				" core/projections.sql or list it under '-- hc: deferred'", type);
			return false;
		}
	}
	return true;
}

/* ─────────────────────────── the statements on the schema ─────────────────────────── */

static bool fail_sql(char *err, size_t errsz, const char *what, const char *file,
	int line, sqlite3 *db)
{
	snprintf(err, errsz, "%s (section at %s:%d): %s", what, file, line,
		(db != NULL) ? sqlite3_errmsg(db) : "no message");
	return false;
}

/* The text of a section, NUL-terminated for the engine. */
static char *section_text(const d_prj * p, const d_prj_section * s)
{
	char *copy = malloc(s->len + 1u);

	if(copy == NULL) {
		return NULL;
	}
	memcpy(copy, p->text + s->start, s->len);
	copy[s->len] = '\0';
	return copy;
}

static bool exec_section(sqlite3 *db, const d_prj * p, const d_prj_section *s,
	const char *file, char *err, size_t errsz)
{
	char *text = section_text(p, s);
	bool ok;

	if(text == NULL) {
		snprintf(err, errsz, "out of memory");
		return false;
	}
	ok = (sqlite3_exec(db, text, NULL, NULL, NULL) == SQLITE_OK);
	if(!ok) {
		fail_sql(err, errsz, "the objects do not execute", file, s->line, db);
	}
	free(text);
	return ok;
}

static bool prepare_section(sqlite3 *db, const d_prj * p, const d_prj_section *s,
	int max_params, const char *file, char *err, size_t errsz)
{
	char *text = section_text(p, s);
	const char *cur;
	int n = 0;
	bool ok = true;

	if(text == NULL) {
		snprintf(err, errsz, "out of memory");
		return false;
	}
	cur = text;
	while(ok && *cur != '\0') {
		sqlite3_stmt *st = NULL;
		const char *tail = NULL;
		if(n >= PRJ_MAX_STATEMENTS) {
			snprintf(err, errsz, "more than %d statements in the section at %s:%d", n, file,
				s->line);
			ok = false;
			break;
		}
		if(sqlite3_prepare_v2(db, cur, -1, &st, &tail) != SQLITE_OK) {
			snprintf(err, errsz, "a statement does not prepare (section at %s:%d): %s"
				" — the statement starts: %.160s", file, s->line, sqlite3_errmsg(db), cur);
			ok = false;
			break;
		}
		if(st != NULL) {
			const int np = sqlite3_bind_parameter_count(st);
			if(np > max_params) {
				snprintf(err, errsz, "a statement of the section at %s:%d takes %d"
					" parameters; the fold binds %d", file, s->line, np, max_params);
				ok = false;
			}
			(void)sqlite3_finalize(st);
			n++;
		}
		cur = tail;
	}
	free(text);
	return ok;
}

/* objects first (both files), then every other section. */
static bool run_objects(sqlite3 *db, const d_prj * files[2], const char *names[2],
	char *err, size_t errsz)
{
	for(int f = 0; f < 2; f++) {
		for(int i = 0; i < files[f]->n_sec; i++) {
			const d_prj_section *s = &files[f]->sec[i];
			if(strcmp(s->types[0], "objects") == 0
				&& !exec_section(db, files[f], s, names[f], err, errsz)) {
				return false;
			}
		}
	}
	return true;
}

static bool prepare_all(sqlite3 *db, const d_prj * files[2], const char *names[2],
	char *err, size_t errsz)
{
	for(int f = 0; f < 2; f++) {
		for(int i = 0; i < files[f]->n_sec; i++) {
			const d_prj_section *s = &files[f]->sec[i];
			const bool objects = (strcmp(s->types[0], "objects") == 0);
			const bool rebuild = (strcmp(s->types[0], "rebuild") == 0);
			if(objects) {
				continue; /* executed above */
			}
			if(!prepare_section(db, files[f], s, (rebuild || s->deferred) ? 0 : 2,
				names[f], err, errsz)) {
				return false;
			}
		}
	}
	return true;
}

bool dprj_validate_sql(const d_prj * hand, const d_prj * generated,
	const char *schema_sql, char *err, size_t errsz)
{
	const d_prj *files[2] = { generated, hand };
	const char *names[2] = { "hc_records.sql", "core/projections.sql" };
	sqlite3 *db = NULL;
	bool ok;

	assert(hand != NULL);
	assert(generated != NULL);
	assert(schema_sql != NULL);
	assert(errsz > 0);

	if(sqlite3_open(":memory:", &db) != SQLITE_OK) {
		snprintf(err, errsz, "cannot open a database for the check");
		(void)sqlite3_close(db);
		return false;
	}
	if(sqlite3_exec(db, schema_sql, NULL, NULL, NULL) != SQLITE_OK) {
		ok = fail_sql(err, errsz, "the schema does not execute", "schema.sql", 0, db);
	}
	else {
		ok = run_objects(db, files, names, err, errsz)
			&& prepare_all(db, files, names, err, errsz);
	}
	(void)sqlite3_close(db);
	return ok;
}
