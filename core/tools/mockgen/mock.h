/* mock.h — the mock data generator (14).
 *
 * One engine for the consumers of 14 §1: merge fixtures, the storage and
 * sync measurements, the bundle and restore tests, and the interface's
 * lists. It emits events — never rows, never a folded database (D57) — in
 * the wire envelope of 02 §10.1, built on the generated codecs' structs, so
 * a payload schema that changes without this generator fails the build; and
 * every event it writes is checked as any arriving event is before it goes
 * out.
 *
 * The scenarios are generated, not hand-written (D58): the rules of 10 §2–3
 * — one shopping run a week, about eight events a line — and a seeded
 * generator give a plausible household, and the same (generator version,
 * rules version, seed) gives byte-identical output.
 */
#ifndef HC_MOCK_H
#define HC_MOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HC_MOCK_VERSION 1u
#define HC_MOCK_RULES 1u

typedef enum {
	HC_MOCK_TINY = 0,  /* about 230 events: a household's set-up and a small run */
	HC_MOCK_WEEK,      /* about 7,300: one run of 1,000 lines, end to end */
	HC_MOCK_YEAR,      /* about 369,000: 52 runs (10 §3) */
	HC_MOCK_TEN_YEAR,  /* about 3.6 million: 520 runs */
	HC_MOCK_MERGE,     /* three devices over a month, with the overlaps of 14 §5 */
	HC_MOCK_SEARCH,    /* 18,000 kinds named in five languages (10 §7) */
	HC_MOCK_PROFILES   /* not a profile: the count */
} hc_mock_profile;

/* The profile of that name, or HC_MOCK_PROFILES when there is none. */
hc_mock_profile hc_mock_profile_of(const char *name);
/* The profile's name, as the tool takes it; NULL when it is no profile. */
const char *hc_mock_name(hc_mock_profile profile);

/* Write the profile's events to out, one envelope a line, in the order
 * they were made. Byte-identical for (HC_MOCK_VERSION, HC_MOCK_RULES,
 * seed). False when an event the rules made does not pass the codecs'
 * check or the stream refuses a line — err says which, when it is known —
 * and *events says how many were written. */
bool hc_mock_run(hc_mock_profile profile, uint64_t seed, FILE *out,
	size_t *events, char *err, size_t errsz);

#endif /* HC_MOCK_H */
