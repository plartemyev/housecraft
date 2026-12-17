/* hc_id.h — identifiers.
 *
 * A device, a record, a group: one form everywhere, UUID version 7 (02 §1).
 * The 48 most significant bits are Unix milliseconds, so ids sort by time
 * of creation; the rest is random.
 */
#ifndef HC_ID_H
#define HC_ID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HC_ID_BYTES 16u
#define HC_ID_TEXT 37u /* 36 characters and the terminator */

/* A UUID version 7 stamped with unix_ms and finished with random bytes.
 * Needs the random source of hc_seal_init(). */
bool hc_id_uuid7(uint64_t unix_ms, char out[HC_ID_TEXT]);

/* The 16 bytes of a UUID version 7 in text form; false on any other form. */
bool hc_id_parse(const char *text, uint8_t out[HC_ID_BYTES]);

void hc_id_fmt(const uint8_t id[HC_ID_BYTES], char out[HC_ID_TEXT]);

#endif /* HC_ID_H */
