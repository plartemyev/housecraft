/* hc_catalogs.h — generated from core/catalogs by defgen (09 §3).
 * Do not edit; run the generator. */
#ifndef HC_CATALOGS_H
#define HC_CATALOGS_H

#include <stddef.h>

typedef struct {
	const char *key;
	const char *lang;
	const char *plural; /* empty for a plain string */
	const char *text;
} hc_catalog_entry;

extern const hc_catalog_entry hc_catalog_entries[];
extern const size_t hc_catalog_entries_n;
extern const char *const hc_catalog_langs[];
extern const size_t hc_catalog_langs_n;
extern const char *const hc_catalog_keys[];
extern const size_t hc_catalog_keys_n;

#endif /* HC_CATALOGS_H */
