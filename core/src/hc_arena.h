/* hc_arena.h — a bump allocator over fixed-size chunks.
 *
 * Decoded event structures point into an arena: the caller scopes one per
 * event (or per message), the codec allocates its strings and sub-structures
 * from it, and the whole thing is dropped at once. Chunks are small and the
 * arena refuses to exceed its total budget, so a malformed or hostile
 * payload cannot push allocation past the bound (Power of Ten rule 2).
 */
#ifndef HC_ARENA_H
#define HC_ARENA_H

#include <stdbool.h>
#include <stddef.h>

typedef struct hc_arena_chunk {
	struct hc_arena_chunk *next;
	size_t used;
	size_t cap;
	char *bytes;
} hc_arena_chunk;

typedef struct {
	hc_arena_chunk *head;
	size_t chunk_cap; /* bytes per chunk */
	size_t spent;     /* allocated so far, for the budget */
	size_t budget;    /* hard total, 0 = unlimited */
} hc_arena;

/* Prepare an arena that hands out chunks of chunk_cap bytes and refuses to
 * spend more than budget bytes in total (budget 0 means no budget). */
bool hc_arena_init(hc_arena * a, size_t chunk_cap, size_t budget);

/* Release every chunk; safe to call twice. */
void hc_arena_free(hc_arena * a);

/* Zeroed allocation, aligned for any object; NULL when the arena cannot
 * serve it. */
void *hc_arena_alloc(hc_arena * a, size_t n);

/* A copy of the length-bounded string, NUL-terminated; NULL on failure. */
char *hc_arena_strdup(hc_arena * a, const char *s, size_t n);

#endif /* HC_ARENA_H */
