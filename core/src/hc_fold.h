/* hc_fold.h — the projections (13 §5; spike 3 of 12 §13.3).
 *
 * The fold is the SQL of gen/hc_records.sql and core/projections.sql,
 * executed as it is: their '-- hc:' sections name the event types whose
 * statements follow, and ?1 and ?2 of every statement are the device and
 * the sequence of the event. An event type projected by neither file, or
 * one this build does not know, is stored and skipped (02 §10.3).
 *
 * Every statement recomputes what the event touches from the whole log, so
 * the fold never depends on the order events arrive in, and nothing is
 * kept between two events. The statements of a type are prepared the first
 * time one of its events is folded, and an event's statements run inside a
 * savepoint: one that fails leaves nothing behind (06 §16).
 */
#ifndef HC_FOLD_H
#define HC_FOLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_db.h"

typedef struct hc_fold hc_fold;

typedef enum {
	HC_FOLD_DONE,    /* the statements of the event's type ran */
	HC_FOLD_SKIPPED, /* a type this build defers, or does not know */
	HC_FOLD_FAILED   /* a statement refused the event; nothing was left behind */
} hc_fold_result;

/* One generated text — an array of its lines — as one NUL-terminated copy
 * the caller frees; NULL when memory is out. */
char *hc_sql_join(const char *const *lines, size_t n);

/* Run the objects of the two texts on the database (their indexes, their
 * views) and read their sections. The generated text comes first. On a
 * failure *out holds the fold, for its message (hc_fold_error), and the
 * caller closes it. */
bool hc_fold_open(hc_fold ** out, hc_db * db, const char *const *records,
	size_t n_records, const char *const *projections, size_t n_projections);
void hc_fold_close(hc_fold * f);

hc_fold_result hc_fold_apply(hc_fold * f, const char *type, const char *dev,
	uint64_t seq);

/* Empty the state tables: the first half of a rebuild (the store folds the
 * whole log after it). */
bool hc_fold_clear(hc_fold * f);

/* The event types this build folds, and how many. */
size_t hc_fold_types(const hc_fold * f);
const char *hc_fold_type(const hc_fold * f, size_t i);

/* The message of the last statement that refused an event. */
const char *hc_fold_error(const hc_fold * f);

#endif /* HC_FOLD_H */
