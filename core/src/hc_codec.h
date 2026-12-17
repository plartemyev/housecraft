/* hc_codec.h — the generic event codec engine the generated tables drive.
 *
 * The generated core/gen/hc_events.c holds, per event type, a table of
 * property descriptors (hc_prop_t) and the struct layout they address by
 * offsetof; this file holds the one encoder and the one decoder that walk
 * such tables. One engine, many types (D49, D56): the round-trip rules are
 * written and tested once, not once per event type.
 *
 * Member shapes by kind: strings and raw JSON are `const char *`; lists are
 * a pointer to hc_ev_list_t (NULL = the key was absent); integers and
 * booleans are values, with an optional `bool has_<name>` sibling that
 * marks presence (and, for a nullable field, an explicit JSON null).
 *
 * The decoder is strict, as the merge rules require: an unknown key, a
 * wrong type, a bad format or enum, an out-of-range integer and a missing
 * required key are all errors, and the event is rejected whole — never
 * half-filled. Nesting is bounded at one level (an object, or a list of
 * objects, whose members are scalars and lists); the generator refuses
 * deeper schemas, so the fill helpers call each other but never recurse.
 *
 * Reading of the Power of Ten rules (06 §16): the dispatch and the
 * offsetof tables are data, generated and fixed — the function pointers
 * they contain are enumerable and analyzable, which is the rule's point.
 */
#ifndef HC_CODEC_H
#define HC_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_arena.h"
#include "hc_buf.h"

typedef enum {
	HC_F_STRING,
	HC_F_INT,
	HC_F_BOOL,
	HC_F_STR_LIST,
	HC_F_INT_LIST,
	HC_F_RAW,      /* any JSON value, kept verbatim as text */
	HC_F_RAW_LIST, /* a list whose elements are kept verbatim */
	HC_F_OBJ,      /* one nested object */
	HC_F_OBJ_LIST  /* a list of nested objects */
} hc_fkind_t;

typedef enum {
	HC_FMT_NONE = 0,
	HC_FMT_UUID7,
	HC_FMT_DATE,
	HC_FMT_HLC,
	HC_FMT_LANG
} hc_fmt_t;

/* Every generated list member points at one of these; `data` is cast per
 * kind: const char ** for strings and raw items, long long * for ints,
 * the element struct for object lists. */
typedef struct {
	void *data;
	size_t n;
} hc_ev_list_t;

typedef struct hc_prop hc_prop_t;
struct hc_prop {
	const char *key;
	hc_fkind_t kind;
	uint16_t off;     /* offsetof of the value member */
	uint16_t has_off; /* offsetof of the has_ member, or 0 */
	uint16_t null_off; /* offsetof of the null_ member, or 0 */
	bool required;
	bool nullable;
	hc_fmt_t fmt;     /* strings and string-list elements */
	const char *const *enum_vals; /* strings and string-list elements */
	size_t n_enum;
	bool has_min, has_max; /* ints and int-list elements */
	long long min, max;
	long long min_length;  /* strings and string-list elements */
	const struct hc_codec *nested; /* HC_F_OBJ / HC_F_OBJ_LIST */
};

typedef struct hc_codec {
	const char *type; /* the event type, NULL for a nested-only codec */
	int version;
	size_t size; /* sizeof of the described struct */
	const hc_prop_t *props;
	size_t n_props;
} hc_codec_t;

/* Encode one event struct as a JSON object; fails when a required member
 * is missing. Deterministic: keys in table order, canonical integers. */
bool hc_ev_encode(const hc_codec_t * c, hc_buf * out, const void *ev);

/* Decode and validate one JSON payload into an arena-allocated struct.
 * The whole payload must be one JSON object. */
bool hc_ev_decode(const hc_codec_t * c, hc_arena * a, const char *json,
	size_t len, void **out);

#endif /* HC_CODEC_H */
