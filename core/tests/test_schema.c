/* test_schema.c — the schema is executable SQL.
 *
 * Runs core/schema.sql on an in-memory SQLite database; any statement the
 * engine refuses fails the test. The foreign keys are switched on first,
 * as the store will do (spike 3), so declared references are checked too.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sqlite3.h>

int main(int argc, char * argv[])
{
	if(argc != 2) {
		(void)fprintf(stderr, "usage: test_schema <schema.sql>\n");
		return 2;
	}
	FILE *f = fopen(argv[1], "rb");
	if(f == NULL) {
		(void)fprintf(stderr, "cannot open %s\n", argv[1]);
		return 2;
	}
	static char sql[256u * 1024u];
	size_t n = fread(sql, 1u, sizeof(sql) - 1u, f);
	(void)fclose(f);
	if(n == 0 || n >= sizeof(sql) - 1u) {
		(void)fprintf(stderr, "schema.sql unreadable or too large\n");
		return 2;
	}
	sql[n] = '\0';

	sqlite3 *db = NULL;
	if(sqlite3_open(":memory:", &db) != SQLITE_OK) {
		(void)fprintf(stderr, "cannot open the in-memory database\n");
		return 1;
	}
	char *err = NULL;
	int rc = sqlite3_exec(db, "PRAGMA foreign_keys = ON;", NULL, NULL,
		&err);
	if(rc == SQLITE_OK) {
		rc = sqlite3_exec(db, sql, NULL, NULL, &err);
	}
	if(rc != SQLITE_OK) {
		(void)fprintf(stderr, "schema.sql refused: %s\n",
			err != NULL ? err : "(no message)");
		sqlite3_free(err);
		(void)sqlite3_close(db);
		return 1;
	}
	sqlite3_free(err);

	/* The event log, the projection the fold writes first. */
	rc = sqlite3_exec(db,
		"INSERT INTO device(id, kind, public_key)"
		" VALUES ('d1', 'client', 'k');"
		"INSERT INTO event(dev, seq, hlc, grp, type, version, payload, sig)"
		" VALUES ('d1', 1, '0194d5a2e1b87d109f3c', NULL,"
		" 'stock.in', 1, '{}', 'sig');"
		"SELECT count(*) FROM event;", NULL, NULL, &err);
	if(rc != SQLITE_OK) {
		(void)fprintf(stderr, "the event log does not take an event: %s\n",
			err != NULL ? err : "(no message)");
		sqlite3_free(err);
		(void)sqlite3_close(db);
		return 1;
	}
	sqlite3_free(err);
	(void)sqlite3_close(db);
	(void)printf("schema: executes on SQLite, foreign keys on\n");
	return 0;
}
