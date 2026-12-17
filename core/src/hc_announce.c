/* hc_announce.c — see hc_announce.h. */

#include "hc_announce.h"

#include <assert.h>
#include <string.h>

#include "hc_id.h"

#define PLAIN_HEAD 37u /* through the address count */

static void put_u16(uint8_t * p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put_u64(uint8_t * p, uint64_t v)
{
	for(size_t i = 0; i < 8u; i++) {
		p[i] = (uint8_t)(v >> (8u * i));
	}
}

static uint16_t get_u16(const uint8_t * p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint64_t get_u64(const uint8_t * p)
{
	uint64_t v = 0;
	for(size_t i = 0; i < 8u; i++) {
		v |= (uint64_t)p[i] << (8u * i);
	}
	return v;
}

static size_t addr_len(uint8_t family)
{
	return (family == 4u) ? 4u : HC_ANNOUNCE_ADDR_BYTES;
}

static bool valid(const hc_announce * a)
{
	if(a->kind < HC_ANNOUNCE_KIND_ANNOUNCE || a->kind > HC_ANNOUNCE_KIND_ANSWER) {
		return false;
	}
	if(a->n_addr > HC_ANNOUNCE_MAX_ADDR) {
		return false;
	}
	for(size_t i = 0; i < a->n_addr; i++) {
		if(a->addr[i].family != 4u && a->addr[i].family != 6u) {
			return false;
		}
	}
	return true;
}

static size_t encode_plain(const hc_announce * a, uint8_t * p)
{
	p[0] = (uint8_t)HC_ANNOUNCE_VERSION;
	p[1] = a->kind;
	put_u16(p + 2, a->tcp_port);
	memcpy(p + 4, a->label, sizeof(a->label));
	memcpy(p + 12, a->dev, sizeof(a->dev));
	put_u64(p + 28, a->unix_ms);
	p[36] = (uint8_t)a->n_addr;
	size_t o = PLAIN_HEAD;
	for(size_t i = 0; i < a->n_addr; i++) {
		p[o] = a->addr[i].family;
		o++;
		size_t n = addr_len(a->addr[i].family);
		memcpy(p + o, a->addr[i].bytes, n);
		o += n;
	}
	return o;
}

static bool decode_plain(const uint8_t * p, size_t n, hc_announce * a)
{
	if(n < PLAIN_HEAD || p[0] != (uint8_t)HC_ANNOUNCE_VERSION) {
		return false;
	}
	a->kind = p[1];
	a->tcp_port = get_u16(p + 2);
	memcpy(a->label, p + 4, sizeof(a->label));
	memcpy(a->dev, p + 12, sizeof(a->dev));
	a->unix_ms = get_u64(p + 28);
	a->n_addr = p[36];
	if(a->n_addr > HC_ANNOUNCE_MAX_ADDR) {
		return false;
	}
	size_t o = PLAIN_HEAD;
	for(size_t i = 0; i < a->n_addr; i++) {
		if(o + 1u > n) {
			return false;
		}
		uint8_t family = p[o];
		o++;
		size_t len = addr_len(family);
		if(o + len > n) {
			return false;
		}
		memset(&a->addr[i], 0, sizeof(a->addr[i]));
		a->addr[i].family = family;
		memcpy(a->addr[i].bytes, p + o, len);
		o += len;
	}
	return o == n && valid(a);
}

bool hc_announce_seal(const hc_seal_key * k, const hc_announce * a,
	uint8_t * out, size_t out_cap, size_t * out_len)
{
	assert(k != NULL);
	assert(a != NULL);
	assert(out != NULL);
	assert(out_len != NULL);

	if(!valid(a)) {
		return false;
	}
	uint8_t plain[HC_ANNOUNCE_MAX_PLAIN];
	size_t n = encode_plain(a, plain);
	return hc_seal_seal(k, plain, n, out, out_cap, out_len);
}

bool hc_announce_open(const hc_seal_key * k, const uint8_t * in,
	size_t in_len, uint64_t now_ms, hc_announce * a)
{
	assert(k != NULL);
	assert(in != NULL);
	assert(a != NULL);

	uint8_t plain[HC_ANNOUNCE_MAX_PLAIN];
	size_t n = 0;
	if(!hc_seal_open(k, in, in_len, plain, sizeof(plain), &n)) {
		return false;
	}
	if(!decode_plain(plain, n, a)) {
		return false;
	}
	if(now_ms != 0) {
		uint64_t diff = (a->unix_ms > now_ms) ? a->unix_ms - now_ms
			: now_ms - a->unix_ms;
		if(diff > HC_ANNOUNCE_SKEW_MS) {
			return false; /* replayed, or a clock far off */
		}
	}
	return true;
}

void hc_announce_dev_text(const hc_announce * a, char out[HC_ANNOUNCE_DEV_TEXT])
{
	assert(a != NULL);
	assert(out != NULL);

	hc_id_fmt(a->dev, out);
}
