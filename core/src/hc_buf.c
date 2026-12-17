/* hc_buf.c — see hc_buf.h. */

#include "hc_buf.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

bool hc_buf_init(hc_buf * b, size_t start)
{
	assert(b != NULL);
	assert(start <= HC_BUF_MAX);

	b->data = NULL;
	b->len = 0;
	b->cap = 0;
	if(start == 0) {
		return true;
	}
	b->data = malloc(start);
	if(b->data == NULL) {
		return false;
	}
	b->cap = start;
	return true;
}

void hc_buf_free(hc_buf * b)
{
	assert(b != NULL);

	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

bool hc_buf_reserve(hc_buf * b, size_t extra)
{
	size_t want, cap;
	char *grown;

	assert(b != NULL);

	if(extra > HC_BUF_MAX || b->len > HC_BUF_MAX - extra) {
		return false;
	}
	want = b->len + extra;
	if(want <= b->cap) {
		return true;
	}
	cap = (b->cap == 0) ? 256u : b->cap;
	while(cap < want) {
		if(cap > HC_BUF_MAX / 2u) {
			cap = want;
			break;
		}
		cap *= 2u;
	}
	grown = realloc(b->data, cap);
	if(grown == NULL) {
		return false;
	}
	b->data = grown;
	b->cap = cap;
	return true;
}

bool hc_buf_putc(hc_buf * b, char c)
{
	assert(b != NULL);

	if(!hc_buf_reserve(b, 1u)) {
		return false;
	}
	b->data[b->len] = c;
	b->len++;
	return true;
}

bool hc_buf_putb(hc_buf * b, const char *s, size_t n)
{
	assert(b != NULL);
	assert(s != NULL || n == 0);

	if(n == 0) {
		return true;
	}
	if(!hc_buf_reserve(b, n)) {
		return false;
	}
	memcpy(b->data + b->len, s, n);
	b->len += n;
	return true;
}

bool hc_buf_puts(hc_buf * b, const char *s)
{
	assert(b != NULL);
	assert(s != NULL);

	return hc_buf_putb(b, s, strlen(s));
}

bool hc_buf_put_json_str(hc_buf * b, const char *s, size_t n)
{
	size_t i;

	assert(b != NULL);
	assert(s != NULL || n == 0);

	if(!hc_buf_putc(b, '"')) {
		return false;
	}
	for(i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		switch(c) {
		case '"':
			if(!hc_buf_puts(b, "\\\"")) {
				return false;
			}
			break;
		case '\\':
			if(!hc_buf_puts(b, "\\\\")) {
				return false;
			}
			break;
		case '\b':
			if(!hc_buf_puts(b, "\\b")) {
				return false;
			}
			break;
		case '\f':
			if(!hc_buf_puts(b, "\\f")) {
				return false;
			}
			break;
		case '\n':
			if(!hc_buf_puts(b, "\\n")) {
				return false;
			}
			break;
		case '\r':
			if(!hc_buf_puts(b, "\\r")) {
				return false;
			}
			break;
		case '\t':
			if(!hc_buf_puts(b, "\\t")) {
				return false;
			}
			break;
		default:
			/* Control characters must be escaped; the rest passes
			 * through as UTF-8. */
			if(c < 0x20) {
				char esc[6] = "\\u00";
				static const char hex[] = "0123456789abcdef";
				esc[4] = hex[(c >> 4) & 0xf];
				esc[5] = hex[c & 0xf];
				if(!hc_buf_putb(b, esc, 6u)) {
					return false;
				}
			} else if(!hc_buf_putc(b, (char)c)) {
				return false;
			}
			break;
		}
	}
	return hc_buf_putc(b, '"');
}
