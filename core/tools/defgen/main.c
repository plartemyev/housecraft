/* main.c — defgen: the D49 generator's entry point (13 §5).
 *
 * Reads core/schema.sql, the events directory and core/projections.sql,
 * cross-checks them against each other, and writes the physical diagrams
 * (docs/design/db/), the C structures and codecs and the SQL the store
 * executes (core/gen/). Deterministic: the same inputs give byte-identical
 * outputs, which is what check.sh asserts.
 */

#include "defgen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *arg_value(int argc, char * argv[], int * i,
	const char * name)
{
	if(*i + 1 >= argc || strcmp(argv[*i], name) != 0) {
		return NULL;
	}
	(*i)++; /* now at the value; the loop's i++ moves past it */
	return argv[*i];
}

static void usage(void)
{
	(void)fprintf(stderr,
		"usage: defgen --schema core/schema.sql --events core/events"
		" --projections core/projections.sql"
		" --projections-snap core/projections_snap.sql --catalogs core/catalogs"
		" --gen core/gen --puml docs/design/db\n");
}

/* The SQL the store executes: the record projections derived here, the
 * hand-written ones checked against them, both embedded with the schema. */
static int emit_sql(const char *schema_path, const char *projections_path,
	const char *snap_path, const char *gen_dir, const d_ctx_t * sctx,
	const d_evctx_t * ectx)
{
	char err[D_MAX_ERR];
	char *schema_sql = NULL, *hand_text = NULL, *snap_text = NULL;
	size_t schema_len = 0, hand_len = 0, snap_len = 0;
	hc_buf records, records_snap;
	d_prj hand, snap, generated;
	bool ok = hc_buf_init(&records, 64u * 1024u)
		&& hc_buf_init(&records_snap, 64u * 1024u);

	err[0] = '\0';
	if(ok) {
		schema_sql = d_read_file(schema_path, &schema_len, err, sizeof(err));
		hand_text = (err[0] == '\0')
			? d_read_file(projections_path, &hand_len, err, sizeof(err)) : NULL;
		snap_text = (err[0] == '\0')
			? d_read_file(snap_path, &snap_len, err, sizeof(err)) : NULL;
		ok = (schema_sql != NULL) && (hand_text != NULL) && (snap_text != NULL);
	}
	if(ok) {
		ok = dprj_parse(&hand, hand_text, hand_len, "core/projections.sql", err,
			sizeof(err))
			&& dprj_check(&hand, ectx, true, err, sizeof(err))
			&& dprj_parse(&snap, snap_text, snap_len, "core/projections_snap.sql",
				err, sizeof(err))
			&& dprj_check(&snap, ectx, true, err, sizeof(err))
			&& dsql_emit_records(sctx, ectx, &records, err, sizeof(err))
			&& dsql_emit_records_snap(sctx, ectx, &records_snap, err, sizeof(err));
	}
	/* written before the check, so that a statement the engine refuses can
	 * be read where it was generated */
	if(ok) {
		char path[1024];
		char path2[1024];
		(void)snprintf(path, sizeof(path), "%s/hc_records.sql", gen_dir);
		ok = d_write_file(path, records.data, records.len, err, sizeof(err));
		(void)snprintf(path2, sizeof(path2), "%s/hc_records_snap.sql", gen_dir);
		ok = ok && d_write_file(path2, records_snap.data, records_snap.len, err,
			sizeof(err));
	}
	if(ok) {
		d_prj generated_snap;
		ok = dprj_parse(&generated, records.data, records.len, "hc_records.sql", err,
				sizeof(err))
			&& dprj_check(&generated, ectx, false, err, sizeof(err))
			&& dprj_parse(&generated_snap, records_snap.data, records_snap.len,
				"hc_records_snap.sql", err, sizeof(err))
			&& dprj_check(&generated_snap, ectx, false, err, sizeof(err))
			&& dprj_coverage(&hand, &generated, ectx, err, sizeof(err))
			&& dprj_coverage(&snap, &generated_snap, ectx, err, sizeof(err))
			&& dprj_validate_sql(&hand, &generated, schema_sql, err, sizeof(err))
			&& dprj_validate_sql(&snap, &generated_snap, schema_sql, err, sizeof(err));
	}
	if(ok) {
		ok = dsql_emit_embed(gen_dir, schema_sql, schema_len,
			records.data, records.len, records_snap.data, records_snap.len,
			hand_text, hand_len, snap_text, snap_len, err, sizeof(err));
	}
	if(!ok) {
		(void)fprintf(stderr, "defgen: %s\n",
			(err[0] != '\0') ? err : "out of memory or a file that cannot be read");
	}
	hc_buf_free(&records);
	hc_buf_free(&records_snap);
	free(schema_sql);
	free(hand_text);
	free(snap_text);
	return ok ? 0 : 1;
}

int main(int argc, char * argv[])
{
	const char *schema_path = NULL;
	const char *events_dir = NULL;
	const char *projections_path = NULL;
	const char *snap_path = NULL;
	const char *catalogs_dir = NULL;
	const char *gen_dir = NULL;
	const char *puml_dir = NULL;

	for(int i = 1; i < argc; i++) {
		const char *v;
		if((v = arg_value(argc, argv, &i, "--schema")) != NULL) {
			schema_path = v;
		} else if((v = arg_value(argc, argv, &i, "--events")) != NULL) {
			events_dir = v;
		} else if((v = arg_value(argc, argv, &i, "--projections")) != NULL) {
			projections_path = v;
		} else if((v = arg_value(argc, argv, &i, "--projections-snap")) != NULL) {
			snap_path = v;
		} else if((v = arg_value(argc, argv, &i, "--catalogs")) != NULL) {
			catalogs_dir = v;
		} else if((v = arg_value(argc, argv, &i, "--gen")) != NULL) {
			gen_dir = v;
		} else if((v = arg_value(argc, argv, &i, "--puml")) != NULL) {
			puml_dir = v;
		} else {
			usage();
			return 2;
		}
	}
	if(schema_path == NULL || puml_dir == NULL || events_dir == NULL
		|| gen_dir == NULL || projections_path == NULL || snap_path == NULL
		|| catalogs_dir == NULL) {
		usage();
		return 2;
	}

	d_ctx_t sctx;
	memset(&sctx, 0, sizeof(sctx));
	if(!hc_arena_init(&sctx.arena, 64u * 1024u, 32u * 1024u * 1024u)) {
		(void)fprintf(stderr, "defgen: out of memory\n");
		return 1;
	}
	if(!dsql_parse_file(&sctx, schema_path)) {
		(void)fprintf(stderr, "defgen: %s\n", sctx.err);
		return 1;
	}
	if(!dsql_check(&sctx)) {
		(void)fprintf(stderr, "defgen: %s\n", sctx.err);
		return 1;
	}
	if(!dpuml_emit(&sctx, puml_dir)) {
		(void)fprintf(stderr, "defgen: %s\n", sctx.err);
		return 1;
	}

	d_evctx_t ectx;
	memset(&ectx, 0, sizeof(ectx));
	char defs_path[512];
	snprintf(defs_path, sizeof(defs_path), "%s/defs.json", events_dir);
	if(!dev_load_defs(&ectx, defs_path)) {
		(void)fprintf(stderr, "defgen: %s\n", ectx.err);
		return 1;
	}
	if(!dev_load_events(&ectx, events_dir)) {
		(void)fprintf(stderr, "defgen: %s\n", ectx.err);
		return 1;
	}
	if(!dev_check(&ectx, &sctx)) {
		(void)fprintf(stderr, "defgen: %s\n", ectx.err);
		return 1;
	}
	char err[D_MAX_ERR];
	if(!dc_emit(&ectx, gen_dir, err, sizeof(err))) {
		(void)fprintf(stderr, "defgen: %s\n", err);
		return 1;
	}
	if(emit_sql(schema_path, projections_path, snap_path, gen_dir, &sctx, &ectx)
		!= 0) {
		return 1;
	}
	if(!dcat_emit(catalogs_dir, gen_dir, err, sizeof(err))) {
		(void)fprintf(stderr, "defgen: %s\n", err);
		return 1;
	}

	(void)printf("defgen: %d tables in %d areas, %d event codecs\n",
		sctx.n_tables, sctx.n_areas, ectx.n_events);
	hc_arena_free(&sctx.arena);
	hc_arena_free(&ectx.arena);
	return 0;
}
