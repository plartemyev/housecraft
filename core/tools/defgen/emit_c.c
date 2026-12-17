/* emit_c.c — the generated C: structures, codec tables, wrappers (D49).
 *
 * The generated code is thin: per event type one struct, the property table
 * for the generic engine (core/src/hc_codec.c), the nested-item tables, and
 * two wrappers. Everything with logic lives in the engine, so the
 * round-trip and validation rules are written and tested once. The tables
 * use designated initializers, so an engine field added later defaults to
 * zero in every table until the generator learns it.
 */

#include "defgen.h"

#include "hc_codec.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
	hc_buf h; /* gen/hc_events.h */
	hc_buf c; /* gen/hc_events.c */
	char ev[D_NAMESZ]; /* the C spelling of the current event type */
	char err[D_MAX_ERR];
} d_emit_t;

/* ─────────────────────────── naming and kinds ─────────────────────────── */

static const char *kind_name(int k)
{
	switch(k) {
	case HC_F_STRING: return "HC_F_STRING";
	case HC_F_INT: return "HC_F_INT";
	case HC_F_BOOL: return "HC_F_BOOL";
	case HC_F_STR_LIST: return "HC_F_STR_LIST";
	case HC_F_INT_LIST: return "HC_F_INT_LIST";
	case HC_F_RAW: return "HC_F_RAW";
	case HC_F_RAW_LIST: return "HC_F_RAW_LIST";
	case HC_F_OBJ: return "HC_F_OBJ";
	case HC_F_OBJ_LIST: return "HC_F_OBJ_LIST";
	}
	return "?";
}

static bool prop_kind(const d_prop_t * p, int * kind)
{
	assert(p != NULL);
	assert(kind != NULL);

	const d_schema_t *s = p->schema;
	switch(s->type) {
	case D_S_STRING: *kind = HC_F_STRING; return true;
	case D_S_INT: *kind = HC_F_INT; return true;
	case D_S_BOOL: *kind = HC_F_BOOL; return true;
	case D_S_RAW: *kind = HC_F_RAW; return true;
	case D_S_ARRAY:
		switch(s->items->type) {
		case D_S_STRING: *kind = HC_F_STR_LIST; return true;
		case D_S_INT: *kind = HC_F_INT_LIST; return true;
		case D_S_RAW: *kind = HC_F_RAW_LIST; return true;
		case D_S_OBJECT: *kind = HC_F_OBJ_LIST; return true;
		default: return false; /* lists of booleans: unsupported */
		}
	case D_S_OBJECT: *kind = HC_F_OBJ; return true;
	}
	return false;
}

static bool needs_null(const d_prop_t * p)
{
	assert(p != NULL);

	return p->schema->nullable;
}

static bool needs_has(const d_prop_t * p)
{
	assert(p != NULL);

	if(p->schema->nullable) {
		return true;
	}
	int k;
	if(!prop_kind(p, &k)) {
		return false;
	}
	return !p->required && (k == HC_F_INT || k == HC_F_BOOL);
}

/* The constraints that govern a value of this property: its own for
 * scalars, the item schema's for lists. */
static const d_schema_t *constraint_of(const d_prop_t * p)
{
	assert(p != NULL);

	return (p->schema->type == D_S_ARRAY) ? p->schema->items : p->schema;
}

static const char *fmt_name(d_fmt_t f)
{
	switch(f) {
	case D_FMT_UUID7: return "HC_FMT_UUID7";
	case D_FMT_DATE: return "HC_FMT_DATE";
	case D_FMT_HLC: return "HC_FMT_HLC";
	case D_FMT_LANG: return "HC_FMT_LANG";
	case D_FMT_NONE: return "HC_FMT_NONE";
	}
	return "?";
}

/* ─────────────────────────── header emission ─────────────────────────── */

static bool emit_member(d_emit_t * e, const char *name, const char *type,
	bool has, bool nul)
{
	assert(e != NULL);
	assert(name != NULL);
	assert(type != NULL);

	char line[D_NAMESZ * 3];
	if(!hc_buf_puts(&e->h, "\t") || !hc_buf_puts(&e->h, type)
		|| !hc_buf_puts(&e->h, name) || !hc_buf_puts(&e->h, ";\n")) {
		return false;
	}
	if(has) {
		snprintf(line, sizeof(line), "\tbool has_%s;\n", name);
		if(!hc_buf_puts(&e->h, line)) {
			return false;
		}
	}
	if(nul) {
		snprintf(line, sizeof(line), "\tbool null_%s;\n", name);
		if(!hc_buf_puts(&e->h, line)) {
			return false;
		}
	}
	return true;
}

/* The C type of one member. */
static bool member_type(d_emit_t * e, const d_prop_t * m, char *out_type,
	size_t size)
{
	assert(e != NULL);
	assert(m != NULL);
	assert(out_type != NULL);

	int k;
	if(!prop_kind(m, &k)) {
		snprintf(e->err, sizeof(e->err),
			"event %s: property %s maps to no supported kind",
			e->ev, m->name);
		return false;
	}
	switch(k) {
	case HC_F_STRING:
	case HC_F_RAW:
		snprintf(out_type, size, "const char *");
		return true;
	case HC_F_INT:
		snprintf(out_type, size, "long long ");
		return true;
	case HC_F_BOOL:
		snprintf(out_type, size, "bool ");
		return true;
	case HC_F_STR_LIST:
	case HC_F_INT_LIST:
	case HC_F_RAW_LIST:
	case HC_F_OBJ_LIST:
		snprintf(out_type, size, "hc_ev_list_t *");
		return true;
	case HC_F_OBJ:
		snprintf(out_type, size, "hc_ev_%s_%s_t *", e->ev, m->name);
		return true;
	}
	snprintf(e->err, sizeof(e->err), "event %s: bad kind", e->ev);
	return false;
}

static bool emit_struct_body(d_emit_t * e, const char *prefix_ev,
	const d_schema_t * obj)
{
	assert(e != NULL);
	assert(prefix_ev != NULL);
	assert(obj != NULL);
	assert(obj->type == D_S_OBJECT);

	for(int i = 0; i < obj->n_props; i++) {
		const d_prop_t *m = &obj->props[i];
		char type[D_NAMESZ * 3];
		int k;
		if(!prop_kind(m, &k)) {
			snprintf(e->err, sizeof(e->err),
				"event %s: property %s maps to no supported kind",
				prefix_ev, m->name);
			return false;
		}
		if(k == HC_F_OBJ) {
			snprintf(type, sizeof(type), "hc_ev_%s_%s_t *", prefix_ev,
				m->name);
		} else if(!member_type(e, m, type, sizeof(type))) {
			return false;
		}
		if(!emit_member(e, m->name, type, needs_has(m), needs_null(m))) {
			return false;
		}
	}
	return true;
}

static bool emit_event_header(d_emit_t * e, const d_event_t * ev)
{
	assert(e != NULL);
	assert(ev != NULL);

	char line[D_NAMESZ * 4];
	if(!hc_buf_puts(&e->h, "/* ---- ") || !hc_buf_puts(&e->h, ev->type)
		|| !hc_buf_puts(&e->h, " ---- */\n")) {
		return false;
	}
	/* Nested types first: an object-list's item struct, then a single
	 * object's struct. */
	for(int i = 0; i < ev->root->n_props; i++) {
		const d_prop_t *p = &ev->root->props[i];
		int k;
		if(!prop_kind(p, &k)) {
			snprintf(e->err, sizeof(e->err),
				"event %s: property %s maps to no supported kind",
				ev->type, p->name);
			return false;
		}
		if(k != HC_F_OBJ && k != HC_F_OBJ_LIST) {
			continue;
		}
		const d_schema_t *nested = (k == HC_F_OBJ_LIST) ? p->schema->items
			: p->schema;
		if(!hc_buf_puts(&e->h, "typedef struct {\n")) {
			return false;
		}
		if(!emit_struct_body(e, e->ev, nested)) {
			return false;
		}
		snprintf(line, sizeof(line), "} hc_ev_%.64s_%.64s%.8s_t;\n\n", e->ev,
			p->name, k == HC_F_OBJ_LIST ? "_item" : "");
		if(!hc_buf_puts(&e->h, line)) {
			return false;
		}
	}
	if(!hc_buf_puts(&e->h, "typedef struct {\n")) {
		return false;
	}
	if(!emit_struct_body(e, e->ev, ev->root)) {
		return false;
	}
	snprintf(line, sizeof(line), "} hc_ev_%.64s_t;\n\n", e->ev);
	if(!hc_buf_puts(&e->h, line)) {
		return false;
	}
	snprintf(line, sizeof(line),
		"bool hc_ev_encode_%.64s(hc_buf *out, const hc_ev_%.64s_t *ev);\n",
		e->ev, e->ev);
	if(!hc_buf_puts(&e->h, line)) {
		return false;
	}
	snprintf(line, sizeof(line),
		"bool hc_ev_decode_%.64s(hc_arena *a, const char *json, size_t len,"
		" hc_ev_%.64s_t **out);\n\n", e->ev, e->ev);
	return hc_buf_puts(&e->h, line);
}

static bool emit_header(d_emit_t * e, const d_evctx_t * events)
{
	assert(e != NULL);
	assert(events != NULL);

	if(!hc_buf_puts(&e->h,
		"/* hc_events.h — generated from the payload schemas by\n"
		" * defgen (D49, 13 §5). Do not edit; run the generator.\n"
		" *\n"
		" * One struct per event payload, described by the property\n"
		" * tables in hc_events.c and filled by the generic engine in\n"
		" * core/src/hc_codec.c. Strings and raw JSON point into the\n"
		" * decode arena. An optional integer or boolean carries a\n"
		" * has_ flag; a nullable field also carries a null_ flag — an\n"
		" * explicit unset (02 §10.3). A list member points at\n"
		" * hc_ev_list_t; cast its data per kind.\n"
		" */\n"
		"#ifndef HC_EVENTS_H\n"
		"#define HC_EVENTS_H\n\n"
		"#include <stdbool.h>\n"
		"#include <stddef.h>\n\n"
		"#include \"hc_arena.h\"\n"
		"#include \"hc_buf.h\"\n"
		"#include \"hc_codec.h\"\n\n")) {
		return false;
	}
	for(int i = 0; i < events->n_events; i++) {
		d_c_name(events->events[i].type, e->ev, sizeof(e->ev));
		if(!emit_event_header(e, &events->events[i])) {
			return false;
		}
	}
	char tail[256];
	snprintf(tail, sizeof(tail),
		"/* The dispatch: one codec per event type, by (type, version). */\n"
		"const hc_codec_t *hc_ev_find(const char *type, int version);\n\n"
		"extern const hc_codec_t *const hc_ev_codecs[];\n"
		"#define HC_EV_CODEC_COUNT %d\n\n"
		"#endif /* HC_EVENTS_H */\n", events->n_events);
	return hc_buf_puts(&e->h, tail);
}

/* ─────────────────────────── implementation ─────────────────────────── */

static bool emit_enum_array(d_emit_t * e, const char *sym,
	const char (*vals)[D_NAMESZ], int n)
{
	assert(e != NULL);
	assert(sym != NULL);
	assert(vals != NULL || n == 0);

	char line[D_NAMESZ * 4];
	snprintf(line, sizeof(line), "static const char *const %.128s[] = {", sym);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	for(int i = 0; i < n; i++) {
		snprintf(line, sizeof(line), "%s\"%s\"", i > 0 ? ", " : "",
			vals[i]);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	return hc_buf_puts(&e->c, "};\n");
}

/* One designated-initializer entry of a property table. */
static bool emit_prop(d_emit_t * e, const char *struct_name,
	const d_prop_t * p, const char *enum_sym, const char *nested_sym)
{
	assert(e != NULL);
	assert(struct_name != NULL);
	assert(p != NULL);

	char line[D_TEXTSZ * 2];
	int k;
	if(!prop_kind(p, &k)) {
		snprintf(e->err, sizeof(e->err),
			"event %s: property %s maps to no supported kind", e->ev,
			p->name);
		return false;
	}
	snprintf(line, sizeof(line), "\t{ .key = \"%s\", .kind = %s,\n",
		p->name, kind_name(k));
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line), "\t\t.off = offsetof(%s, %s),\n",
		struct_name, p->name);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	if(needs_has(p)) {
		snprintf(line, sizeof(line),
			"\t\t.has_off = offsetof(%s, has_%s),\n", struct_name,
			p->name);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(needs_null(p)) {
		snprintf(line, sizeof(line),
			"\t\t.null_off = offsetof(%s, null_%s),\n", struct_name,
			p->name);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(p->required && !hc_buf_puts(&e->c, "\t\t.required = true,\n")) {
		return false;
	}
	if(needs_null(p)
		&& !hc_buf_puts(&e->c, "\t\t.nullable = true,\n")) {
		return false;
	}
	const d_schema_t *cons = constraint_of(p);
	if(cons->fmt != D_FMT_NONE) {
		snprintf(line, sizeof(line), "\t\t.fmt = %s,\n",
			fmt_name(cons->fmt));
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(cons->n_enum > 0) {
		snprintf(line, sizeof(line),
			"\t\t.enum_vals = %s, .n_enum = %d,\n", enum_sym,
			cons->n_enum);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(cons->has_min) {
		snprintf(line, sizeof(line), "\t\t.has_min = true, .min = %lld,\n",
			cons->min);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(cons->has_max) {
		snprintf(line, sizeof(line), "\t\t.has_max = true, .max = %lld,\n",
			cons->max);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(cons->min_length > 0) {
		snprintf(line, sizeof(line), "\t\t.min_length = %lld,\n",
			cons->min_length);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if((k == HC_F_OBJ || k == HC_F_OBJ_LIST)
		&& !hc_buf_puts(&e->c, nested_sym)) {
		return false;
	}
	return hc_buf_puts(&e->c, "\t},\n");
}

/* The table and the codec of one nested object (an object-list's item
 * struct or a single object's struct). */
static bool emit_nested_impl(d_emit_t * e, const d_prop_t * p,
	bool is_item)
{
	assert(e != NULL);
	assert(ev != NULL);
	assert(p != NULL);

	char line[D_TEXTSZ * 2];
	char codec[D_TEXTSZ];
	char struct_name[D_TEXTSZ];
	const d_schema_t *nested = is_item ? p->schema->items : p->schema;

	snprintf(codec, sizeof(codec), "hc_ev_%.64s_%.64s%.8s_codec", e->ev,
		p->name, is_item ? "_item" : "");
	snprintf(struct_name, sizeof(struct_name), "hc_ev_%.64s_%.64s%.8s_t",
		e->ev, p->name, is_item ? "_item" : "");

	/* The enum arrays come first: the table below references them. */
	for(int j = 0; j < nested->n_props; j++) {
		const d_prop_t *m = &nested->props[j];
		if(constraint_of(m)->n_enum == 0) {
			continue;
		}
		char enum_sym[D_NAMESZ * 8];
		snprintf(enum_sym, sizeof(enum_sym), "%s_%s_enum", codec, m->name);
		if(!emit_enum_array(e, enum_sym, constraint_of(m)->enum_val,
			constraint_of(m)->n_enum)) {
			return false;
		}
	}
	if(!hc_buf_puts(&e->c, "static const hc_prop_t ")
		|| !hc_buf_puts(&e->c, codec)
		|| !hc_buf_puts(&e->c, "_props[] = {\n")) {
		return false;
	}
	for(int j = 0; j < nested->n_props; j++) {
		const d_prop_t *m = &nested->props[j];
		char enum_sym[D_NAMESZ * 8];
		if(constraint_of(m)->n_enum > 0) {
			snprintf(enum_sym, sizeof(enum_sym), "%s_%s_enum", codec,
				m->name);
		} else {
			enum_sym[0] = '\0';
		}
		if(!emit_prop(e, struct_name, m, enum_sym, "")) {
			return false;
		}
	}
	snprintf(line, sizeof(line), "\t};\n"
		"static const hc_codec_t %.128s = {\n", codec);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line), "\t.size = sizeof(%.128s),\n",
		struct_name);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line), "\t.props = %.128s_props,\n", codec);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line),
		"\t.n_props = sizeof(%.128s_props) / sizeof(%.128s_props[0]),\n"
		"};\n\n", codec, codec);
	return hc_buf_puts(&e->c, line);
}

static bool emit_event_impl(d_emit_t * e, const d_event_t * ev)
{
	assert(e != NULL);
	assert(ev != NULL);

	char line[D_TEXTSZ * 2];
	char codec[D_TEXTSZ];
	char struct_name[D_TEXTSZ];

	if(!hc_buf_puts(&e->c, "/* ---- ") || !hc_buf_puts(&e->c, ev->type)
		|| !hc_buf_puts(&e->c, " ---- */\n")) {
		return false;
	}
	snprintf(codec, sizeof(codec), "hc_ev_%.64s_codec", e->ev);
	snprintf(struct_name, sizeof(struct_name), "hc_ev_%.64s_t", e->ev);

	/* Nested codecs first: the parent's table references them. */
	for(int i = 0; i < ev->root->n_props; i++) {
		const d_prop_t *p = &ev->root->props[i];
		int k;
		if(!prop_kind(p, &k)) {
			snprintf(e->err, sizeof(e->err),
				"event %s: property %s maps to no supported kind",
				ev->type, p->name);
			return false;
		}
		if(k == HC_F_OBJ || k == HC_F_OBJ_LIST) {
			if(!emit_nested_impl(e, p, k == HC_F_OBJ_LIST)) {
				return false;
			}
		}
	}
	/* The main table: its enum arrays first, then the opener, then the
	 * entries. */
	for(int i = 0; i < ev->root->n_props; i++) {
		const d_prop_t *p = &ev->root->props[i];
		if(constraint_of(p)->n_enum == 0) {
			continue;
		}
		char enum_sym[D_NAMESZ * 8];
		snprintf(enum_sym, sizeof(enum_sym), "%s_%s_enum", codec, p->name);
		if(!emit_enum_array(e, enum_sym, constraint_of(p)->enum_val,
			constraint_of(p)->n_enum)) {
			return false;
		}
	}
	if(!hc_buf_puts(&e->c, "static const hc_prop_t ")
		|| !hc_buf_puts(&e->c, codec)
		|| !hc_buf_puts(&e->c, "_props[] = {\n")) {
		return false;
	}
	for(int i = 0; i < ev->root->n_props; i++) {
		const d_prop_t *p = &ev->root->props[i];
		char enum_sym[D_NAMESZ * 8];
		char nested_sym[D_TEXTSZ];
		if(constraint_of(p)->n_enum > 0) {
			snprintf(enum_sym, sizeof(enum_sym), "%s_%s_enum", codec,
				p->name);
		} else {
			enum_sym[0] = '\0';
		}
		int k;
		if(!prop_kind(p, &k)) {
			snprintf(e->err, sizeof(e->err),
				"event %s: property %s maps to no supported kind",
				ev->type, p->name);
			return false;
		}
		if(k == HC_F_OBJ || k == HC_F_OBJ_LIST) {
			snprintf(nested_sym, sizeof(nested_sym),
				"\t\t.nested = &hc_ev_%.64s_%.64s%.8s_codec,\n",
				e->ev, p->name, k == HC_F_OBJ_LIST ? "_item" : "");
		} else {
			nested_sym[0] = '\0';
		}
		if(!emit_prop(e, struct_name, p, enum_sym, nested_sym)) {
			return false;
		}
	}
	snprintf(line, sizeof(line), "\t};\n"
		"static const hc_codec_t %.128s = {\n"
		"\t.type = \"%.64s\",\n"
		"\t.version = %d,\n", codec, ev->type, ev->version);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line), "\t.size = sizeof(%.128s),\n",
		struct_name);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line), "\t.props = %.128s_props,\n", codec);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line),
		"\t.n_props = sizeof(%.128s_props) / sizeof(%.128s_props[0]),\n"
		"};\n\n", codec, codec);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	/* The wrappers. */
	snprintf(line, sizeof(line),
		"bool hc_ev_encode_%.64s(hc_buf *out, const %.128s *ev)\n"
		"{\n"
		"\treturn hc_ev_encode(&%.128s, out, ev);\n"
		"}\n\n", e->ev, struct_name, codec);
	if(!hc_buf_puts(&e->c, line)) {
		return false;
	}
	snprintf(line, sizeof(line),
		"bool hc_ev_decode_%.64s(hc_arena *a, const char *json, size_t len,"
		" %.128s **out)\n"
		"{\n"
		"\tvoid *p = NULL;\n"
		"\tif(!hc_ev_decode(&%.128s, a, json, len, &p)) {\n"
		"\t\treturn false;\n"
		"\t}\n"
		"\t*out = p;\n"
		"\treturn true;\n"
		"}\n\n", e->ev, struct_name, codec);
	return hc_buf_puts(&e->c, line);
}

static bool emit_impl_tail(d_emit_t * e, const d_evctx_t * events)
{
	assert(e != NULL);
	assert(events != NULL);

	if(!hc_buf_puts(&e->c,
		"/* ───────────────────────── the dispatch ───────────────────────── */\n\n"
		"const hc_codec_t *const hc_ev_codecs[] = {\n")) {
		return false;
	}
	for(int i = 0; i < events->n_events; i++) {
		char line[D_NAMESZ * 3];
		char ev[D_NAMESZ];
		d_c_name(events->events[i].type, ev, sizeof(ev));
		snprintf(line, sizeof(line), "\t&hc_ev_%.64s_codec,\n", ev);
		if(!hc_buf_puts(&e->c, line)) {
			return false;
		}
	}
	if(!hc_buf_puts(&e->c, "};\n\n"
		"const hc_codec_t *hc_ev_find(const char *type, int version)\n"
		"{\n"
		"\tassert(type != NULL);\n"
		"\tfor(size_t i = 0; i < HC_EV_CODEC_COUNT; i++) {\n"
		"\t\tconst hc_codec_t *c = hc_ev_codecs[i];\n"
		"\t\tif(version == c->version && strcmp(c->type, type) == 0) {\n"
		"\t\t\treturn c;\n"
		"\t\t}\n"
		"\t}\n"
		"\treturn NULL;\n"
		"}\n")) {
		return false;
	}
	return true;
}

bool dc_emit(const d_evctx_t * events, const char *dir, char *err,
	size_t errsz)
{
	d_emit_t e;
	char path[512];
	bool ok = false;

	assert(events != NULL);
	assert(dir != NULL);
	assert(errsz > 0);

	memset(&e, 0, sizeof(e));
	if(!hc_buf_init(&e.h, 16u * 1024u)
		|| !hc_buf_init(&e.c, 32u * 1024u)) {
		snprintf(err, errsz, "out of memory");
		goto done;
	}
	if(!emit_header(&e, events)) {
		snprintf(err, errsz, "%s", e.err[0] != '\0' ? e.err : "out of memory");
		goto done;
	}
	if(!hc_buf_puts(&e.c,
		"/* hc_events.c — generated by defgen (D49). Do not edit. */\n\n"
		"#include \"hc_events.h\"\n\n"
		"#include <assert.h>\n"
		"#include <string.h>\n\n")) {
		snprintf(err, errsz, "out of memory");
		goto done;
	}
	for(int i = 0; i < events->n_events; i++) {
		d_c_name(events->events[i].type, e.ev, sizeof(e.ev));
		if(!emit_event_impl(&e, &events->events[i])) {
			snprintf(err, errsz, "%s",
				e.err[0] != '\0' ? e.err : "out of memory");
			goto done;
		}
	}
	if(!emit_impl_tail(&e, events)) {
		snprintf(err, errsz, "out of memory");
		goto done;
	}
	snprintf(path, sizeof(path), "%s/hc_events.h", dir);
	if(!d_write_file(path, e.h.data, e.h.len, err, errsz)) {
		goto done;
	}
	snprintf(path, sizeof(path), "%s/hc_events.c", dir);
	if(!d_write_file(path, e.c.data, e.c.len, err, errsz)) {
		goto done;
	}
	ok = true;
done:
	hc_buf_free(&e.h);
	hc_buf_free(&e.c);
	return ok;
}
