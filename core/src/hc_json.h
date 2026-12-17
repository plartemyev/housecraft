/* hc_json.h — a strict JSON parser that builds a DOM in an arena.
 *
 * Used by the generator (JSON Schema input) and by the generated event
 * codecs (payload input). Strictness is deliberate: duplicate keys, trailing
 * data, invalid escapes, lone surrogates and invalid UTF-8 are errors, so a
 * payload that decodes at all has exactly one reading. Numbers are 64-bit
 * integers only — the payload schemas define no floats, and a float where an
 * integer is expected must fail regardless.
 *
 * The parser walks with an explicit stack (Power of Ten rule 1, as read in
 * 06 §16); depth is capped and everything it allocates comes from the
 * caller's arena, so input size and arena budget bound it.
 */
#ifndef HC_JSON_H
#define HC_JSON_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_arena.h"

#define HC_JSON_MAX_DEPTH 32

typedef enum {
	HC_J_NULL,
	HC_J_FALSE,
	HC_J_TRUE,
	HC_J_NUM,
	HC_J_STR,
	HC_J_ARR,
	HC_J_OBJ
} hc_jtype;

typedef struct hc_jnode {
	hc_jtype type;
	long long num;      /* HC_J_NUM */
	const char *str;    /* HC_J_STR: unescaped, NUL-terminated */
	size_t str_len;
	const char *key;    /* children of HC_J_OBJ: their key */
	size_t key_len;
	size_t raw_off;     /* this node's span in the source text */
	size_t raw_len;
	struct hc_jnode *child; /* HC_J_ARR / HC_J_OBJ */
	struct hc_jnode *next;
} hc_jnode;

/* Parse text[0..len). On failure returns NULL and fills err (always
 * NUL-terminated) with a message that names the line and column. */
hc_jnode *hc_json_parse(hc_arena * a, const char *text, size_t len, char *err,
	size_t errsz);

/* The value stored under `key` of an object, or NULL. */
const hc_jnode *hc_jobj_get(const hc_jnode * obj, const char *key);

/* The number of children of an array (0 for anything else). */
size_t hc_jarr_len(const hc_jnode * arr);

#endif /* HC_JSON_H */
