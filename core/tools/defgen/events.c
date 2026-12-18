/* events.c — the loader of the payload schemas (the events directory).
 *
 * Each file defines one event type: an object schema with "hcType" and
 * "hcVersion" beside it. defs.json holds the shared "$defs" that properties
 * reference by name. Parsing builds the d_schema_t tree with an explicit
 * stack — no recursion (Power of Ten rule 1, as read in 06 §16).
 *
 * The subset is strict: known keys only, integer bounds, string enums,
 * four fixed string formats, references into $defs only. Anything else
 * fails with the file and the position.
 */

#include "defgen.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define D_WORK_MAX 8192 /* schema-node conversion worklist */
#define D_MAX_REQUIRED 64

/* ─────────────────────────── schema nodes ─────────────────────────── */

typedef struct {
	const hc_jnode *jn; /* the JSON Schema node */
	d_schema_t *ds;     /* the model node to fill */
} d_work_t;

typedef struct {
	hc_arena *arena;
	d_def_t *defs;
	int n_defs;
	char err[D_MAX_ERR];
	char file[D_TEXTSZ];
} d_schemactx_t;

static void serr(d_schemactx_t * c, const hc_jnode * jn, const char *msg)
{
	if(c->err[0] != '\0') {
		return; /* the first error wins */
	}
	snprintf(c->err, sizeof(c->err), "%.200s: %.40s", c->file, msg);
	(void)jn;
}

static int fmt_of(const char *name)
{
	static const struct {
		const char *name;
		d_fmt_t fmt;
	} known[] = {
		{"uuid7", D_FMT_UUID7}, {"date", D_FMT_DATE},
		{"hlc", D_FMT_HLC}, {"lang", D_FMT_LANG},
	};
	for(size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if(strcmp(name, known[i].name) == 0) {
			return known[i].fmt;
		}
	}
	return -1;
}

static const d_def_t *find_def(d_schemactx_t * c, const char *name)
{
	for(int i = 0; i < c->n_defs; i++) {
		if(strcmp(c->defs[i].name, name) == 0) {
			return &c->defs[i];
		}
	}
	return NULL;
}

static int type_of(const char *name)
{
	static const struct {
		const char *name;
		int type;
	} known[] = {
		{"string", D_S_STRING}, {"integer", D_S_INT},
		{"boolean", D_S_BOOL}, {"array", D_S_ARRAY},
		{"object", D_S_OBJECT}, {"any", D_S_RAW},
	};
	for(size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if(strcmp(name, known[i].name) == 0) {
			return known[i].type;
		}
	}
	return -1;
}

/* Apply the constraints of a $defs entry to the referencing node. */
static bool merge_def(d_schemactx_t * c, d_schema_t * ds,
	const d_def_t * def)
{
	assert(c != NULL);
	assert(ds != NULL);
	assert(def != NULL);

	if(def->schema->type != D_S_STRING && def->schema->type != D_S_INT
		&& def->schema->type != D_S_BOOL) {
		serr(c, NULL, "a $defs entry must be a scalar constraint");
		return false;
	}
	if(ds->type == -1) {
		ds->type = def->schema->type;
	} else if(ds->type != def->schema->type) {
		serr(c, NULL, "the reference's type disagrees with the property's");
		return false;
	}
	if(def->schema->fmt != D_FMT_NONE) {
		if(ds->fmt != D_FMT_NONE && ds->fmt != def->schema->fmt) {
			serr(c, NULL, "two formats on one property");
			return false;
		}
		ds->fmt = def->schema->fmt;
	}
	if(def->schema->has_min) {
		ds->has_min = true;
		ds->min = def->schema->min;
	}
	if(def->schema->has_max) {
		ds->has_max = true;
		ds->max = def->schema->max;
	}
	if(def->schema->min_length > 0) {
		ds->min_length = def->schema->min_length;
	}
	for(int i = 0; i < def->schema->n_enum; i++) {
		if(ds->n_enum >= D_MAX_ENUM) {
			serr(c, NULL, "too many enum values");
			return false;
		}
		snprintf(ds->enum_val[ds->n_enum++], D_NAMESZ, "%s",
			def->schema->enum_val[i]);
	}
	return true;
}

/* Fill one model node from its JSON Schema node; children are queued on
 * the worklist. Returns the number queued, or -1 on error. */
static int fill_node(d_schemactx_t * c, d_work_t * work, int *n_work,
	const hc_jnode * jn, d_schema_t * ds)
{
	assert(c != NULL);
	assert(work != NULL);
	assert(n_work != NULL);
	assert(jn != NULL);
	assert(ds != NULL);

	ds->type = -1;
	ds->fmt = D_FMT_NONE;

	const hc_jnode *type = hc_jobj_get(jn, "type");
	if(type != NULL) {
		if(type->type == HC_J_STR) {
			ds->type = type_of(type->str);
			if(ds->type < 0) {
				serr(c, jn, "unknown type in a schema node");
				return -1;
			}
		} else if(type->type == HC_J_ARR) {
			/* ["string", "null"] — the nullable spelling: an
			 * explicit unset for the upsert fields (02 §10.3). */
			for(const hc_jnode * e = type->child; e != NULL;
				e = e->next) {
				if(e->type != HC_J_STR) {
					serr(c, jn, "a type list holds strings");
					return -1;
				}
				if(strcmp(e->str, "null") == 0) {
					ds->nullable = true;
					continue;
				}
				ds->type = type_of(e->str);
				if(ds->type < 0) {
					serr(c, jn, "unknown type in a schema node");
					return -1;
				}
			}
		} else {
			serr(c, jn, "type must be a string or a list");
			return -1;
		}
	}

	const hc_jnode *ref = hc_jobj_get(jn, "ref");
	if(ref != NULL) {
		if(ref->type != HC_J_STR) {
			serr(c, jn, "ref must be a name from defs.json");
			return -1;
		}
		const d_def_t *def = find_def(c, ref->str);
		if(def == NULL) {
			serr(c, jn, "ref names no $defs entry");
			return -1;
		}
		if(!merge_def(c, ds, def)) {
			return -1;
		}
	}

	const hc_jnode *fmt = hc_jobj_get(jn, "format");
	if(fmt != NULL) {
		if(fmt->type != HC_J_STR) {
			serr(c, jn, "format must be a string");
			return -1;
		}
		int f = fmt_of(fmt->str);
		if(f < 0) {
			serr(c, jn, "unknown format (the codecs know uuid7, date, hlc, lang)");
			return -1;
		}
		if(ds->fmt != D_FMT_NONE && ds->fmt != (d_fmt_t)f) {
			serr(c, jn, "two formats on one property");
			return -1;
		}
		ds->fmt = (d_fmt_t)f;
	}

	const hc_jnode *en = hc_jobj_get(jn, "enum");
	if(en != NULL) {
		if(en->type != HC_J_ARR) {
			serr(c, jn, "enum must be a list of strings");
			return -1;
		}
		for(const hc_jnode * e = en->child; e != NULL; e = e->next) {
			if(e->type != HC_J_STR) {
				serr(c, jn, "enum must be a list of strings");
				return -1;
			}
			if(ds->n_enum >= D_MAX_ENUM) {
				serr(c, jn, "too many enum values");
				return -1;
			}
			/* Enum values are the docs' vocabularies: lowercase
			 * words, hyphenated ("needs-service", 02 §4.2) and
			 * combined ("lot+unit", 02 §3.1) allowed. */
			bool name_ok = e->str[0] >= 'a' && e->str[0] <= 'z';
			for(const char *q = e->str; name_ok && *q != 0; q++) {
				char ch = *q;
				if(ch >= 'a' && ch <= 'z') {
					continue;
				}
				if(q != e->str && ((ch >= '0' && ch <= '9')
					|| ch == '_' || ch == '-' || ch == '+')) {
					continue;
				}
				name_ok = false;
			}
			if(!name_ok) {
				serr(c, jn, "enum values are lowercase words");
				return -1;
			}
			snprintf(ds->enum_val[ds->n_enum++], D_NAMESZ, "%s", e->str);
		}
	}

	const hc_jnode *mn = hc_jobj_get(jn, "min");
	if(mn != NULL) {
		if(mn->type != HC_J_NUM) {
			serr(c, jn, "min must be an integer");
			return -1;
		}
		ds->has_min = true;
		ds->min = mn->num;
	}
	const hc_jnode *mx = hc_jobj_get(jn, "max");
	if(mx != NULL) {
		if(mx->type != HC_J_NUM) {
			serr(c, jn, "max must be an integer");
			return -1;
		}
		ds->has_max = true;
		ds->max = mx->num;
	}
	const hc_jnode *ml = hc_jobj_get(jn, "minLength");
	if(ml != NULL) {
		if(ml->type != HC_J_NUM || ml->num < 0) {
			serr(c, jn, "minLength must be a non-negative integer");
			return -1;
		}
		ds->min_length = ml->num;
	}

	if(ds->type == D_S_OBJECT) {
		const hc_jnode *props = hc_jobj_get(jn, "properties");
		if(props == NULL) {
			/* An object without properties keeps its JSON verbatim. */
			ds->type = D_S_RAW;
			return 0;
		}
		if(props->type != HC_J_OBJ) {
			serr(c, jn, "properties must be an object");
			return -1;
		}
		int n = 0;
		for(const hc_jnode * e = props->child; e != NULL; e = e->next) {
			n++;
		}
		if(n > D_MAX_PROPS) {
			serr(c, jn, "too many properties in one object");
			return -1;
		}
		ds->n_props = n;
		ds->props = hc_arena_alloc(c->arena,
			(size_t)n * sizeof(d_prop_t));
		if(ds->props == NULL) {
			serr(c, jn, "out of arena");
			return -1;
		}
		int i = 0;
		const hc_jnode *req = hc_jobj_get(jn, "required");
		for(const hc_jnode * e = props->child; e != NULL;
			e = e->next, i++) {
			d_prop_t *p = &ds->props[i];
			memset(p, 0, sizeof(*p));
			snprintf(p->name, sizeof(p->name), "%s", e->key);
			if(!d_is_ident(p->name)) {
				serr(c, jn, "property names are lowercase identifiers");
				return -1;
			}
			if(req != NULL) {
				for(const hc_jnode * r = req->child; r != NULL;
					r = r->next) {
					if(r->type == HC_J_STR
						&& strcmp(r->str, p->name) == 0) {
						p->required = true;
					}
				}
			}
			const hc_jnode *hc = hc_jobj_get(e, "hcColumn");
			if(hc != NULL) {
				if(hc->type != HC_J_STR
					|| !d_is_ident(hc->str)) {
					serr(c, jn, "hcColumn must be a column name");
					return -1;
				}
				snprintf(p->hc_column, sizeof(p->hc_column), "%s",
					hc->str);
			}
			p->schema = hc_arena_alloc(c->arena, sizeof(d_schema_t));
			if(p->schema == NULL) {
				serr(c, jn, "out of arena");
				return -1;
			}
			memset(p->schema, 0, sizeof(d_schema_t));
			if(*n_work >= D_WORK_MAX) {
				serr(c, jn, "schema worklist overflow");
				return -1;
			}
			work[*n_work].jn = e;
			work[*n_work].ds = p->schema;
			(*n_work)++;
		}
		return 0;
	}
	if(ds->type == D_S_ARRAY) {
		const hc_jnode *items = hc_jobj_get(jn, "items");
		ds->items = hc_arena_alloc(c->arena, sizeof(d_schema_t));
		if(ds->items == NULL) {
			serr(c, jn, "out of arena");
			return -1;
		}
		memset(ds->items, 0, sizeof(d_schema_t));
		if(items == NULL) {
			ds->items->type = D_S_RAW; /* an array of anything */
			return 0;
		}
		if(*n_work >= D_WORK_MAX) {
			serr(c, jn, "schema worklist overflow");
			return -1;
		}
		work[*n_work].jn = items;
		work[*n_work].ds = ds->items;
		(*n_work)++;
		return 0;
	}
	if(ds->type == -1) {
		serr(c, jn, "a schema node needs a type or a ref");
		return -1;
	}
	if(ds->nullable && ds->type != D_S_STRING && ds->type != D_S_INT) {
		serr(c, jn, "only string and integer fields may be nullable");
		return -1;
	}
	return 0;
}

/* Convert a JSON Schema subtree into a d_schema_t tree, iteratively. */
static d_schema_t *build_schema(d_schemactx_t * c, const hc_jnode * jn)
{
	static d_work_t work[D_WORK_MAX]; /* file-scoped, reset per call */
	int n_work = 0;

	d_schema_t *root = hc_arena_alloc(c->arena, sizeof(d_schema_t));
	if(root == NULL) {
		serr(c, jn, "out of arena");
		return NULL;
	}
	memset(root, 0, sizeof(d_schema_t));

	work[0].jn = jn;
	work[0].ds = root;
	n_work = 1;
	while(n_work > 0) {
		d_work_t w = work[--n_work];
		if(fill_node(c, work, &n_work, w.jn, w.ds) < 0) {
			return NULL;
		}
	}
	return root;
}

/* ─────────────────────────── defs.json ─────────────────────────── */

bool dev_load_defs(d_evctx_t * ctx, const char *path)
{
	char *text;
	size_t len;
	hc_arena parse_arena;
	hc_jnode *root;

	assert(ctx != NULL);
	assert(path != NULL);

	if(!hc_arena_init(&ctx->arena, 64u * 1024u, 8u * 1024u * 1024u)) {
		snprintf(ctx->err, sizeof(ctx->err), "out of memory");
		return false;
	}
	text = d_read_file(path, &len, ctx->err, sizeof(ctx->err));
	if(text == NULL) {
		return false;
	}
	if(!hc_arena_init(&parse_arena, 64u * 1024u, 4u * 1024u * 1024u)) {
		free(text);
		snprintf(ctx->err, sizeof(ctx->err), "out of memory");
		return false;
	}
	char jerr[D_MAX_ERR];
	root = hc_json_parse(&parse_arena, text, len, jerr, sizeof(jerr));
	if(root == NULL) {
		snprintf(ctx->err, sizeof(ctx->err), "%.200s: %.40s", path, jerr);
		hc_arena_free(&parse_arena);
		free(text);
		return false;
	}

	d_schemactx_t c;
	memset(&c, 0, sizeof(c));
	c.arena = &ctx->arena;
	c.defs = ctx->defs;
	c.n_defs = &ctx->n_defs - &ctx->n_defs; /* set below */
	c.n_defs = 0;
	snprintf(c.file, sizeof(c.file), "%.200s", path);
	c.err[0] = '\0';

	const hc_jnode *defs = hc_jobj_get(root, "$defs");
	if(defs == NULL || defs->type != HC_J_OBJ) {
		snprintf(ctx->err, sizeof(ctx->err), "%.200s: no $defs object", path);
		hc_arena_free(&parse_arena);
		free(text);
		return false;
	}
	/* Extra top-level keys are refused, so a typo cannot pass silently. */
	for(const hc_jnode * e = root->child; e != NULL; e = e->next) {
		if(e->key_len != 5 || memcmp(e->key, "$defs", 5u) != 0) {
			snprintf(ctx->err, sizeof(ctx->err),
				"%s: unexpected key \"%.*s\" at the top level",
				path, (int)e->key_len, e->key);
			hc_arena_free(&parse_arena);
			free(text);
			return false;
		}
	}
	bool ok = true;
	for(const hc_jnode * e = defs->child; ok && e != NULL; e = e->next) {
		if(ctx->n_defs >= D_MAX_DEFS) {
			snprintf(ctx->err, sizeof(ctx->err), "%.200s: too many $defs",
				path);
			ok = false;
			break;
		}
		c.file[0] = '\0';
		snprintf(c.file, sizeof(c.file), "%.200s (%.*s)", path,
			(int)e->key_len, e->key);
		d_schema_t *ds = build_schema(&c, e);
		if(ds == NULL) {
			snprintf(ctx->err, sizeof(ctx->err), "%s", c.err);
			ok = false;
			break;
		}
		d_def_t *def = &ctx->defs[ctx->n_defs++];
		snprintf(def->name, sizeof(def->name), "%.*s",
			(int)e->key_len, e->key);
		def->schema = ds;
	}
	hc_arena_free(&parse_arena);
	free(text);
	return ok;
}

/* ─────────────────────────── event files ─────────────────────────── */

static bool valid_type_name(const char *s)
{
	char part[D_NAMESZ];
	size_t i = 0;

	assert(s != NULL);

	for(;;) {
		size_t n = 0;
		while(s[i] != '\0' && s[i] != '.' && n + 1u < sizeof(part)) {
			part[n++] = s[i++];
		}
		part[n] = '\0';
		if(n == 0 || n >= sizeof(part) || !d_is_ident(part)) {
			return false;
		}
		if(s[i] == '\0') {
			return true;
		}
		if(s[i] != '.') {
			return false;
		}
		i++;
	}
}

static bool load_one_event(d_evctx_t * ctx, const char *path)
{
	char *text;
	size_t len;
	hc_arena parse_arena;
	hc_jnode *root;
	char jerr[D_MAX_ERR];
	bool ok = false;

	text = d_read_file(path, &len, ctx->err, sizeof(ctx->err));
	if(text == NULL) {
		return false;
	}
	if(!hc_arena_init(&parse_arena, 64u * 1024u, 4u * 1024u * 1024u)) {
		free(text);
		snprintf(ctx->err, sizeof(ctx->err), "out of memory");
		return false;
	}
	root = hc_json_parse(&parse_arena, text, len, jerr, sizeof(jerr));
	if(root == NULL) {
		snprintf(ctx->err, sizeof(ctx->err), "%.200s: %.40s", path, jerr);
		goto done;
	}
	if(root->type != HC_J_OBJ) {
		snprintf(ctx->err, sizeof(ctx->err), "%.200s: not an object", path);
		goto done;
	}
	if(ctx->n_events >= D_MAX_EVENTS) {
		snprintf(ctx->err, sizeof(ctx->err), "%.200s: too many event files",
			path);
		goto done;
	}

	d_schemactx_t c;
	memset(&c, 0, sizeof(c));
	c.arena = &ctx->arena;
	c.defs = ctx->defs;
	c.n_defs = ctx->n_defs;
	snprintf(c.file, sizeof(c.file), "%.200s", path);

	const hc_jnode *ht = hc_jobj_get(root, "hcType");
	const hc_jnode *hv = hc_jobj_get(root, "hcVersion");
	const hc_jnode *ty = hc_jobj_get(root, "type");
	if(ht == NULL || ht->type != HC_J_STR || !valid_type_name(ht->str)) {
		snprintf(ctx->err, sizeof(ctx->err),
			"%.200s: hcType must be a dotted lowercase name", path);
		goto done;
	}
	if(hv == NULL || hv->type != HC_J_NUM || hv->num < 1) {
		snprintf(ctx->err, sizeof(ctx->err), "%.200s: hcVersion must be 1 or more",
			path);
		goto done;
	}
	if(ty == NULL || ty->type != HC_J_STR || strcmp(ty->str, "object") != 0) {
		snprintf(ctx->err, sizeof(ctx->err),
			"%.200s: every event payload is an object", path);
		goto done;
	}
	for(const hc_jnode * e = root->child; e != NULL; e = e->next) {
		bool known = e->key_len == 6 && memcmp(e->key, "hcType", 6u) == 0;
		known = known || (e->key_len == 9
			&& memcmp(e->key, "hcVersion", 9u) == 0);
		known = known
			|| (e->key_len == 4 && memcmp(e->key, "type", 4u) == 0);
		known = known || (e->key_len == 10
			&& memcmp(e->key, "properties", 10u) == 0);
		known = known || (e->key_len == 8
			&& memcmp(e->key, "required", 8u) == 0);
		known = known || (e->key_len == 9
			&& memcmp(e->key, "hcColumns", 9u) == 0);
		known = known || (e->key_len == 8
			&& memcmp(e->key, "hcFields", 8u) == 0);
		if(!known) {
			snprintf(ctx->err, sizeof(ctx->err),
				"%.200s: unexpected key \"%.*s\"", path,
				(int)e->key_len, e->key);
			goto done;
		}
	}

	d_event_t *ev = &ctx->events[ctx->n_events];
	memset(ev, 0, sizeof(*ev));
	snprintf(ev->type, sizeof(ev->type), "%s", ht->str);
	ev->version = (int)hv->num;
	snprintf(ev->file, sizeof(ev->file), "%.200s", path);
	const hc_jnode *cols = hc_jobj_get(root, "hcColumns");
	if(cols != NULL) {
		if(cols->type != HC_J_STR || !d_is_ident(cols->str)) {
			snprintf(ctx->err, sizeof(ctx->err),
				"%.200s: hcColumns must be a table name", path);
			goto done;
		}
		snprintf(ev->table, sizeof(ev->table), "%s", cols->str);
	}

	/* hcFields: the event carries columns of the table it is bound to,
	 * nothing else, so the generator projects it like an upsert (a
	 * delivery.record, a location.move). An event with a value of its own —
	 * an order.cancel, a proposal.decide — does not carry it and is
	 * projected by hand. */
	const hc_jnode *fld = hc_jobj_get(root, "hcFields");
	if(fld != NULL) {
		if(fld->type != HC_J_TRUE || ev->table[0] == '\0') {
			snprintf(ctx->err, sizeof(ctx->err),
				"%.200s: hcFields is true, and only beside hcColumns", path);
			goto done;
		}
		ev->fields = true;
	}

	c.err[0] = '\0';
	ev->root = build_schema(&c, root);
	if(ev->root == NULL) {
		snprintf(ctx->err, sizeof(ctx->err), "%s", c.err);
		goto done;
	}
	if(ev->root->type != D_S_OBJECT) {
		snprintf(ctx->err, sizeof(ctx->err),
			"%.200s: the payload schema is not an object", path);
		goto done;
	}
	ctx->n_events++;
	ok = true;
done:
	hc_arena_free(&parse_arena);
	free(text);
	return ok;
}

bool dev_load_events(d_evctx_t * ctx, const char *dir)
{
	DIR *d;
	struct dirent *ent;
	char path[1024];

	assert(ctx != NULL);
	assert(dir != NULL);

	d = opendir(dir);
	if(d == NULL) {
		snprintf(ctx->err, sizeof(ctx->err), "cannot open %s", dir);
		return false;
	}
	while((ent = readdir(d)) != NULL) {
		size_t n = strlen(ent->d_name);
		if(n < 6u || strcmp(ent->d_name + n - 5u, ".json") != 0) {
			continue;
		}
		if(strcmp(ent->d_name, "defs.json") == 0) {
			continue;
		}
		if(snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name)
			>= (int)sizeof(path)) {
			closedir(d);
			snprintf(ctx->err, sizeof(ctx->err), "path too long in %s",
				dir);
			return false;
		}
		if(!load_one_event(ctx, path)) {
			closedir(d);
			return false;
		}
	}
	closedir(d);
	if(ctx->n_events == 0) {
		snprintf(ctx->err, sizeof(ctx->err), "no event schemas in %s", dir);
		return false;
	}
	/* Deterministic output: events are emitted in type order. */
	for(int i = 1; i < ctx->n_events; i++) {
		d_event_t key = ctx->events[i];
		int j = i - 1;
		while(j >= 0 && strcmp(ctx->events[j].type, key.type) > 0) {
			ctx->events[j + 1] = ctx->events[j];
			j--;
		}
		ctx->events[j + 1] = key;
	}
	return true;
}

/* ─────────────────────────── cross-checks ─────────────────────────── */

static const d_tab_t *schema_table(const d_ctx_t * schema, const char *name)
{
	for(int i = 0; i < schema->n_tables; i++) {
		if(strcmp(schema->tables[i].name, name) == 0) {
			return &schema->tables[i];
		}
	}
	return NULL;
}

static bool schema_has_col(const d_tab_t * t, const char *name)
{
	for(int i = 0; i < t->n_cols; i++) {
		if(strcmp(t->cols[i].name, name) == 0) {
			return true;
		}
	}
	return false;
}

/* Check one property against the bound table. */
static bool check_prop(const d_tab_t * t, const d_prop_t * p,
	const char *evtype, char *err, size_t errsz)
{
	assert(t != NULL);
	assert(p != NULL);
	assert(errsz > 0);

	if(p->schema->type == D_S_ARRAY
		&& p->schema->items->type == D_S_OBJECT) {
		return true; /* a list of children, not a column */
	}
	const char *col = (p->hc_column[0] != '\0') ? p->hc_column : p->name;
	if(!schema_has_col(t, col)) {
		snprintf(err, errsz,
			"event %s: property %s binds to no column of %s", evtype,
			p->name, t->name);
		return false;
	}
	return true;
}

bool dev_check(d_evctx_t * ctx, const d_ctx_t * schema)
{
	assert(ctx != NULL);
	assert(schema != NULL);

	for(int i = 0; i < ctx->n_events; i++) {
		d_event_t *ev = &ctx->events[i];
		if(i > 0 && strcmp(ctx->events[i - 1].type, ev->type) == 0) {
			snprintf(ctx->err, sizeof(ctx->err),
				"duplicate event type %s", ev->type);
			return false;
		}
		for(int j = 0; j < ev->root->n_props; j++) {
			d_prop_t *p = &ev->root->props[j];
			d_schema_t *ps = p->schema;
			if(p->required && ps->nullable) {
				snprintf(ctx->err, sizeof(ctx->err),
					"event %s: %s is both required and nullable",
					ev->type, p->name);
				return false;
			}
			/* One nested level only: an object's members and an
			 * object-list's members must be scalars or lists of
			 * scalars (the engine's fill is two levels deep). */
			if(ps->type == D_S_ARRAY) {
				d_schema_t *it = ps->items;
				if(it->type == D_S_ARRAY) {
					snprintf(ctx->err, sizeof(ctx->err),
						"event %s: %s is a list of lists",
						ev->type, p->name);
					return false;
				}
				if(it->type == D_S_OBJECT) {
					for(int k = 0; k < it->n_props; k++) {
						if(it->props[k].schema->type
							== D_S_OBJECT) {
							snprintf(ctx->err,
								sizeof(ctx->err),
								"event %s: %s nests two levels",
								ev->type, p->name);
							return false;
						}
					}
				}
				continue;
			}
			if(ps->type == D_S_OBJECT) {
				for(int k = 0; k < ps->n_props; k++) {
					if(ps->props[k].schema->type
						== D_S_OBJECT) {
						snprintf(ctx->err, sizeof(ctx->err),
							"event %s: %s nests two levels",
							ev->type, p->name);
						return false;
					}
					if(ps->props[k].schema->type == D_S_ARRAY
						&& ps->props[k].schema->items->type
						== D_S_OBJECT) {
						snprintf(ctx->err, sizeof(ctx->err),
							"event %s: %s nests two levels",
							ev->type, p->name);
						return false;
					}
				}
			}
		}
		if(ev->table[0] == '\0') {
			continue;
		}
		const d_tab_t *t = schema_table(schema, ev->table);
		if(t == NULL) {
			snprintf(ctx->err, sizeof(ctx->err),
				"event %s: hcColumns names unknown table %s",
				ev->type, ev->table);
			return false;
		}
		for(int j = 0; j < ev->root->n_props; j++) {
			if(!check_prop(t, &ev->root->props[j], ev->type,
				ctx->err, sizeof(ctx->err))) {
				return false;
			}
		}
	}
	ctx->err[0] = '\0';
	return true;
}
