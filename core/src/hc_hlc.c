/* hc_hlc.c — see hc_hlc.h. */

#include "hc_hlc.h"

#include <assert.h>
#include <string.h>

#include "hc_valid.h"

static void render(uint64_t ms, uint32_t count, char out[HC_HLC_TEXT])
{
	uint64_t value = (ms << 16) | (uint64_t)count;
	static const char digits[] = "0123456789abcdef";
	for(size_t i = 0; i < 16u; i++) {
		out[15u - i] = digits[value & 0xfu];
		value >>= 4;
	}
	out[16] = '\0';
}

static unsigned nibble(char c)
{
	if(c >= '0' && c <= '9') {
		return (unsigned)(c - '0');
	}
	return (unsigned)(c - 'a') + 10u;
}

void hc_hlc_now(hc_hlc * h, uint64_t unix_ms, char out[HC_HLC_TEXT])
{
	assert(h != NULL);
	assert(out != NULL);

	uint64_t ms = unix_ms;
	uint32_t count = 0;
	if(h->last_ms != 0 && ms <= h->last_ms) {
		ms = h->last_ms;
		count = h->count + 1u;
		if(count > 0xffffu) {
			if(ms < 0xffffffffffffull) {
				ms++;
				count = 0;
			}
			else {
				count = 0xffffu; /* never wrap the 48-bit clock to zero */
			}
		}
	}
	h->last_ms = ms;
	h->count = count;
	render(ms, count, out);
}

uint64_t hc_hlc_unix_ms(const char *stamp)
{
	uint64_t value = 0;

	if(stamp == NULL || !hc_valid_hlc(stamp)) {
		return 0;
	}
	for(size_t i = 0; i < 16u; i++) {
		value = (value << 4) | nibble(stamp[i]);
	}
	return value >> 16;
}

bool hc_clock_ahead(uint64_t stamp_ms, uint64_t now_ms)
{
	return stamp_ms > now_ms && stamp_ms - now_ms > HC_CLOCK_SKEW_MS;
}

void hc_hlc_see(hc_hlc * h, const char * stamp)
{
	assert(h != NULL);
	assert(stamp != NULL);

	if(!hc_valid_hlc(stamp)) {
		return;
	}
	uint64_t value = 0;
	for(size_t i = 0; i < 16u; i++) {
		value = (value << 4) | nibble(stamp[i]);
	}
	uint64_t ms = value >> 16;
	uint32_t count = (uint32_t)(value & 0xffffu);
	if(ms > h->last_ms || (ms == h->last_ms && count > h->count)) {
		h->last_ms = ms;
		h->count = count;
	}
}
