/* hc_label.h — SVG storage labels (02 §5.2, D25): the location code in
 * large type, the full path of its place, an optional name line in the
 * installation's one label language, and a QR code carrying the location's
 * id for the phone to scan. The core builds the SVG from the store; the
 * phone writes, shares or prints it. */
#ifndef HC_LABEL_H
#define HC_LABEL_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_buf.h"
#include "hc_store.h"

/* The installation's label language: setting label_language, else the
 * first of the languages setting, else "en". */
bool hc_label_language(hc_store *s, char out[16]);

/* Render the label of a live location into out. lang selects the label's
 * one language for names and path (NULL = hc_label_language); include_name
 * adds the target's name line. False and err says why when the location is
 * not live or the SVG did not fit. */
bool hc_label_location_svg(hc_store *s, const char *location_id,
	const char *lang, bool include_name, hc_buf *out, char *err,
	size_t errsz);

#endif /* HC_LABEL_H */
