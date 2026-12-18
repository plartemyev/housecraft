/* hc_json.c — see hc_json.h. */

#include "hc_json.h"

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef enum { FR_VAL, FR_AFTER, FR_KEY } jframe_stage;

typedef struct {
	hc_jnode *container;
	hc_jnode *tail;    /* last child attached, for O(1) append */
	hc_jnode *pending; /* value or key waiting to be attached */
	jframe_stage stage;
} jframe;

/* ────────────────────────────── diagnostics ────────────────────────── */

static size_t line_of(const char *text, size_t len, size_t off)
{
	size_t i, line = 1;

	for(i = 0; i < off && i < len; i++) {
		if(text[i] == '\n') {
			line++;
		}
	}
	return line;
}

static size_t col_of(const char *text, size_t len, size_t off)
{
	size_t i, col = 1;

	for(i = 0; i < off && i < len; i++) {
		col = (text[i] == '\n') ? 1 : col + 1;
	}
	return col;
}

static void fail(char *err, size_t errsz, const char *text, size_t len,
	size_t off, const char *msg)
{
	if(errsz == 0) {
		return;
	}
	snprintf(err, errsz, "line %zu, col %zu: %s",
		line_of(text, len, off), col_of(text, len, off), msg);
}

/* ─────────────────────────────── scanner ───────────────────────────── */

static size_t skip_ws(const char *t, size_t len, size_t pos)
{
	while(pos < len) {
		char c = t[pos];
		if(c != ' ' && c != '\t' && c != '\n' && c != '\r') {
			break;
		}
		pos++;
	}
	return pos;
}

static bool utf8_ok(const char *t, size_t len)
{
	size_t i = 0;

	while(i < len) {
		const unsigned char c = (unsigned char)t[i];
		if(c < 0x80) {
			i++;
			continue;
		}
		if(c >= 0xc2 && c <= 0xdf) {
			if(i + 1u >= len || ((unsigned char)t[i + 1u] & 0xc0) != 0x80) {
				return false;
			}
			i += 2u;
			continue;
		}
		if(c >= 0xe0 && c <= 0xef) {
			if(i + 2u >= len) {
				return false;
			}
			const unsigned char c1 = (unsigned char)t[i + 1u];
			const unsigned char c2 = (unsigned char)t[i + 2u];
			if((c2 & 0xc0) != 0x80) {
				return false;
			}
			if(c == 0xe0) {
				if(c1 < 0xa0 || c1 > 0xbf) {
					return false;
				}
			}
			else if(c == 0xed) {
				if(c1 < 0x80 || c1 > 0x9f) {
					return false;
				}
			}
			else if((c1 & 0xc0) != 0x80) {
				return false;
			}
			i += 3u;
			continue;
		}
		if(c >= 0xf0 && c <= 0xf4) {
			if(i + 3u >= len) {
				return false;
			}
			const unsigned char c1 = (unsigned char)t[i + 1u];
			const unsigned char c2 = (unsigned char)t[i + 2u];
			const unsigned char c3 = (unsigned char)t[i + 3u];
			if((c2 & 0xc0) != 0x80 || (c3 & 0xc0) != 0x80) {
				return false;
			}
			if(c == 0xf0) {
				if(c1 < 0x90 || c1 > 0xbf) {
					return false;
				}
			}
			else if(c == 0xf4) {
				if(c1 < 0x80 || c1 > 0x8f) {
					return false;
				}
			}
			else if((c1 & 0xc0) != 0x80) {
				return false;
			}
			i += 4u;
			continue;
		}
		return false;
	}
	return true;
}

static int hexv(char c)
{
	if(c >= '0' && c <= '9') {
		return c - '0';
	}
	if(c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if(c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

static size_t utf8_put(char *out, unsigned long cp)
{
	if(cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if(cp < 0x800) {
		out[0] = (char)(0xc0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3f));
		return 2;
	}
	if(cp < 0x10000) {
		out[0] = (char)(0xe0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
		out[2] = (char)(0x80 | (cp & 0x3f));
		return 3;
	}
	out[0] = (char)(0xf0 | (cp >> 18));
	out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
	out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
	out[3] = (char)(0x80 | (cp & 0x3f));
	return 4;
}

/* Parse the escape at t[*pos] (which points at the backslash), appending to
 * out; returns the number of bytes appended, or SIZE_MAX on error. */
#define ESC_FAIL ((size_t)-1)

static size_t read_escape(const char *t, size_t len, size_t *pos, char *out)
{
	size_t i = *pos + 1u; /* past the backslash */
	char c;

	if(i >= len) {
		return ESC_FAIL;
	}
	c = t[i];
	switch(c) {
	case '"': *pos = i + 1u; out[0] = '"'; return 1;
	case '\\': *pos = i + 1u; out[0] = '\\'; return 1;
	case '/': *pos = i + 1u; out[0] = '/'; return 1;
	case 'b': *pos = i + 1u; out[0] = '\b'; return 1;
	case 'f': *pos = i + 1u; out[0] = '\f'; return 1;
	case 'n': *pos = i + 1u; out[0] = '\n'; return 1;
	case 'r': *pos = i + 1u; out[0] = '\r'; return 1;
	case 't': *pos = i + 1u; out[0] = '\t'; return 1;
	case 'u': break;
	default: return ESC_FAIL;
	}

	/* \uXXXX, possibly a surrogate half. */
	unsigned long cp = 0;
	if(i + 5u >= len) {
		return ESC_FAIL;
	}
	for(int k = 1; k <= 4; k++) {
		int v = hexv(t[i + (size_t)k]);
		if(v < 0) {
			return ESC_FAIL;
		}
		cp = cp * 16u + (unsigned long)v;
	}
	i += 5u;
	if(cp == 0u) {
		return ESC_FAIL; /* a C string here cannot carry a NUL */
	}
	if(cp >= 0xd800 && cp <= 0xdbff) {
		unsigned long lo;
		if(i + 6u >= len || t[i] != '\\' || t[i + 1u] != 'u') {
			return ESC_FAIL; /* lone high surrogate */
		}
		lo = 0;
		for(int k = 2; k <= 5; k++) {
			int v = hexv(t[i + (size_t)k]);
			if(v < 0) {
				return ESC_FAIL;
			}
			lo = lo * 16u + (unsigned long)v;
		}
		if(lo < 0xdc00 || lo > 0xdfff) {
			return ESC_FAIL;
		}
		cp = 0x10000u + ((cp - 0xd800u) << 10) + (lo - 0xdc00u);
		i += 6u;
	} else if(cp >= 0xdc00 && cp <= 0xdfff) {
		return ESC_FAIL; /* lone low surrogate */
	}
	*pos = i;
	return utf8_put(out, cp);
}

/* Parse a string starting at the quote; returns the unescaped string in the
 * arena and sets raw_len, or NULL on error. */
static const char *parse_string(hc_arena * a, const char *t, size_t len,
	size_t *pos, size_t *raw_len, char *err, size_t errsz)
{
	size_t start = *pos;
	size_t i = *pos + 1u;
	char *out;

	assert(t[start] == '"');

	/* Measure the worst-case size first: the unescaped text is never
	 * longer than the raw text between the quotes. */
	size_t end = i;
	while(end < len && t[end] != '"') {
		if(t[end] == '\\') {
			end++;
		}
		if(end >= len) {
			fail(err, errsz, t, len, start, "unterminated string");
			return NULL;
		}
		end++;
	}
	if(end >= len) {
		fail(err, errsz, t, len, start, "unterminated string");
		return NULL;
	}

	out = hc_arena_alloc(a, end - start); /* raw span, no escapes grow it */
	if(out == NULL) {
		fail(err, errsz, t, len, start, "out of arena");
		return NULL;
	}
	size_t n = 0;
	i = start + 1u;
	while(i < end) {
		char c = t[i];
		if(c == '"') {
			break; /* cannot happen: end found the quote */
		}
		if((unsigned char)c < 0x20u) {
			fail(err, errsz, t, len, i, "unescaped control character");
			return NULL;
		}
		if(c != '\\') {
			out[n++] = c;
			i++;
			continue;
		}
		char dec[4];
		size_t got = read_escape(t, len, &i, dec);
		if(got == ESC_FAIL) {
			fail(err, errsz, t, len, i, "bad escape");
			return NULL;
		}
		for(size_t k = 0; k < got; k++) {
			out[n++] = dec[k];
		}
	}
	out[n] = '\0';
	*pos = end + 1u;
	*raw_len = *pos - start;
	return out;
}

static hc_jnode *new_node(hc_arena * a)
{
	return hc_arena_alloc(a, sizeof(hc_jnode));
}

static void attach(jframe * f, hc_jnode * node)
{
	if(f->tail == NULL) {
		f->container->child = node;
	} else {
		f->tail->next = node;
	}
	f->tail = node;
	if(f->container->type == HC_J_OBJ && f->pending != NULL) {
		node->key = f->pending->str;
		node->key_len = f->pending->str_len;
	}
}

/* Parse one value at *pos; returns the node or NULL (with err set). For a
 * container, the node is returned with no children yet. */
static hc_jnode *parse_value(hc_arena * a, const char *t, size_t len,
	size_t *pos, char *err, size_t errsz)
{
	size_t start = skip_ws(t, len, *pos);

	if(start >= len) {
		fail(err, errsz, t, len, start, "unexpected end of input");
		return NULL;
	}
	char c = t[start];
	hc_jnode *node = new_node(a);
	if(node == NULL) {
		fail(err, errsz, t, len, start, "out of arena");
		return NULL;
	}
	node->raw_off = start;

	if(c == '{' || c == '[') {
		node->type = (c == '{') ? HC_J_OBJ : HC_J_ARR;
		*pos = start + 1u;
		return node;
	}
	if(c == '"') {
		size_t raw_len = 0;
		node->str = parse_string(a, t, len, &start, &raw_len, err, errsz);
		if(node->str == NULL) {
			return NULL;
		}
		node->type = HC_J_STR;
		node->str_len = strlen(node->str);
		*pos = start;
		node->raw_len = raw_len;
		return node;
	}
	if(c == 't' || c == 'f' || c == 'n') {
		if(len - start >= 4u && memcmp(t + start, "true", 4u) == 0) {
			node->type = HC_J_TRUE;
			*pos = start + 4u;
		} else if(len - start >= 5u
			&& memcmp(t + start, "false", 5u) == 0) {
			node->type = HC_J_FALSE;
			*pos = start + 5u;
		} else if(len - start >= 4u
			&& memcmp(t + start, "null", 4u) == 0) {
			node->type = HC_J_NULL;
			*pos = start + 4u;
		} else {
			fail(err, errsz, t, len, start, "bad literal");
			return NULL;
		}
		node->raw_len = *pos - start;
		return node;
	}
	if(c == '-' || (c >= '0' && c <= '9')) {
		size_t i = start;
		bool neg = false;
		unsigned long long acc = 0;
		if(t[i] == '-') {
			neg = true;
			i++;
			if(i >= len || t[i] < '0' || t[i] > '9') {
				fail(err, errsz, t, len, start, "bad number");
				return NULL;
			}
		}
		if(t[i] == '0' && i + 1u < len && t[i + 1u] >= '0'
			&& t[i + 1u] <= '9') {
			fail(err, errsz, t, len, start, "leading zero");
			return NULL;
		}
		while(i < len && t[i] >= '0' && t[i] <= '9') {
			unsigned long long d = (unsigned long long)(t[i] - '0');
			if(acc > (0x7fffffffffffffffULL - d) / 10u) {
				fail(err, errsz, t, len, start,
					"number out of range");
				return NULL;
			}
			acc = acc * 10u + d;
			i++;
		}
		if(i < len && (t[i] == '.' || t[i] == 'e' || t[i] == 'E')) {
			fail(err, errsz, t, len, start,
				"only integers are supported");
			return NULL;
		}
		node->type = HC_J_NUM;
		node->num = neg ? -(long long)acc : (long long)acc;
		*pos = i;
		node->raw_len = i - start;
		return node;
	}
	fail(err, errsz, t, len, start, "unexpected character");
	return NULL;
}

/* ──────────────────────────── main entry ───────────────────────────── */

hc_jnode *hc_json_parse(hc_arena * a, const char *text, size_t len, char *err,
	size_t errsz)
{
	jframe stack[HC_JSON_MAX_DEPTH];
	int depth = 0;
	size_t pos = 0;
	hc_jnode *root = NULL;

	assert(a != NULL);
	assert(errsz > 0);

	err[0] = '\0';
	if(!utf8_ok(text, len)) {
		fail(err, errsz, text, len, 0, "invalid UTF-8");
		return NULL;
	}

	for(;;) {
		if(depth == 0) {
			/* Top level: exactly one value. */
			hc_jnode *v = parse_value(a, text, len, &pos, err, errsz);
			if(v == NULL) {
				return NULL;
			}
			root = v;
			if(v->type == HC_J_ARR || v->type == HC_J_OBJ) {
				stack[0].container = v;
				stack[0].tail = NULL;
				stack[0].pending = NULL;
				stack[0].stage = (v->type == HC_J_OBJ)
					? FR_KEY : FR_VAL;
				depth = 1;
				continue;
			}
			pos = skip_ws(text, len, pos);
			if(pos != len) {
				fail(err, errsz, text, len, pos,
					"trailing data after the value");
				return NULL;
			}
			return root;
		}

		jframe *f = &stack[depth - 1];
		char close = (f->container->type == HC_J_OBJ) ? '}' : ']';
		size_t at = skip_ws(text, len, pos);

		if(f->stage == FR_AFTER && at < len && text[at] == ',') {
			pos = at + 1u;
			f->stage = (f->container->type == HC_J_OBJ)
				? FR_KEY : FR_VAL;
			continue;
		}
		if(f->stage == FR_KEY) {
			/* A key: a string, then the colon. An empty object is
			 * the exception: its closing brace ends it here. */
			if(at >= len || text[at] != '"') {
				if(at < len && text[at] == close) {
					goto close_frame;
				}
				fail(err, errsz, text, len, at,
					"expected an object key");
				return NULL;
			}
			size_t save = at;
			size_t raw_len = 0;
			const char *key = parse_string(a, text, len, &save,
				&raw_len, err, errsz);
			if(key == NULL) {
				return NULL;
			}
			const size_t key_len = strlen(key);
			for(const hc_jnode *old = f->container->child; old != NULL; old = old->next) {
				if(old->key_len == key_len && memcmp(old->key, key, key_len) == 0) {
					fail(err, errsz, text, len, at, "duplicate object key");
					return NULL;
				}
			}
			hc_jnode *k = new_node(a);
			if(k == NULL) {
				fail(err, errsz, text, len, save,
					"out of arena");
				return NULL;
			}
			k->type = HC_J_STR;
			k->str = key;
			k->str_len = key_len;
			f->pending = k;
			save = skip_ws(text, len, save);
			if(save >= len || text[save] != ':') {
				fail(err, errsz, text, len, save,
					"expected ':'");
				return NULL;
			}
			pos = save + 1u;
			f->stage = FR_VAL;
			continue;
		}
close_frame:
		if(at < len && text[at] == close) {
			f->container->raw_len = at + 1u - f->container->raw_off;
			pos = at + 1u;
			depth--;
			if(depth == 0) {
				pos = skip_ws(text, len, pos);
				if(pos != len) {
					fail(err, errsz, text, len, pos,
						"trailing data after the value");
					return NULL;
				}
				return root;
			}
			continue;
		}
		if(f->stage != FR_VAL) {
			fail(err, errsz, text, len, at,
				"expected ',' or the closing brace");
			return NULL;
		}
		if(at >= len) {
			fail(err, errsz, text, len, at,
				"unexpected end of input");
			return NULL;
		}

		hc_jnode *v = parse_value(a, text, len, &pos, err, errsz);
		if(v == NULL) {
			return NULL;
		}
		(void)attach(f, v);
		if(v->type == HC_J_ARR || v->type == HC_J_OBJ) {
			if(depth >= HC_JSON_MAX_DEPTH) {
				fail(err, errsz, text, len, v->raw_off,
					" nesting too deep");
				return NULL;
			}
			f->stage = FR_AFTER; /* the parent has its value now */
			stack[depth].container = v;
			stack[depth].tail = NULL;
			stack[depth].pending = NULL;
			stack[depth].stage = (v->type == HC_J_OBJ)
				? FR_KEY : FR_VAL;
			depth++;
			continue;
		}
		f->stage = FR_AFTER;
	}
}

const hc_jnode *hc_jobj_get(const hc_jnode * obj, const char *key)
{
	const hc_jnode *child;

	assert(obj != NULL);
	assert(key != NULL);

	if(obj->type != HC_J_OBJ) {
		return NULL;
	}
	for(child = obj->child; child != NULL; child = child->next) {
		size_t n = strlen(key);
		if(child->key_len == n && memcmp(child->key, key, n) == 0) {
			return child;
		}
	}
	return NULL;
}

size_t hc_jarr_len(const hc_jnode * arr)
{
	const hc_jnode *child;
	size_t n = 0;

	assert(arr != NULL);

	if(arr->type != HC_J_ARR) {
		return 0;
	}
	for(child = arr->child; child != NULL; child = child->next) {
		n++;
	}
	return n;
}
