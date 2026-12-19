/* hc_store.h — the store of one device: the event log and its fold in
 * SQLite (spike 3, 12 §13.3; the design is 02 §10–11 and 06 §5).
 *
 * The log is the record and the state tables are what the fold makes of
 * it (01 §3): every event is kept as it arrived, and what it does to the
 * state is the SQL of the projections, recomputed from the log at every
 * step (hc_fold.h). A store is owned by one thread, which pays no lock.
 *
 * A message's events are applied in one transaction: each is checked whole
 * and kept when its dev:seq is new (the merge is idempotent on dev:seq),
 * all of the new ones go into the log first, and then each is folded in
 * (hlc, dev, seq) order — so the fold of an event sees every event of the
 * same message, and a failure rolls the whole message back. An event whose
 * projection refuses it is kept in the log and counted, never half-folded.
 *
 * The log is paged in (hlc, dev, seq) order, oldest first, cut where no
 * group is open where groups fit: a group larger than the hard bounds is
 * split across messages, and the fold tolerates it — nothing in it waits
 * for a group to be complete (02 §10.2, D61).
 */
#ifndef HC_STORE_H
#define HC_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_buf.h"
#include "hc_db.h"
#include "hc_hlc.h"
#include "hc_sync.h"
#include "hc_vc.h"

typedef struct hc_store hc_store;

typedef struct {
	size_t events;   /* in the log */
	size_t own;      /* of this device */
	size_t unfolded; /* of a type this build stores and does not fold */
	size_t failed;   /* since the store opened: refused by their projection */
	size_t refused;  /* since the store opened: not passing the check */
} hc_store_stats;

/* Open the database at path (creating it), or in memory when path is NULL.
 * own_dev is this device: its events take the next free sequence, and a
 * sequence of its seen elsewhere is never reused. False when the file is
 * not a database of this schema version, or for any other reason — which
 * err then holds (a buffer of errsz bytes, or NULL not to know). */
bool hc_store_open(hc_store ** out, const char *path, const char *own_dev,
	char *err, size_t errsz);
void hc_store_close(hc_store * s);

/* The device's own key pair: every event it emits is signed with it, and
 * every incoming event must verify under its author's key. Set it once
 * after open, before any event is emitted. */
bool hc_store_set_identity(hc_store * s, const hc_identity * id);

/* Cache a device public key (base64, 32 bytes) for signature verification
 * before its device.upsert record arrives; a device's own self-signed
 * device.upsert record enrolls it without this. */
bool hc_store_trust_device(hc_store * s, const char *dev, const char *public_key);

/* Append an event of this device: seq is the next, hlc the clock's next
 * stamp over the wall clock now_ms (the core has no clock), and the event
 * is stored and folded like any other. */
bool hc_store_emit(hc_store * s, uint64_t now_ms, const char *grp,
	const char *type, int version, const char *payload, size_t len);

/* Events of a message (checked again, each whole); kept when new and
 * folded. How many were new; SIZE_MAX when the transaction failed and
 * nothing was applied (hc_store_error says why). hc_store_apply_at also
 * refuses events stamped more than HC_CLOCK_SKEW_MS ahead of now_ms (0
 * disables the check, for fixtures); hc_store_apply is the unchecked form. */
size_t hc_store_apply(hc_store *s, const hc_sync_event * ev, size_t n);
size_t hc_store_apply_at(hc_store *s, const hc_sync_event * ev, size_t n,
	uint64_t now_ms);

/* Count this device's events stamped more than HC_CLOCK_SKEW_MS ahead of
 * now_ms, and re-sign them with fresh HLC stamps at or just after now_ms
 * (keeping dev:seq, payload and order) so a corrected clock can recover. */
bool hc_store_future_events(hc_store *s, uint64_t now_ms, size_t *count);
bool hc_store_repair_future(hc_store *s, uint64_t now_ms, size_t *repaired);

/* An outer transaction around several hc_store_apply calls (the bundle's
 * all-or-nothing import). Inside one, hc_store_apply joins it instead of
 * opening its own; rollback restores the store to before the begin. */
bool hc_store_tx_begin(hc_store *s);
bool hc_store_tx_commit(hc_store *s);
void hc_store_tx_rollback(hc_store *s);

/* The vector clock of the log (06 §5.2): per device, the contiguous
 * prefix. */
void hc_store_vc(hc_store *s, hc_vc * vc);

/* What a message says of this store (hc_sync.h): the clock's prefixes, and
 * per device the ranges held above a hole — a phone restored from an older
 * bundle has a permanent one, and without the ranges its peers would keep
 * sending it what it holds there. */
void hc_store_clock(hc_store *s, hc_vc * vc, hc_hold * hold);

/* The events the holder of peer (its clock) and held (its ranges above
 * holes; NULL for none) lacks, oldest first and in whole groups where they
 * fit: at most max_events (a group is cut when it reaches that capacity),
 * about max_bytes for starting another group, never more than a message
 * holds (a group larger than the bounds is cut). The envelopes live until
 * the next page. */
size_t hc_store_page(hc_store *s, const hc_vc * peer, const hc_hold * held,
	size_t max_events, size_t max_bytes, hc_sync_event * out, bool *more);

void hc_store_info(const hc_store *s, hc_store_stats * info);

/* The next sequence this device gives its own event. */
uint64_t hc_store_own_seq(const hc_store *s);

/* Never let this device's sequence fall below seq: a phone that lost its
 * log (wiped, restored from an older bundle) must not write a new event
 * under a dev:seq its peers already hold with other content (13 §4). */
void hc_store_own_floor(hc_store *s, uint64_t seq);

/* Walk the log in fold order, (hlc, dev, seq): start once, then next
 * until it returns false. The envelope of an event lives until the next
 * call or the end; one walk at a time. */
bool hc_store_walk_start(hc_store *s);
/* 1: the next event; 0: the end; -1: a failure (hc_store_error says). */
int hc_store_walk_next(hc_store *s, hc_sync_event *out);
void hc_store_walk_end(hc_store *s);

/* Fold the whole log onto empty state tables: the check that the
 * incremental fold is the fold (a test's tool, and a repair). */
bool hc_store_rebuild(hc_store *s);

/* Rows of a query as text — a column per tab, NULL as \N, a row per line
 * — for a report, a test or a look. */
bool hc_store_dump(hc_store *s, const char *sql, hc_buf * out);

/* Run one read statement with ?1..?n_args bound as text (NULL for SQL
 * NULL), calling row on each row until it returns false. The read views
 * (hc_view.h) use this; false when the statement does not prepare, fails,
 * or the callback stopped it (hc_store_error says why). */
bool hc_store_read(hc_store *s, const char *sql, const char *const *args,
	size_t n_args, bool (*row)(void *ctx, hc_stmt *st), void *ctx);

/* Snapshots and pruning (13 §4, 10 §6, D52). A snapshot is the state
 * tables plus the clock of the log prefix they represent, compressed with
 * zstd; it is taken locally when a phone prunes, and adopted by a phone
 * that fell behind. After pruning the log holds only events after the
 * snapshot boundary; the fold keeps the boundary's stock levels as its
 * baseline, so a later event folds over them without the pruned history. */
bool hc_store_snapshot_write(hc_store *s, const char *path, char *err,
	size_t errsz);
/* Build a snapshot to path and prune every event it covers; the state
 * tables stay, the log becomes events after the boundary. */
bool hc_store_snapshot_prune(hc_store *s, const char *path, char *err,
	size_t errsz);
/* Replace the state tables with a snapshot's and fold on top whatever local
 * events the snapshot does not cover (they stay in the log and sync as
 * usual). A future-stamped local event is refused as for a bundle. */
bool hc_store_snapshot_adopt(hc_store *s, const char *path, uint64_t now_ms,
	char *err, size_t errsz);
/* The database's size in bytes (its pages), for the D52 threshold check. */
bool hc_store_db_bytes(hc_store *s, uint64_t *bytes);
/* Whether a snapshot boundary is in force. */
bool hc_store_has_snapshot(hc_store *s);

/* The message of the last thing that failed. */
const char *hc_store_error(const hc_store *s);

#endif /* HC_STORE_H */
