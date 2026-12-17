/* hc_arena.c — see hc_arena.h. */

#include "hc_arena.h"

#include <assert.h>
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

bool hc_arena_init(hc_arena * a, size_t chunk_cap, size_t budget)
{
	assert(a != NULL);
	assert(chunk_cap > 0);

	a->head = NULL;
	a->chunk_cap = chunk_cap;
	a->spent = 0;
	a->budget = budget;
	return true;
}

void hc_arena_free(hc_arena * a)
{
	hc_arena_chunk *chunk;

	assert(a != NULL);

	chunk = a->head;
	while(chunk != NULL) {
		hc_arena_chunk *next = chunk->next;
		free(chunk->bytes);
		free(chunk);
		chunk = next;
	}
	a->head = NULL;
	a->spent = 0;
}

void *hc_arena_alloc(hc_arena * a, size_t n)
{
	hc_arena_chunk *chunk;
	void *ptr;

	assert(a != NULL);

	if(n == 0) {
		n = 1u;
	}
	/* Every block starts aligned for any object: a node follows a string of
	 * any length, and a 32-bit ARM faults on a misaligned word (the baseline
	 * device; 12 §4) where an x86 host only slows down. */
	size_t align = alignof(max_align_t);
	size_t room = (n + align - 1u) & ~(align - 1u);
	if(room > a->chunk_cap) {
		return NULL; /* nothing this large was expected; refuse */
	}
	if(a->budget != 0 && a->spent + room > a->budget) {
		return NULL;
	}
	chunk = a->head;
	if(chunk == NULL || chunk->cap - chunk->used < room) {
		chunk = malloc(sizeof(*chunk));
		if(chunk == NULL) {
			return NULL;
		}
		chunk->bytes = malloc(a->chunk_cap);
		if(chunk->bytes == NULL) {
			free(chunk);
			return NULL;
		}
		chunk->used = 0;
		chunk->cap = a->chunk_cap;
		chunk->next = a->head;
		a->head = chunk;
	}
	ptr = chunk->bytes + chunk->used;
	chunk->used += room;
	a->spent += room;
	memset(ptr, 0, n);
	return ptr;
}

char *hc_arena_strdup(hc_arena * a, const char *s, size_t n)
{
	char *copy;

	assert(a != NULL);
	assert(s != NULL || n == 0);

	copy = hc_arena_alloc(a, n + 1u);
	if(copy == NULL) {
		return NULL;
	}
	if(n > 0) {
		memcpy(copy, s, n);
	}
	copy[n] = '\0';
	return copy;
}
