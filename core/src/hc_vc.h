/* hc_vc.h — the vector clock (06 §5.2).
 *
 * `vc[dev] = n` means this replica holds every event 1..n of that device:
 * the entry has meaning only as a contiguous prefix, and it is never
 * advanced past a gap. A table is bounded — a household has tens of
 * devices, not thousands (02 §8.3).
 */
#ifndef HC_VC_H
#define HC_VC_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_id.h"

#define HC_VC_MAX 64u

typedef struct {
	char dev[HC_ID_TEXT];
	uint64_t seq;
} hc_vc_pair;

typedef struct {
	size_t n;
	hc_vc_pair v[HC_VC_MAX];
} hc_vc;

void hc_vc_init(hc_vc * vc);

/* The entry of dev, or NULL. */
const hc_vc_pair *hc_vc_get(const hc_vc * vc, const char * dev);

/* Raise the entry of dev to seq; never lowered. False when the table is
 * full and dev has no entry yet. */
bool hc_vc_raise(hc_vc * vc, const char * dev, uint64_t seq);

/* What a replica holds beyond the contiguous prefix: the ranges of a
 * device's sequence it holds above a hole. A hole is usually brief — the
 * events of a message arrive before the missing earlier ones — but it is
 * permanent on a phone restored from an older bundle, whose lost events
 * never come. The prefix alone cannot say that 601..902 are held, so each
 * side would keep sending the other what it holds above the hole; the
 * ranges travel with the clock (06 §5.3) and put an end to it. */
#define HC_HOLD_RANGES 8u

typedef struct {
	uint64_t from, to; /* closed: every sequence from..to is held */
} hc_hold_range;

typedef struct {
	char dev[HC_ID_TEXT];
	size_t n;
	hc_hold_range r[HC_HOLD_RANGES];
} hc_hold_dev;

typedef struct {
	size_t n;
	hc_hold_dev d[HC_VC_MAX];
} hc_hold;

void hc_hold_init(hc_hold * h);

/* The ranges held of dev, or NULL when none is recorded. */
const hc_hold_dev *hc_hold_get(const hc_hold * h, const char * dev);

/* Record that from..to of dev is held. False when there is no room: the
 * range is not recorded then, and those events may be sent again — which
 * costs bytes, never correctness. */
bool hc_hold_add(hc_hold * h, const char * dev, uint64_t from, uint64_t to);

/* Whether seq of dev lies in a recorded range. */
bool hc_hold_covers(const hc_hold * h, const char * dev, uint64_t seq);

#endif /* HC_VC_H */
