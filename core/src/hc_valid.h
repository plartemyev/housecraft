/* hc_valid.h — the fixed string formats the payload schemas may name.
 *
 * The generator accepts exactly these four "format" values and the codecs
 * validate against them; anything else fails the build. Hand-written shape
 * checks, no regular expressions (Power of Ten rule 8).
 */
#ifndef HC_VALID_H
#define HC_VALID_H

#include <stdbool.h>

/* UUID version 7, lowercase: 8-4-4-4-12 hex digits, the version nibble is
 * 7 and the variant nibble is 8, 9, a or b (02 §1). */
bool hc_valid_uuid7(const char *s);

/* A calendar date, YYYY-MM-DD, with real month and day ranges. */
bool hc_valid_date(const char *s);

/* A hybrid logical clock stamp as the envelope renders it: 16 lowercase
 * hex digits (02 §10.1). */
bool hc_valid_hlc(const char *s);

/* A language tag: two lowercase letters, an optional subtag of 2–8
 * alphanumeric characters (09). */
bool hc_valid_lang(const char *s);

/* A location code (02 §5.1): 3–16 characters of uppercase Latin letters,
 * digits, hyphens or dots, at least one digit; never empty, never all
 * punctuation. */
bool hc_valid_location_code(const char *s);

#endif /* HC_VALID_H */
