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

#endif /* HC_VC_H */
