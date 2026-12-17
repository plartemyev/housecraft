/* hc_id.c — see hc_id.h. */

#include "hc_id.h"

#include <assert.h>
#include <sodium.h>
#include <string.h>

#include "hc_valid.h"

static unsigned nibble(char c)
{
	if(c >= '0' && c <= '9') {
		return (unsigned)(c - '0');
	}
	return (unsigned)(c - 'a') + 10u;
}

static char hex(unsigned n)
{
	static const char digits[] = "0123456789abcdef";

	return digits[n & 0xfu];
}

bool hc_id_uuid7(uint64_t unix_ms, char out[HC_ID_TEXT])
{
	assert(out != NULL);

	uint8_t id[HC_ID_BYTES];
	for(size_t i = 0; i < HC_ID_BYTES; i++) {
		id[i] = 0u;
	}
	for(size_t i = 0; i < 6u; i++) {
		id[5u - i] = (uint8_t)(unix_ms >> (8u * i));
	}
	randombytes_buf(id + 6u, 10u);
	id[6] = (uint8_t)((id[6] & 0x0fu) | 0x70u); /* version 7 */
	id[8] = (uint8_t)((id[8] & 0x3fu) | 0x80u); /* variant */
	hc_id_fmt(id, out);
	return true;
}

bool hc_id_parse(const char *text, uint8_t out[HC_ID_BYTES])
{
	assert(text != NULL);
	assert(out != NULL);

	if(!hc_valid_uuid7(text)) {
		return false;
	}
	size_t o = 0;
	for(size_t i = 0; i < 36u; i++) {
		if(text[i] == '-') {
			continue;
		}
		unsigned v = (nibble(text[i]) << 4) | nibble(text[i + 1u]);
		out[o] = (uint8_t)v;
		o++;
		i++;
	}
	return o == HC_ID_BYTES;
}

void hc_id_fmt(const uint8_t id[HC_ID_BYTES], char out[HC_ID_TEXT])
{
	assert(id != NULL);
	assert(out != NULL);

	size_t o = 0;
	for(size_t i = 0; i < HC_ID_BYTES; i++) {
		if(i == 4u || i == 6u || i == 8u || i == 10u) {
			out[o] = '-';
			o++;
		}
		out[o] = hex((unsigned)(id[i] >> 4));
		out[o + 1u] = hex((unsigned)id[i]);
		o += 2u;
	}
	out[o] = '\0';
}
