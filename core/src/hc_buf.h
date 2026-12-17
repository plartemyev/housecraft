/* hc_buf.h — a growable byte buffer with a hard capacity.
 *
 * The generated codecs write JSON into one of these; the generator writes
 * its outputs through it as well. Growth doubles from a fixed start and is
 * refused past HC_BUF_MAX, so a runaway writer fails instead of eating the
 * machine (Power of Ten rule 2, as read in 06 §16).
 */
#ifndef HC_BUF_H
#define HC_BUF_H

#include <stdbool.h>
#include <stddef.h>

#define HC_BUF_MAX (64u * 1024u * 1024u) /* refuse to grow past this */

typedef struct {
	char *data;
	size_t len;
	size_t cap;
} hc_buf;

/* Prepare an empty buffer that starts with `start` bytes of room. */
bool hc_buf_init(hc_buf * b, size_t start);

/* Release the buffer's storage; safe to call twice. */
void hc_buf_free(hc_buf * b);

/* Reserve room for `extra` more bytes. */
bool hc_buf_reserve(hc_buf * b, size_t extra);

/* Append one byte, one length-bounded string, or one NUL-terminated string. */
bool hc_buf_putc(hc_buf * b, char c);
bool hc_buf_putb(hc_buf * b, const char *s, size_t n);
bool hc_buf_puts(hc_buf * b, const char *s);

/* Append `s` as one JSON string literal: quotes, backslash and the control
 * characters are escaped; UTF-8 bytes pass through unchanged, so the output
 * is deterministic for a given input string. */
bool hc_buf_put_json_str(hc_buf * b, const char *s, size_t n);

#endif /* HC_BUF_H */
