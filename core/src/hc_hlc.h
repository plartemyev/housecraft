/* hc_hlc.h — the hybrid logical clock stamp (02 §10.1, 06 §5.2).
 *
 * A stamp is 48 bits of Unix milliseconds above 16 bits of counter, shown
 * as 16 lowercase hex digits. It is the later of the device's wall clock
 * and the newest stamp the device has seen, so stamps taken on two
 * devices with drifting clocks still order cause before effect; the
 * counter keeps stamps within one millisecond apart.
 */
#ifndef HC_HLC_H
#define HC_HLC_H

#include <stdbool.h>
#include <stdint.h>

#define HC_HLC_TEXT 17u /* 16 hex digits and the terminator */
#define HC_CLOCK_SKEW_MS (30ull * 60ull * 1000ull) /* 30 minutes */

typedef struct {
	uint64_t last_ms;
	uint32_t count;
} hc_hlc;

/* The Unix millisecond part of a stamp; 0 for a text that is not a stamp. */
uint64_t hc_hlc_unix_ms(const char *stamp);

/* True when stamp_ms is more than HC_CLOCK_SKEW_MS ahead of now_ms. */
bool hc_clock_ahead(uint64_t stamp_ms, uint64_t now_ms);

/* The next stamp, as text. */
void hc_hlc_now(hc_hlc * h, uint64_t unix_ms, char out[HC_HLC_TEXT]);

/* A stamp seen in a received event: local stamps stay after it. A text
 * that is not a stamp is ignored. */
void hc_hlc_see(hc_hlc * h, const char * stamp);

#endif /* HC_HLC_H */
