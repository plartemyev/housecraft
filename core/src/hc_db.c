/* hc_db.c — see hc_db.h. The core's one file that calls SQLite. */

#include "hc_db.h"

#include <assert.h>
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

struct hc_db {
	sqlite3 *db;
};

struct hc_stmt {
	sqlite3_stmt *st;
};

bool hc_db_open(hc_db ** out, const char *path)
{
	assert(out != NULL);

	hc_db *h = calloc(1u, sizeof(*h));
	if(h == NULL) {
		return false;
	}
	if(sqlite3_open_v2((path != NULL) ? path : ":memory:", &h->db,
		SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
		(void)sqlite3_close_v2(h->db);
		free(h);
		return false;
	}
	(void)sqlite3_busy_timeout(h->db, 5000);
	const char *pragmas = (path != NULL)
		? "PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;"
		  " PRAGMA foreign_keys = OFF;"
		: "PRAGMA foreign_keys = OFF;";
	if(sqlite3_exec(h->db, pragmas, NULL, NULL, NULL) != SQLITE_OK) {
		(void)sqlite3_close_v2(h->db);
		free(h);
		return false;
	}
	*out = h;
	return true;
}

void hc_db_close(hc_db * db)
{
	if(db == NULL) {
		return;
	}
	/* every statement is finalized by its owner; this frees what is left */
	(void)sqlite3_close_v2(db->db);
	free(db);
}

bool hc_db_exec(hc_db * db, const char *sql)
{
	assert(db != NULL);
	assert(sql != NULL);

	return sqlite3_exec(db->db, sql, NULL, NULL, NULL) == SQLITE_OK;
}

bool hc_db_prepare(hc_db * db, const char *sql, const char **cursor,
	hc_stmt ** out)
{
	assert(db != NULL);
	assert(sql != NULL);
	assert(cursor != NULL);
	assert(out != NULL);

	hc_stmt *h = calloc(1u, sizeof(*h));
	if(h == NULL) {
		return false;
	}
	const char *tail = NULL;
	if(sqlite3_prepare_v2(db->db, sql, -1, &h->st, &tail) != SQLITE_OK) {
		free(h);
		return false;
	}
	*cursor = tail;
	*out = NULL;
	if(h->st == NULL) {
		free(h); /* nothing but whitespace and comments were left */
	}
	else {
		*out = h;
	}
	return true;
}

void hc_stmt_free(hc_stmt * st)
{
	if(st == NULL) {
		return;
	}
	(void)sqlite3_finalize(st->st);
	free(st);
}

bool hc_stmt_bind_text(hc_stmt * st, int index, const char *text)
{
	assert(st != NULL);
	assert(text != NULL);

	return sqlite3_bind_text(st->st, index, text, -1, SQLITE_TRANSIENT) == SQLITE_OK;
}

bool hc_stmt_bind_int(hc_stmt * st, int index, int64_t value)
{
	assert(st != NULL);

	return sqlite3_bind_int64(st->st, index, value) == SQLITE_OK;
}

bool hc_stmt_bind_null(hc_stmt * st, int index)
{
	assert(st != NULL);

	return sqlite3_bind_null(st->st, index) == SQLITE_OK;
}

int hc_stmt_params(const hc_stmt * st)
{
	assert(st != NULL);

	return sqlite3_bind_parameter_count(st->st);
}

bool hc_stmt_run(hc_stmt * st)
{
	assert(st != NULL);

	/* the statement goes back whether the step succeeded or not: one left
	 * un-reset refuses its next binding */
	const int stepped = sqlite3_step(st->st);
	const int reset = sqlite3_reset(st->st);

	return stepped == SQLITE_DONE && reset == SQLITE_OK;
}

bool hc_stmt_step(hc_stmt * st)
{
	assert(st != NULL);

	return sqlite3_step(st->st) == SQLITE_ROW;
}

bool hc_stmt_reset(hc_stmt * st)
{
	assert(st != NULL);

	return sqlite3_reset(st->st) == SQLITE_OK;
}

int hc_stmt_columns(const hc_stmt * st)
{
	assert(st != NULL);

	return sqlite3_column_count(st->st);
}

bool hc_stmt_null(const hc_stmt * st, int col)
{
	assert(st != NULL);

	return sqlite3_column_type(st->st, col) == SQLITE_NULL;
}

const char *hc_stmt_text(const hc_stmt * st, int col)
{
	assert(st != NULL);

	return (const char *)sqlite3_column_text(st->st, col);
}

int64_t hc_stmt_int(const hc_stmt * st, int col)
{
	assert(st != NULL);

	return sqlite3_column_int64(st->st, col);
}

bool hc_db_begin(hc_db * db)
{
	return hc_db_exec(db, "BEGIN IMMEDIATE");
}

bool hc_db_commit(hc_db * db)
{
	return hc_db_exec(db, "COMMIT");
}

bool hc_db_rollback(hc_db * db)
{
	return hc_db_exec(db, "ROLLBACK");
}

int hc_db_changes(hc_db * db)
{
	assert(db != NULL);

	return sqlite3_changes(db->db);
}

const char *hc_db_error(const hc_db * db)
{
	assert(db != NULL);

	return sqlite3_errmsg(db->db);
}

const char *hc_db_version(void)
{
	return sqlite3_libversion();
}
