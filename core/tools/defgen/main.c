/* main.c — defgen: the D49 generator's entry point (13 §5).
 *
 * Reads core/schema.sql and the events directory, cross-checks them against
 * each other, and writes the physical diagrams (docs/design/db/) and the
 * C structures and codecs (core/gen/). Deterministic: the same inputs give
 * byte-identical outputs, which is what check.sh asserts.
 */

#include "defgen.h"

#include <stdio.h>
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
		" --gen core/gen --puml docs/design/db\n");
}

int main(int argc, char * argv[])
{
	const char *schema_path = NULL;
	const char *events_dir = NULL;
	const char *gen_dir = NULL;
	const char *puml_dir = NULL;

	for(int i = 1; i < argc; i++) {
		const char *v;
		if((v = arg_value(argc, argv, &i, "--schema")) != NULL) {
			schema_path = v;
		} else if((v = arg_value(argc, argv, &i, "--events")) != NULL) {
			events_dir = v;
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
		|| gen_dir == NULL) {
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

	(void)printf("defgen: %d tables in %d areas, %d event codecs\n",
		sctx.n_tables, sctx.n_areas, ectx.n_events);
	hc_arena_free(&sctx.arena);
	hc_arena_free(&ectx.arena);
	return 0;
}
