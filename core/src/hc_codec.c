/* hc_codec.c — see hc_codec.h. */

#include "hc_codec.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hc_json.h"
#include "hc_valid.h"

/* ─────────────────────────── value helpers ─────────────────────────── */

static bool valid_fmt(hc_fmt_t fmt, const char *s)
{
	assert(s != NULL);

	switch(fmt) {
	case HC_FMT_NONE: return true;
	case HC_FMT_UUID7: return hc_valid_uuid7(s);
	case HC_FMT_DATE: return hc_valid_date(s);
	case HC_FMT_HLC: return hc_valid_hlc(s);
	case HC_FMT_LANG: return hc_valid_lang(s);
	}
	return false;
}

static bool valid_enum(const hc_prop_t * p, const char *s)
{
	assert(p != NULL);
	assert(s != NULL);

	if(p->n_enum == 0) {
		return true;
	}
	for(size_t i = 0; i < p->n_enum; i++) {
		if(strcmp(p->enum_vals[i], s) == 0) {
			return true;
		}
	}
	return false;
}

static bool valid_int(const hc_prop_t * p, long long v)
{
	assert(p != NULL);

	if(p->has_min && v < p->min) {
		return false;
	}
	return !(p->has_max && v > p->max);
}

static bool str_ok(const hc_prop_t * p, const char *s)
{
	assert(p != NULL);
	assert(s != NULL);

	size_t n = strlen(s);
	return n >= (size_t)p->min_length && valid_fmt(p->fmt, s)
		&& valid_enum(p, s);
}

/* ─────────────────────────── encoder ─────────────────────────── */

static bool put_key(hc_buf * out, const hc_prop_t * p, bool * first)
{
	assert(out != NULL);
	assert(p != NULL);
	assert(first != NULL);

	if(!*first && !hc_buf_putc(out, ',')) {
		return false;
	}
	*first = false;
	return hc_buf_put_json_str(out, p->key, strlen(p->key))
		&& hc_buf_putc(out, ':');
}

static bool put_list(hc_buf * out, const hc_ev_list_t * list,
	const hc_prop_t * p)
{
	assert(out != NULL);
	assert(list != NULL);
	assert(p != NULL);

	if(!hc_buf_putc(out, '[')) {
		return false;
	}
	for(size_t i = 0; i < list->n; i++) {
		if(i > 0 && !hc_buf_putc(out, ',')) {
			return false;
		}
		switch(p->kind) {
		case HC_F_STR_LIST: {
			const char *s = ((const char *const *)list->data)[i];
			if(s == NULL || !hc_buf_put_json_str(out, s, strlen(s))) {
				return false;
			}
			break;
		}
		case HC_F_RAW_LIST: {
			const char *s = ((const char *const *)list->data)[i];
			if(s == NULL || !hc_buf_puts(out, s)) {
				return false;
			}
			break;
		}
		case HC_F_INT_LIST: {
			char num[24];
			long long v = ((const long long *)list->data)[i];
			int w = snprintf(num, sizeof(num), "%lld", v);
			if(w <= 0 || (size_t)w >= sizeof(num)
				|| !hc_buf_putb(out, num, (size_t)w)) {
				return false;
			}
			break;
		}
		case HC_F_OBJ_LIST: {
			const char *base = (const char *)list->data;
			if(!hc_ev_encode(p->nested, out, base + i * p->nested->size)) {
				return false;
			}
			break;
		}
		default:
			return false; /* the generator never builds this */
		}
	}
	return hc_buf_putc(out, ']');
}

/* Encode one struct level. The object kinds are followed here when
 * allow_obj is set; a nested table must not contain them (the generator
 * refuses deeper schemas), so no call chain ever returns to itself. */
static bool enc_fields(const hc_codec_t * c, hc_buf * out, const char *base,
	bool allow_obj, bool * first)
{
	assert(c != NULL);
	assert(out != NULL);
	assert(base != NULL);
	assert(first != NULL);

	for(size_t i = 0; i < c->n_props; i++) {
		const hc_prop_t *p = &c->props[i];
		bool has = p->has_off != 0 ? *(const bool *)(base + p->has_off)
			: true;
		if(!has) {
			continue;
		}
		bool is_null = p->null_off != 0
			&& *(const bool *)(base + p->null_off);
		if(is_null) {
			if(!put_key(out, p, first) || !hc_buf_puts(out, "null")) {
				return false;
			}
			continue;
		}
		switch(p->kind) {
		case HC_F_STRING:
		case HC_F_RAW: {
			const char *s = *(const char *const *)(base + p->off);
			if(s == NULL) {
				continue; /* absent */
			}
			if(!put_key(out, p, first)) {
				return false;
			}
			if(p->kind == HC_F_RAW) {
				if(!hc_buf_puts(out, s)) {
					return false;
				}
			} else if(!hc_buf_put_json_str(out, s, strlen(s))) {
				return false;
			}
			break;
		}
		case HC_F_INT: {
			char num[24];
			long long v = *(const long long *)(base + p->off);
			int w = snprintf(num, sizeof(num), "%lld", v);
			if(w <= 0 || (size_t)w >= sizeof(num)) {
				return false;
			}
			if(!put_key(out, p, first)
				|| !hc_buf_putb(out, num, (size_t)w)) {
				return false;
			}
			break;
		}
		case HC_F_BOOL: {
			bool v = *(const bool *)(base + p->off);
			if(!put_key(out, p, first)
				|| !hc_buf_puts(out, v ? "true" : "false")) {
				return false;
			}
			break;
		}
		case HC_F_STR_LIST:
		case HC_F_INT_LIST:
		case HC_F_RAW_LIST:
		case HC_F_OBJ_LIST: {
			const hc_ev_list_t *list
				= *(const hc_ev_list_t *const *)(base + p->off);
			if(list == NULL) {
				continue; /* absent */
			}
			if(!put_key(out, p, first) || !put_list(out, list, p)) {
				return false;
			}
			break;
		}
		case HC_F_OBJ: {
			const void *nested = *(const void *const *)(base + p->off);
			if(nested == NULL) {
				continue; /* absent */
			}
			if(!allow_obj) {
				return false; /* nesting beyond one level */
			}
			if(!put_key(out, p, first)
				|| !hc_ev_encode(p->nested, out, nested)) {
				return false;
			}
			break;
		}
		}
	}
	return true;
}

/* Is a required member present? */
static bool member_present(const hc_prop_t * p, const char *base)
{
	assert(p != NULL);
	assert(base != NULL);

	bool has = p->has_off != 0 ? *(const bool *)(base + p->has_off) : true;
	if(!has) {
		return false;
	}
	switch(p->kind) {
	case HC_F_STRING:
	case HC_F_RAW:
		return *(const char *const *)(base + p->off) != NULL;
	case HC_F_INT:
	case HC_F_BOOL:
		return true;
	case HC_F_STR_LIST:
	case HC_F_INT_LIST:
	case HC_F_RAW_LIST:
	case HC_F_OBJ_LIST:
	case HC_F_OBJ:
		return *(const void *const *)(base + p->off) != NULL;
	}
	return false;
}

bool hc_ev_encode(const hc_codec_t * c, hc_buf * out, const void *ev)
{
	bool first = true;

	assert(c != NULL);
	assert(out != NULL);
	assert(ev != NULL);
	assert(c->props != NULL || c->n_props == 0);

	for(size_t i = 0; i < c->n_props; i++) {
		const hc_prop_t *p = &c->props[i];
		if(p->required
			&& !member_present(p, (const char *)ev)) {
			return false; /* a required member is missing */
		}
	}
	if(!hc_buf_putc(out, '{')) {
		return false;
	}
	if(!enc_fields(c, out, (const char *)ev, true, &first)) {
		return false;
	}
	return hc_buf_putc(out, '}');
}

/* ─────────────────────────── decoder ─────────────────────────── */

static bool fill_list(const hc_prop_t * p, const hc_jnode * arr,
	hc_arena * a, hc_ev_list_t * list, bool allow_obj, const char *text,
	char *err, size_t errsz);

static bool fill_fields(const hc_codec_t * c, const hc_jnode * obj,
	char *base, hc_arena * a, bool allow_obj, const char *text,
	char *err, size_t errsz)
{
	assert(c != NULL);
	assert(obj != NULL && obj->type == HC_J_OBJ);
	assert(base != NULL);
	assert(a != NULL);
	assert(errsz > 0);

	for(const hc_jnode * e = obj->child; e != NULL; e = e->next) {
		const hc_prop_t *p = NULL;
		for(size_t i = 0; i < c->n_props; i++) {
			if(strcmp(c->props[i].key, e->key) == 0) {
				p = &c->props[i];
				break;
			}
		}
		if(p == NULL) {
			snprintf(err, errsz, "unknown key \"%s\"", e->key);
			return false;
		}
		bool is_null = e->type == HC_J_NULL;
		if(is_null && !p->nullable) {
			snprintf(err, errsz, "\"%s\" is not nullable", p->key);
			return false;
		}
		if(p->has_off != 0) {
			*(bool *)(base + p->has_off) = true;
		}
		if(p->null_off != 0) {
			*(bool *)(base + p->null_off) = is_null;
		}
		if(is_null) {
			continue; /* the member stays zeroed: an explicit unset */
		}
		switch(p->kind) {
		case HC_F_STRING:
			if(e->type != HC_J_STR) {
				snprintf(err, errsz, "\"%s\" wants a string",
					p->key);
				return false;
			}
			if(!str_ok(p, e->str)) {
				snprintf(err, errsz, "\"%s\" is malformed",
					p->key);
				return false;
			}
			*(const char **)(base + p->off) = e->str;
			break;
		case HC_F_INT:
			if(e->type != HC_J_NUM) {
				snprintf(err, errsz, "\"%s\" wants an integer",
					p->key);
				return false;
			}
			if(!valid_int(p, e->num)) {
				snprintf(err, errsz, "\"%s\" is out of range",
					p->key);
				return false;
			}
			*(long long *)(base + p->off) = e->num;
			break;
		case HC_F_BOOL:
			if(e->type != HC_J_TRUE && e->type != HC_J_FALSE) {
				snprintf(err, errsz, "\"%s\" wants a boolean",
					p->key);
				return false;
			}
			*(bool *)(base + p->off) = e->type == HC_J_TRUE;
			break;
		case HC_F_RAW: {
			char *copy = hc_arena_strdup(a, text + e->raw_off,
				e->raw_len);
			if(copy == NULL) {
				snprintf(err, errsz, "out of arena");
				return false;
			}
			*(const char **)(base + p->off) = copy;
			break;
		}
		case HC_F_STR_LIST:
		case HC_F_INT_LIST:
		case HC_F_RAW_LIST:
		case HC_F_OBJ_LIST: {
			if(e->type != HC_J_ARR) {
				snprintf(err, errsz, "\"%s\" wants a list",
					p->key);
				return false;
			}
			hc_ev_list_t *list = hc_arena_alloc(a, sizeof(*list));
			if(list == NULL) {
				snprintf(err, errsz, "out of arena");
				return false;
			}
			if(!fill_list(p, e, a, list, allow_obj, text, err,
				errsz)) {
				return false;
			}
			*(hc_ev_list_t **)(base + p->off) = list;
			break;
		}
		case HC_F_OBJ: {
			if(e->type != HC_J_OBJ) {
				snprintf(err, errsz, "\"%s\" wants an object",
					p->key);
				return false;
			}
			if(!allow_obj) {
				return false; /* nesting beyond one level */
			}
			void *nested = hc_arena_alloc(a, p->nested->size);
			if(nested == NULL) {
				snprintf(err, errsz, "out of arena");
				return false;
			}
			if(!fill_fields(p->nested, e, nested, a, false, text,
				err, errsz)) {
				return false;
			}
			*(void **)(base + p->off) = nested;
			break;
		}
		}
	}
	return true;
}

static bool fill_list(const hc_prop_t * p, const hc_jnode * arr,
	hc_arena * a, hc_ev_list_t * list, bool allow_obj, const char *text,
	char *err, size_t errsz)
{
	assert(p != NULL);
	assert(arr != NULL && arr->type == HC_J_ARR);
	assert(a != NULL);
	assert(list != NULL);
	assert(errsz > 0);

	size_t n = hc_jarr_len(arr);
	list->n = n;
	list->data = NULL;
	if(n == 0) {
		list->data = hc_arena_alloc(a, 1u);
		if(list->data == NULL) {
			snprintf(err, errsz, "out of arena");
			return false;
		}
		return true;
	}
	size_t esz;
	switch(p->kind) {
	case HC_F_STR_LIST:
	case HC_F_RAW_LIST: esz = sizeof(const char *); break;
	case HC_F_INT_LIST: esz = sizeof(long long); break;
	case HC_F_OBJ_LIST: esz = p->nested->size; break;
	default:
		snprintf(err, errsz, "bad list kind");
		return false;
	}
	list->data = hc_arena_alloc(a, n * esz);
	if(list->data == NULL) {
		snprintf(err, errsz, "out of arena");
		return false;
	}
	size_t i = 0;
	for(const hc_jnode * e = arr->child; e != NULL; e = e->next, i++) {
		char *slot = (char *)list->data + i * esz;
		switch(p->kind) {
		case HC_F_STR_LIST:
			if(e->type != HC_J_STR) {
				snprintf(err, errsz,
					"list \"%s\" wants strings", p->key);
				return false;
			}
			if(!str_ok(p, e->str)) {
				snprintf(err, errsz,
					"list \"%s\" holds a malformed string",
					p->key);
				return false;
			}
			*(const char **)slot = e->str;
			break;
		case HC_F_RAW_LIST:
			/* The verbatim copy happens in the loop below. */
			*(const char **)slot = NULL;
			break;
		case HC_F_INT_LIST:
			if(e->type != HC_J_NUM) {
				snprintf(err, errsz,
					"list \"%s\" wants integers", p->key);
				return false;
			}
			if(!valid_int(p, e->num)) {
				snprintf(err, errsz,
					"list \"%s\" holds an out-of-range integer",
					p->key);
				return false;
			}
			*(long long *)slot = e->num;
			break;
		case HC_F_OBJ_LIST:
			if(e->type != HC_J_OBJ) {
				snprintf(err, errsz,
					"list \"%s\" wants objects", p->key);
				return false;
			}
			if(!fill_fields(p->nested, e, slot, a, false, text, err,
				errsz)) {
				return false;
			}
			break;
		default:
			snprintf(err, errsz, "bad list kind");
			return false;
		}
	}
	if(p->kind == HC_F_RAW_LIST) {
		const char **items = list->data;
		size_t j = 0;
		for(const hc_jnode * r = arr->child; r != NULL;
			r = r->next, j++) {
			items[j] = hc_arena_strdup(a, text + r->raw_off,
				r->raw_len);
			if(items[j] == NULL) {
				snprintf(err, errsz, "out of arena");
				return false;
			}
		}
	}
	(void)allow_obj;
	return true;
}

bool hc_ev_decode(const hc_codec_t * c, hc_arena * a, const char *json,
	size_t len, void **out)
{
	char err[256];
	hc_jnode *root;
	void *ev;

	assert(c != NULL);
	assert(a != NULL);
	assert(json != NULL);
	assert(out != NULL);

	err[0] = '\0';
	root = hc_json_parse(a, json, len, err, sizeof(err));
	if(root == NULL) {
		return false; /* malformed payload */
	}
	if(root->type != HC_J_OBJ) {
		return false; /* the payload must be one object */
	}
	ev = hc_arena_alloc(a, c->size);
	if(ev == NULL) {
		return false;
	}
	if(!fill_fields(c, root, ev, a, true, json, err, sizeof(err))) {
		return false;
	}
	/* Every required key must have been present; pointer members show
	 * absence by staying NULL. */
	for(size_t i = 0; i < c->n_props; i++) {
		const hc_prop_t *p = &c->props[i];
		if(!p->required || member_present(p, (char *)ev)) {
			continue;
		}
		return false;
	}
	*out = ev;
	return true;
}
