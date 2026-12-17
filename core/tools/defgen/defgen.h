/* defgen.h — the D49 generator's internal model: what sql.c parses,
 * what the emitters consume, and the diagnostics convention.
 *
 * The generator reads core/schema.sql (a strict DDL dialect, see the header
 * of that file) and the events directory (JSON Schema payload definitions) and
 * derives the physical diagrams in docs/design/db/ and the C structures and
 * codecs in core/gen/ (13 §5). Everything here is host-tool-only.
 *
 * Fixed limits everywhere: a schema that outgrows them fails the build
 * rather than growing silently (Power of Ten rule 2).
 */
#ifndef HC_DEFGEN_H
#define HC_DEFGEN_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_json.h"

#define D_NAMESZ 64
#define D_TEXTSZ 256
#define D_MAX_AREAS 8
#define D_MAX_TABLES 96
#define D_MAX_COLS 32
#define D_MAX_NOTES 24
#define D_MAX_INDEXES 64
#define D_MAX_INDEX_COLS 8
#define D_MAX_ENUM 16
#define D_MAX_PROPS 48
#define D_MAX_EVENTS 96
#define D_MAX_DEFS 32
#define D_MAX_ERR 256

/* Column types — the five the dialect accepts. */
typedef enum {
	D_T_TEXT,
	D_T_INT,
	D_T_DATE,
	D_T_JSON,
	D_T_BOOL
} d_type_t;

/* Fixed string formats the codecs know how to validate (core/src/hc_valid.c). */
typedef enum {
	D_FMT_NONE = 0,
	D_FMT_UUID7,
	D_FMT_DATE,
	D_FMT_HLC,
	D_FMT_LANG
} d_fmt_t;

typedef struct {
	char name[D_NAMESZ];
	d_type_t type;
	bool not_null;
	bool pk;
	bool fk;
	char fk_table[D_NAMESZ];
	char fk_col[D_NAMESZ];
	char label[D_NAMESZ]; /* relation label for the diagram, may be empty */
} d_col_t;

typedef struct {
	char name[D_NAMESZ];
	int area; /* index into d_ctx_t.areas */
	char *note[D_MAX_NOTES]; /* tnote lines, arena-owned */
	int n_note;
	d_col_t cols[D_MAX_COLS];
	int n_cols;
} d_tab_t;

typedef struct {
	char name[D_NAMESZ]; /* area key, e.g. "inventory" */
	char file[D_NAMESZ]; /* output basename, e.g. "02-inventory" */
	char title[D_TEXTSZ];
	char *note[D_MAX_NOTES]; /* legend lines, arena-owned */
	int n_note;
} d_area_t;

typedef struct {
	char name[D_NAMESZ];
	char table[D_NAMESZ];
	char cols[D_MAX_INDEX_COLS][D_NAMESZ];
	int n_cols;
	bool unique;
} d_index_t;

typedef struct {
	d_area_t areas[D_MAX_AREAS];
	int n_areas;
	d_tab_t tables[D_MAX_TABLES];
	int n_tables;
	d_index_t indexes[D_MAX_INDEXES];
	int n_indexes;
	int cur_area; /* index of the area new tables join */
	char err[D_MAX_ERR];
	hc_arena arena;
} d_ctx_t;

/* ─────────────────────────── sql.c ─────────────────────────── */

/* Read and parse one schema file into ctx. On failure returns false and
 * fills ctx->err with file, line and column. */
bool dsql_parse_file(d_ctx_t * ctx, const char *path);

/* The cross-checks that do not need the events: unique names, resolvable
 * foreign keys, every table inside an area. */
bool dsql_check(d_ctx_t * ctx);

/* ─────────────────────────── events.c ─────────────────────────── */

/* A payload schema node: an object schema holds props; an array schema
 * holds items; scalars hold their constraints. */
typedef struct d_schema d_schema_t;
typedef struct {
	char name[D_NAMESZ]; /* wire key */
	bool required;
	char hc_column[D_NAMESZ]; /* wire key → schema.sql column, or empty */
	d_schema_t *schema; /* arena-owned */
} d_prop_t;

struct d_schema {
	int type; /* d_type_t extended with array/object/raw — see below */
	bool nullable; /* the value may also be null: an explicit unset */
	d_fmt_t fmt;
	bool has_min, has_max;
	long long min, max;
	long long min_length;
	char enum_val[D_MAX_ENUM][D_NAMESZ];
	int n_enum;
	d_prop_t *props; /* object: the properties, in declaration order */
	int n_props;
	d_schema_t *items; /* array: the element schema */
};

/* Schema node types: the five scalar-ish kinds plus containers. */
enum {
	D_S_STRING = 0,
	D_S_INT,
	D_S_BOOL,
	D_S_ARRAY,
	D_S_OBJECT,
	D_S_RAW /* any JSON, kept verbatim */
};

typedef struct {
	char type[D_NAMESZ]; /* the event type, e.g. "stock.in" */
	int version;
	char file[D_TEXTSZ];
	char table[D_NAMESZ]; /* hcColumns binding, or empty */
	d_schema_t *root;     /* an object schema */
} d_event_t;

typedef struct {
	char name[D_NAMESZ]; /* $defs key */
	d_schema_t *schema;
} d_def_t;

typedef struct {
	d_event_t events[D_MAX_EVENTS];
	int n_events;
	d_def_t defs[D_MAX_DEFS];
	int n_defs;
	char err[D_MAX_ERR];
	hc_arena arena;
} d_evctx_t;

/* Parse defs.json (the shared $defs) from `path`. */
bool dev_load_defs(d_evctx_t * ctx, const char *path);

/* Parse every *.json in `dir` except defs.json; sorts by event type. */
bool dev_load_events(d_evctx_t * ctx, const char *dir);

/* Cross-checks across events, defs and the parsed schema: every
 * hcColumns/hcColumn binding exists, upsert payloads match their table. */
bool dev_check(d_evctx_t * ctx, const d_ctx_t * schema);

/* ─────────────────────────── emit_puml.c ─────────────────────────── */

/* Write one diagram per area into `dir/<file>.puml`. */
bool dpuml_emit(d_ctx_t * ctx, const char *dir);

/* ─────────────────────────── emit_c.c ─────────────────────────── */

/* Write gen/hc_events.h and gen/hc_events.c into `dir`. */
bool dc_emit(const d_evctx_t * events, const char *dir, char *err,
	size_t errsz);

/* ─────────────────────────── shared helpers ─────────────────────────── */

/* True when `s` is a lowercase snake_case identifier. */
bool d_is_ident(const char *s);

/* The snake_case C spelling of an event type: "stock.in" → "stock_in".
 * Writes at most size-1 bytes plus the terminator. */
void d_c_name(const char *type, char *out, size_t size);

/* Read a whole file, at most D_FILE_MAX bytes, into malloc'd memory that
 * the caller frees; NULL on failure (message into err). */
#define D_FILE_MAX (4u * 1024u * 1024u)
char *d_read_file(const char *path, size_t * len_out, char *err, size_t errsz);

/* Write data[0..len) to path, replacing it. */
bool d_write_file(const char *path, const char *data, size_t len, char *err,
	size_t errsz);

#endif /* HC_DEFGEN_H */
