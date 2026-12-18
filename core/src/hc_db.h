/* hc_db.h — the database handle: the one place the core calls SQLite
 * (13 §2: storage, behind one file).
 *
 * A thin, checked wrapper and nothing of the store's logic: open, a script,
 * statements with text and integer parameters, rows stepped and read, the
 * transaction. The engine is the bundled one (public domain,
 * third_party/PIN), the same on the host and on both ABIs.
 *
 * Foreign keys are declared in the schema and are not enforced here. Two
 * of the schema's own rules would fail them: an empty key column means
 * "none" (stock_level.lot_id of a kind tracked in bulk), and events arrive
 * in any order, a reference before what it refers to. They stay what the
 * diagrams show and what a check can ask for (PRAGMA foreign_key_check).
 */
#ifndef HC_DB_H
#define HC_DB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct hc_db hc_db;
typedef struct hc_stmt hc_stmt;

/* Open the database at path, creating it when absent; in memory when path
 * is NULL. A file runs in WAL mode at synchronous NORMAL: robust across a
 * process crash, the last commits may be lost across a power cut and the
 * file never corrupted. */
bool hc_db_open(hc_db ** out, const char *path);
void hc_db_close(hc_db * db);

/* Run a script of statements that take no parameters. */
bool hc_db_exec(hc_db * db, const char *sql);

/* The next statement of a script: the cursor moves past it, and *out is
 * NULL when only whitespace and comments were left. */
bool hc_db_prepare(hc_db * db, const char *sql, const char **cursor,
	hc_stmt **out);
void hc_stmt_free(hc_stmt * st);

bool hc_stmt_bind_text(hc_stmt * st, int index, const char *text);
bool hc_stmt_bind_int(hc_stmt * st, int index, int64_t value);
bool hc_stmt_bind_null(hc_stmt * st, int index);
/* How many parameters the statement takes. */
int hc_stmt_params(const hc_stmt * st);

/* Step a statement that returns no rows to its end. */
bool hc_stmt_run(hc_stmt * st);
/* True while a row is waiting; false at the end and on an error. */
bool hc_stmt_step(hc_stmt * st);
/* Give the statement back; true when its run ended without an error (the
 * message of one stays in the database: hc_db_error). */
bool hc_stmt_reset(hc_stmt * st);

int hc_stmt_columns(const hc_stmt * st);
bool hc_stmt_null(const hc_stmt * st, int col);
/* The column as text; NULL when the column is, and gone at the next step
 * or reset. Integers come back as integers. */
const char *hc_stmt_text(const hc_stmt * st, int col);
int64_t hc_stmt_int(const hc_stmt * st, int col);

bool hc_db_begin(hc_db * db); /* immediate: the write lock is taken now */
bool hc_db_commit(hc_db * db);
bool hc_db_rollback(hc_db * db);

/* How many rows the last statement on this connection changed. */
int hc_db_changes(hc_db * db);

/* The message of the last error on this connection. */
const char *hc_db_error(const hc_db * db);

/* The engine's version. */
const char *hc_db_version(void);

#endif /* HC_DB_H */
