/* hc_store.c — see hc_store.h. */

#include "hc_store.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hc_db.h"
#include "hc_fold.h"
#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_identity.h"
#include "hc_json.h"
#include "hc_sql.h"
#include "hc_valid.h"

#define HC_STORE_SCHEMA_VERSION 3
#define HC_STORE_ERR 256u
#define HC_STORE_PAGE_ARENA (4u * 1024u * 1024u)
#define HC_STORE_MSG_MARGIN 8192u /* of a message's room, for its vector clock */

static const char SQL_INSERT[] =
	"INSERT OR IGNORE INTO event (dev, seq, hlc, grp, type, version, payload, sig, approved_by)"
	" VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)";
/* The queue carries what the fold of an event needs, so that listing it is
 * no join with the log: a join ordered by the log's own order let the engine
 * scan the whole log for every event written. */
static const char SQL_QUEUE[] =
	"INSERT INTO hc_queue (dev, seq, hlc, type) VALUES (?1, ?2, ?3, ?4)";
static const char SQL_QUEUED[] =
	"SELECT dev, seq, type FROM hc_queue ORDER BY hlc, dev, seq";
static const char SQL_DEQUEUE[] = "DELETE FROM hc_queue";
static const char SQL_QUEUED_COUNT[] = "SELECT count(*) FROM hc_queue";
/* Per device the contiguous prefix (06 §5.2): nothing when its first event
 * is not sequence 1; else up to the first event that has something above
 * it and no successor; else its last. */
static const char SQL_VC[] =
	"SELECT d.dev,"
	" CASE WHEN (SELECT MIN(f.seq) FROM event f WHERE f.dev = d.dev) > 1"
	"  THEN 0"
	"  ELSE COALESCE("
	"   (SELECT MIN(e.seq) FROM event e"
	"     WHERE e.dev = d.dev"
	"      AND EXISTS (SELECT 1 FROM event y WHERE y.dev = e.dev AND y.seq > e.seq)"
	"      AND NOT EXISTS (SELECT 1 FROM event x WHERE x.dev = e.dev AND x.seq = e.seq + 1)),"
	"   (SELECT MAX(m.seq) FROM event m WHERE m.dev = d.dev)) END"
	" FROM (SELECT DISTINCT dev FROM event) AS d";
static const char SQL_PAGE[] =
	"SELECT dev, seq, hlc FROM event"
	" WHERE (hlc, dev, seq) > (?1, ?2, ?3) ORDER BY hlc, dev, seq";
static const char SQL_ROW[] =
	"SELECT dev, seq, hlc, grp, type, version, payload, sig, approved_by FROM event"
	" WHERE dev = ?1 AND seq = ?2";
static const char SQL_DEV_KEY[] = "SELECT public_key FROM device WHERE id = ?1 LIMIT 1";
static const char SQL_GROUP_END[] =
	"SELECT hlc, dev, seq FROM event WHERE grp = ?1"
	" ORDER BY hlc DESC, dev DESC, seq DESC LIMIT 1";
static const char SQL_ALL[] = "SELECT dev, seq, type FROM event ORDER BY hlc, dev, seq";
static const char SQL_WALK[] =
	"SELECT dev, seq, hlc, grp, type, version, payload, sig, approved_by FROM event"
	" ORDER BY hlc, dev, seq";
/* The devices that hold a hole: fewer events than their span. */
static const char SQL_GAPS[] =
	"SELECT dev, MIN(seq) AS lo, MAX(seq) AS hi, COUNT(*) AS n FROM event"
	" GROUP BY dev";
static const char SQL_DEV_SEQS[] = "SELECT seq FROM event WHERE dev = ?1 ORDER BY seq";
static const char SQL_HAS_SEQ[] = "SELECT 1 FROM event WHERE dev = ?1 AND seq = ?2";
static const char SQL_UNFOLDED[] =
	"SELECT count(*) FROM event WHERE type NOT IN (SELECT type FROM hc_folded)";

typedef struct {
	hc_stmt *insert;    /* one event into the log */
	hc_stmt *queue;     /* note an event to fold */
	hc_stmt *queued;    /* the queued events, in fold order */
	hc_stmt *queued_n;  /* how many wait */
	hc_stmt *dequeue;
	hc_stmt *vc;
	hc_stmt *page;      /* the log's keys in fold order from a position */
	hc_stmt *row;       /* one event's full row, fetched only when wanted */
	hc_stmt *group_end; /* where a group's last event sits */
	hc_stmt *all;       /* the log in fold order, for a rebuild */
	hc_stmt *walk;      /* the log in fold order, every column, for a walk */
	hc_stmt *gaps;      /* the devices whose sequences have a hole */
	hc_stmt *dev_seqs;  /* one device's sequences, in order */
	hc_stmt *has_seq;   /* whether a device has one sequence */
	hc_stmt *dev_key;   /* a device's directory public key */
} store_stmts;

typedef struct {
	char dev[HC_ID_TEXT];
	unsigned char pk[HC_IDENTITY_PK];
} identity_key;

typedef struct {
	identity_key k[HC_VC_MAX];
	size_t n;
} key_list;

typedef struct {
	char dev[HC_ID_TEXT];
	uint64_t prefix;
	uint64_t count, lo, hi;
} dev_stat;

/* A place in the total order (02 §11). */
typedef struct {
	char hlc[HC_HLC_TEXT];
	char dev[HC_ID_TEXT];
	uint64_t seq;
} pos_t;

struct hc_store {
	hc_db *db;
	hc_fold *fold;
	store_stmts st;
	char own[HC_ID_TEXT];
	hc_identity identity;
	bool has_identity;
	identity_key trusted[HC_VC_MAX];
	size_t n_trusted;
	uint64_t own_seq;
	hc_hlc clock;
	hc_arena page_arena; /* the envelopes of the last page */
	hc_buf walk_env;    /* the envelope of the walk's last event */
	hc_vc cached_vc;    /* the clock, rebuilt when the log changes */
	hc_hold cached_hold;
	dev_stat devs[HC_VC_MAX]; /* per-device prefix and span, updated incrementally */
	size_t n_devs;
	bool cached_clock_ok;
	bool cached_hold_dirty;
	bool walking;
	bool outer_tx;
	hc_store_stats info;
	hc_store_stats tx_info;
	uint64_t tx_own_seq;
	hc_hlc tx_clock;
	char err[HC_STORE_ERR];
};

/* The event statement's columns, in their order. */
enum { COL_DEV, COL_SEQ, COL_HLC, COL_GRP, COL_TYPE, COL_VERSION, COL_PAYLOAD,
	COL_SIG, COL_BY };

static bool row_envelope(hc_stmt *st, hc_buf *env);
static void clock_note(hc_store *s, const char *dev, uint64_t seq);
static void clock_read(hc_store *s);

/* ─────────────────────────── failures and small helpers ─────────────────────────── */

/* What failed, with what the engine says. */
static bool fail(hc_store *s, const char *what)
{
	(void)snprintf(s->err, sizeof(s->err), "%s: %s", what, hc_db_error(s->db));
	return false;
}

static bool refuse(hc_store *s, const char *msg)
{
	(void)snprintf(s->err, sizeof(s->err), "%s", msg);
	return false;
}

static bool exec(hc_store *s, const char *sql)
{
	return hc_db_exec(s->db, sql) || fail(s, "a statement failed");
}

/* One statement, whole: what follows it must be blank. */
static bool prep(hc_store *s, hc_stmt **out, const char *sql)
{
	const char *tail = NULL;

	*out = NULL;
	if(!hc_db_prepare(s->db, sql, &tail, out)) {
		return fail(s, "a statement does not prepare");
	}
	if(*out == NULL || *tail != '\0') {
		return refuse(s, "a statement of the store is not one whole statement");
	}
	return true;
}

/* One integer of a query, with this device as ?1 or with no parameter. */
static bool scalar(hc_store *s, const char *sql, bool with_dev, int64_t *out)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;
	bool ok;

	*out = 0;
	if(!hc_db_prepare(s->db, sql, &tail, &st) || st == NULL) {
		return fail(s, "a query does not prepare");
	}
	ok = !with_dev || hc_stmt_bind_text(st, 1, s->own);
	ok = ok && hc_stmt_step(st);
	if(ok) {
		*out = hc_stmt_int(st, 0);
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	return ok || fail(s, "a query failed");
}

/* (hlc, dev, seq): negative, zero or positive. */
static int pos_cmp(const pos_t *a, const pos_t *b)
{
	int c = strcmp(a->hlc, b->hlc);
	if(c != 0) {
		return c;
	}
	c = strcmp(a->dev, b->dev);
	if(c != 0) {
		return c;
	}
	return (a->seq < b->seq) ? -1 : (a->seq > b->seq) ? 1 : 0;
}

/* Whether the peer lacks an event: beyond its prefix of the device, and not
 * in a range it said it holds above a hole. */
static bool wanted(const hc_vc *peer, const hc_hold *held, const char *dev,
	uint64_t seq)
{
	const hc_vc_pair *have = hc_vc_get(peer, dev);

	if(have != NULL && have->seq >= seq) {
		return false;
	}
	return !(held != NULL && hc_hold_covers(held, dev, seq));
}

static bool copy_text(char *dst, size_t cap, const char *src)
{
	if(src == NULL || strlen(src) + 1u > cap) {
		return false;
	}
	memcpy(dst, src, strlen(src) + 1u);
	return true;
}

/* ─────────────────────────── open ─────────────────────────── */

/* The schema version the file carries; 0 when the file is new — then the
 * engine answers the pragma with no row at all. */
static bool schema_version(hc_store *s, int64_t *version)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;

	*version = 0;
	if(!hc_db_prepare(s->db, "PRAGMA user_version", &tail, &st)) {
		return fail(s, "cannot read the schema version");
	}
	bool ok = (st != NULL);
	if(ok && hc_stmt_step(st)) {
		*version = hc_stmt_int(st, 0);
	}
	ok = (st != NULL) && hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	return ok || fail(s, "cannot read the schema version");
}

static bool schema_init(hc_store *s)
{
	int64_t version = 0;
	char set[64];

	if(!schema_version(s, &version)) {
		return false;
	}
	if(version == HC_STORE_SCHEMA_VERSION) {
		return true;
	}
	if(version != 0) {
		(void)snprintf(s->err, sizeof(s->err),
			"the database is of schema version %lld and this build holds version %d",
			(long long)version, HC_STORE_SCHEMA_VERSION);
		return false;
	}
	char *sql = hc_sql_join(hc_schema_sql, hc_schema_sql_lines);
	if(sql == NULL) {
		return refuse(s, "out of memory");
	}
	(void)snprintf(set, sizeof(set), "PRAGMA user_version = %d", HC_STORE_SCHEMA_VERSION);
	bool ok = hc_db_begin(s->db);
	ok = ok && hc_db_exec(s->db, sql) && hc_db_exec(s->db, set);
	free(sql);
	if(!ok) {
		(void)hc_db_rollback(s->db);
		return fail(s, "cannot write the schema");
	}
	return hc_db_commit(s->db) || fail(s, "cannot commit the schema");
}

/* The fold's own tables, local to the connection: what waits to be folded,
 * and the types this build folds. */
static bool fold_tables(hc_store *s)
{
	hc_stmt *st = NULL;
	bool ok = exec(s,
		"CREATE TEMP TABLE hc_queue (dev TEXT NOT NULL, seq INTEGER NOT NULL,"
		" hlc TEXT NOT NULL, type TEXT NOT NULL, PRIMARY KEY (dev, seq)) WITHOUT ROWID;"
		"CREATE TEMP TABLE hc_folded (type TEXT NOT NULL PRIMARY KEY) WITHOUT ROWID");

	if(ok) {
		ok = prep(s, &st, "INSERT INTO hc_folded (type) VALUES (?1)");
	}
	for(size_t i = 0; ok && i < hc_fold_types(s->fold); i++) {
		ok = hc_stmt_bind_text(st, 1, hc_fold_type(s->fold, i)) && hc_stmt_run(st);
	}
	hc_stmt_free(st);
	return ok || fail(s, "cannot note the folded types");
}

static bool prepare_all(hc_store *s)
{
	store_stmts *st = &s->st;

	return prep(s, &st->insert, SQL_INSERT) && prep(s, &st->queue, SQL_QUEUE)
		&& prep(s, &st->queued, SQL_QUEUED) && prep(s, &st->queued_n, SQL_QUEUED_COUNT)
		&& prep(s, &st->dequeue, SQL_DEQUEUE)
		&& prep(s, &st->vc, SQL_VC) && prep(s, &st->page, SQL_PAGE)
		&& prep(s, &st->row, SQL_ROW)
		&& prep(s, &st->group_end, SQL_GROUP_END) && prep(s, &st->all, SQL_ALL)
		&& prep(s, &st->walk, SQL_WALK) && prep(s, &st->gaps, SQL_GAPS)
		&& prep(s, &st->dev_seqs, SQL_DEV_SEQS) && prep(s, &st->has_seq, SQL_HAS_SEQ)
		&& prep(s, &st->dev_key, SQL_DEV_KEY);
}

/* The newest stamp in the log: ours stay after it. */
static bool seed_clock(hc_store *s)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;
	char stamp[HC_HLC_TEXT] = "";
	bool ok;

	if(!hc_db_prepare(s->db, "SELECT hlc FROM event ORDER BY hlc DESC LIMIT 1", &tail, &st)
		|| st == NULL) {
		return fail(s, "a query does not prepare");
	}
	ok = true; /* an empty log has no stamp: there is nothing to see yet */
	if(hc_stmt_step(st)) {
		ok = copy_text(stamp, sizeof(stamp), hc_stmt_text(st, 0));
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	if(!ok) {
		return fail(s, "a query failed");
	}
	hc_hlc_see(&s->clock, stamp);
	return true;
}

/* The next free sequence and the counts. */
static bool load_state(hc_store *s)
{
	int64_t v = 0;

	if(!scalar(s, "SELECT COALESCE(MAX(seq), 0) FROM event WHERE dev = ?1", true, &v)) {
		return false;
	}
	s->own_seq = (uint64_t)v;
	if(!seed_clock(s)) {
		return false;
	}
	if(!scalar(s, "SELECT count(*) FROM event", false, &v)) {
		return false;
	}
	s->info.events = (size_t)v;
	if(!scalar(s, "SELECT count(*) FROM event WHERE dev = ?1", true, &v)) {
		return false;
	}
	s->info.own = (size_t)v;
	if(!scalar(s, SQL_UNFOLDED, false, &v)) {
		return false;
	}
	s->info.unfolded = (size_t)v;
	return true;
}

bool hc_store_open(hc_store ** out, const char *path, const char *own_dev,
	char *err, size_t errsz)
{
	assert(out != NULL);
	assert(own_dev != NULL);
	assert(err == NULL || errsz > 0);

	*out = NULL;
	if(err != NULL) {
		err[0] = '\0';
	}
	if(!hc_valid_uuid7(own_dev)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "'%s' is not a device id", own_dev);
		}
		return false;
	}
	hc_store *s = calloc(1u, sizeof(*s));
	if(s == NULL) {
		return false;
	}
	(void)copy_text(s->own, sizeof(s->own), own_dev);
	bool ok = hc_db_open(&s->db, path) || fail(s, "cannot open the database");
	ok = ok && schema_init(s);
	ok = ok && hc_fold_open(&s->fold, s->db, hc_records_sql, hc_records_sql_lines,
		hc_projections_sql, hc_projections_sql_lines);
	if(!ok && s->fold != NULL) {
		(void)snprintf(s->err, sizeof(s->err), "the projections do not open: %s",
			hc_fold_error(s->fold));
	}
	ok = ok && fold_tables(s) && prepare_all(s) && load_state(s);
	if(ok) clock_read(s);
	ok = ok && hc_arena_init(&s->page_arena, HC_SYNC_MAX_BYTES + 4096u, HC_STORE_PAGE_ARENA);
	if(!ok) {
		if(s->err[0] == '\0') {
			(void)refuse(s, "the store cannot open");
		}
		if(err != NULL) {
			(void)snprintf(err, errsz, "%s", s->err);
		}
		hc_store_close(s);
		return false;
	}
	*out = s;
	return true;
}

void hc_store_close(hc_store *s)
{
	if(s == NULL) {
		return;
	}
	hc_fold_close(s->fold);
	hc_stmt_free(s->st.insert);
	hc_stmt_free(s->st.queue);
	hc_stmt_free(s->st.queued);
	hc_stmt_free(s->st.queued_n);
	hc_stmt_free(s->st.dequeue);
	hc_stmt_free(s->st.vc);
	hc_stmt_free(s->st.page);
	hc_stmt_free(s->st.row);
	hc_stmt_free(s->st.group_end);
	hc_stmt_free(s->st.all);
	hc_stmt_free(s->st.walk);
	hc_stmt_free(s->st.gaps);
	hc_stmt_free(s->st.dev_seqs);
	hc_stmt_free(s->st.has_seq);
	hc_stmt_free(s->st.dev_key);
	hc_arena_free(&s->page_arena);
	hc_buf_free(&s->walk_env);
	hc_db_close(s->db);
	free(s);
}

/* ─────────────────────────── the log and the fold ─────────────────────────── */

static bool dir_key(hc_store *s, const char *dev, unsigned char pk[HC_IDENTITY_PK],
	bool *found)
{
	hc_stmt *st = s->st.dev_key;
	bool ok = false;

	*found = false;
	if(!hc_stmt_bind_text(st, 1, dev)) {
		(void)hc_stmt_reset(st);
		return false;
	}
	if(hc_stmt_step(st)) {
		*found = true;
		const char *text = hc_stmt_text(st, 0);
		ok = text != NULL && hc_identity_public_bytes(text, pk);
	}
	if(!hc_stmt_reset(st)) {
		return false;
	}
	return ok;
}

/* A device's own device.upsert record is self-certifying: its public_key
 * field is the key its signature must verify under. */
static bool self_key(const hc_event_head *head, unsigned char pk[HC_IDENTITY_PK])
{
	hc_arena a;
	char err[64];

	if(strcmp(head->type, "device.upsert") != 0
		|| !hc_arena_init(&a, 4096u, 256u * 1024u)) {
		return false;
	}
	const hc_jnode *root = hc_json_parse(&a, head->payload, head->payload_len, err, sizeof(err));
	bool ok = false;
	if(root != NULL && root->type == HC_J_OBJ) {
		const hc_jnode *id = hc_jobj_get(root, "id");
		const hc_jnode *pkj = hc_jobj_get(root, "public_key");
		if(id != NULL && id->type == HC_J_STR && strcmp(id->str, head->dev) == 0
			&& pkj != NULL && pkj->type == HC_J_STR
			&& hc_identity_public_bytes(pkj->str, pk)) {
			ok = true;
		}
	}
	hc_arena_free(&a);
	return ok;
}

static bool listed_key(const identity_key *list, size_t n, const char *dev,
	unsigned char pk[HC_IDENTITY_PK], bool *found)
{
	*found = false;
	for(size_t i = 0; i < n; i++) {
		if(strcmp(list[i].dev, dev) == 0) {
			memcpy(pk, list[i].pk, HC_IDENTITY_PK);
			*found = true;
			return true;
		}
	}
	return false;
}

static bool add_key(identity_key *list, size_t *n, const char *dev,
	const unsigned char pk[HC_IDENTITY_PK])
{
	for(size_t i = 0; i < *n; i++) {
		if(strcmp(list[i].dev, dev) == 0) {
			return memcmp(list[i].pk, pk, HC_IDENTITY_PK) == 0;
		}
	}
	if(*n >= HC_VC_MAX || strlen(dev) >= HC_ID_TEXT) {
		return true; /* no room to cache; this event still verifies */
	}
	identity_key *k = &list[(*n)++];
	(void)snprintf(k->dev, sizeof(k->dev), "%s", dev);
	memcpy(k->pk, pk, HC_IDENTITY_PK);
	return true;
}

static bool verify_signature(hc_store *s, const hc_event_head *head, key_list *pending)
{
	unsigned char pk[HC_IDENTITY_PK];
	bool found = false;

	if(s->has_identity && strcmp(head->dev, s->own) == 0) {
		return hc_event_verify(head, s->identity.pk);
	}
	if(dir_key(s, head->dev, pk, &found)) {
		return hc_event_verify(head, pk);
	}
	if(found) {
		return false; /* the directory row names a key that does not decode */
	}
	if(listed_key(pending->k, pending->n, head->dev, pk, &found)) {
		return hc_event_verify(head, pk);
	}
	if(listed_key(s->trusted, s->n_trusted, head->dev, pk, &found)) {
		return hc_event_verify(head, pk);
	}
	if(self_key(head, pk)) {
		if(!hc_event_verify(head, pk)) {
			return false;
		}
		return add_key(pending->k, &pending->n, head->dev, pk);
	}
	return false;
}

/* Check one envelope and, when its dev:seq is new, put it in the log and
 * in the fold's queue. */
static bool keep(hc_store *s, const hc_sync_event *ev, key_list *pending,
	bool *is_new, uint64_t now_ms)
{
	hc_arena a;
	hc_event_head head;
	bool ok;

	*is_new = false;
	/* the check copies the whole event into one chunk of the arena: a
	 * proposal of many items is larger than a page of small events */
	if(!hc_arena_init(&a, ev->len + 4096u, HC_STORE_PAGE_ARENA)) {
		return refuse(s, "out of memory");
	}
	ok = hc_event_check(ev->json, ev->len, &a, &head);
	if(!ok) {
		/* not ours to keep; the rest of the message stands */
		s->info.refused++;
		(void)snprintf(s->err, sizeof(s->err), "an event does not pass the check: %.120s",
			(ev->len > 0) ? ev->json : "(empty)");
		hc_arena_free(&a);
		return true;
	}
	if(!verify_signature(s, &head, pending)) {
		s->info.refused++;
		(void)snprintf(s->err, sizeof(s->err), "an event of %.12s:%llu does not verify",
			head.dev, (unsigned long long)head.seq);
		hc_arena_free(&a);
		return true;
	}
	if(now_ms != 0 && hc_clock_ahead(hc_hlc_unix_ms(head.hlc), now_ms)) {
		s->info.refused++;
		(void)snprintf(s->err, sizeof(s->err),
			"an event of %.12s:%llu is stamped from a clock ahead of the local one",
			head.dev, (unsigned long long)head.seq);
		hc_arena_free(&a);
		return true;
	}
	hc_stmt *in = s->st.insert;
	const bool has_grp = (head.grp[0] != '\0');
	const bool has_by = (head.approved_by[0] != '\0');
	ok = hc_stmt_bind_text(in, 1, head.dev) && hc_stmt_bind_int(in, 2, (int64_t)head.seq)
		&& hc_stmt_bind_text(in, 3, head.hlc)
		&& (has_grp ? hc_stmt_bind_text(in, 4, head.grp) : hc_stmt_bind_null(in, 4))
		&& hc_stmt_bind_text(in, 5, head.type) && hc_stmt_bind_int(in, 6, head.version)
		&& hc_stmt_bind_text(in, 7, head.payload) && hc_stmt_bind_text(in, 8, head.sig)
		&& (has_by ? hc_stmt_bind_text(in, 9, head.approved_by) : hc_stmt_bind_null(in, 9))
		&& hc_stmt_run(in);
	if(!ok) {
		(void)fail(s, "cannot write an event to the log");
		hc_arena_free(&a);
		return false;
	}
	*is_new = (hc_db_changes(s->db) == 1);
	if(*is_new) {
		s->info.events++;
		if(strcmp(head.dev, s->own) == 0) {
			s->info.own++;
			if(head.seq > s->own_seq) {
				s->own_seq = head.seq; /* a sequence of ours seen elsewhere is never reused */
			}
		}
		hc_hlc_see(&s->clock, head.hlc); /* our stamps stay after what we hold */
		ok = hc_stmt_bind_text(s->st.queue, 1, head.dev)
			&& hc_stmt_bind_int(s->st.queue, 2, (int64_t)head.seq)
			&& hc_stmt_bind_text(s->st.queue, 3, head.hlc)
			&& hc_stmt_bind_text(s->st.queue, 4, head.type) && hc_stmt_run(s->st.queue);
		if(!ok) {
			(void)fail(s, "cannot queue an event");
		}
		else {
			clock_note(s, head.dev, head.seq);
		}
	}
	hc_arena_free(&a);
	return ok;
}

typedef struct {
	char dev[HC_ID_TEXT];
	char type[HC_SYNC_TYPE_MAX + 1u];
	uint64_t seq;
} queued_t;

/* The queued events, read into memory first: the fold writes while the
 * list would be read. */
static queued_t *queued_read(hc_store *s, size_t *n)
{
	int64_t count = 0;

	*n = 0;
	hc_stmt *cnt = s->st.queued_n;
	if(!hc_stmt_step(cnt)) {
		(void)fail(s, "cannot count the events to fold");
		(void)hc_stmt_reset(cnt);
		return NULL;
	}
	count = hc_stmt_int(cnt, 0);
	if(!hc_stmt_reset(cnt)) {
		(void)fail(s, "cannot count the events to fold");
		return NULL;
	}
	queued_t *items = calloc((size_t)count + 1u, sizeof(*items));
	if(items == NULL) {
		(void)refuse(s, "out of memory");
		return NULL;
	}
	hc_stmt *st = s->st.queued;
	while(hc_stmt_step(st) && *n < (size_t)count) {
		queued_t *it = &items[(*n)++];
		if(!copy_text(it->dev, sizeof(it->dev), hc_stmt_text(st, 0))
			|| !copy_text(it->type, sizeof(it->type), hc_stmt_text(st, 2))) {
			*n = 0;
			break;
		}
		it->seq = (uint64_t)hc_stmt_int(st, 1);
	}
	const bool ok = hc_stmt_reset(st);
	if(!ok || *n != (size_t)count) {
		free(items);
		(void)fail(s, "cannot list the events to fold");
		return NULL;
	}
	return items;
}

/* Fold what a message added, in (hlc, dev, seq) order. An event its
 * projection refuses is kept in the log and counted: a later event of what
 * it touches recomputes it (hc_fold.h). */
static bool fold_queued(hc_store *s)
{
	size_t n = 0;
	queued_t *items = queued_read(s, &n);

	if(items == NULL) {
		return false;
	}
	for(size_t i = 0; i < n; i++) {
		const hc_fold_result r = hc_fold_apply(s->fold, items[i].type, items[i].dev,
			items[i].seq);
		if(r == HC_FOLD_FAILED) {
			s->info.failed++;
			(void)snprintf(s->err, sizeof(s->err), "an event was not folded: %s",
				hc_fold_error(s->fold));
		}
		else if(r == HC_FOLD_SKIPPED) {
			s->info.unfolded++;
		}
	}
	free(items);
	return hc_stmt_run(s->st.dequeue) || fail(s, "cannot empty the fold's queue");
}

typedef struct {
	hc_store_stats info;
	uint64_t own_seq;
	hc_hlc clock;
} store_state;

static void state_save(const hc_store *s, store_state *st)
{
	st->info = s->info;
	st->own_seq = s->own_seq;
	st->clock = s->clock;
}

static void state_restore(hc_store *s, const store_state *st)
{
	s->info = st->info;
	s->own_seq = st->own_seq;
	s->clock = st->clock;
	s->cached_clock_ok = false;
}

/* One transaction around events and their fold. */
static bool transact(hc_store *s, const hc_sync_event *ev, size_t n,
	uint64_t now_ms, size_t *kept)
{
	store_state before;
	key_list pending;
	bool ok;

	*kept = 0;
	memset(&pending, 0, sizeof(pending));
	if(s->outer_tx) {
		ok = hc_stmt_run(s->st.dequeue);
		for(size_t i = 0; ok && i < n; i++) {
			bool is_new = false;
			ok = keep(s, &ev[i], &pending, &is_new, now_ms);
			*kept += is_new ? 1u : 0u;
		}
		ok = ok && fold_queued(s);
		return ok;
	}
	if(!hc_db_begin(s->db)) {
		return fail(s, "cannot begin");
	}
	state_save(s, &before);
	ok = hc_stmt_run(s->st.dequeue);
	for(size_t i = 0; ok && i < n; i++) {
		bool is_new = false;
		ok = keep(s, &ev[i], &pending, &is_new, now_ms);
		*kept += is_new ? 1u : 0u;
	}
	ok = ok && fold_queued(s);
	if(!ok) {
		(void)hc_db_rollback(s->db);
		state_restore(s, &before);
		return false;
	}
	if(!hc_db_commit(s->db)) {
		(void)hc_db_rollback(s->db);
		state_restore(s, &before);
		return fail(s, "cannot commit");
	}
	return true;
}

size_t hc_store_apply_at(hc_store *s, const hc_sync_event *ev, size_t n,
	uint64_t now_ms)
{
	size_t kept = 0;

	assert(s != NULL);
	assert(ev != NULL || n == 0);

	if(!transact(s, ev, n, now_ms, &kept)) {
		return SIZE_MAX; /* nothing was applied */
	}
	return kept;
}

size_t hc_store_apply(hc_store *s, const hc_sync_event *ev, size_t n)
{
	return hc_store_apply_at(s, ev, n, 0);
}

bool hc_store_tx_begin(hc_store *s)
{
	assert(s != NULL);

	if(s->outer_tx) {
		return refuse(s, "a transaction is already open");
	}
	if(!hc_db_begin(s->db)) {
		return fail(s, "cannot begin an outer transaction");
	}
	s->tx_info = s->info;
	s->tx_own_seq = s->own_seq;
	s->tx_clock = s->clock;
	s->outer_tx = true;
	return true;
}

bool hc_store_tx_commit(hc_store *s)
{
	assert(s != NULL);

	if(!s->outer_tx) {
		return refuse(s, "no outer transaction is open");
	}
	if(!hc_db_commit(s->db)) {
		(void)hc_db_rollback(s->db);
		s->info = s->tx_info;
		s->own_seq = s->tx_own_seq;
		s->clock = s->tx_clock;
		s->cached_clock_ok = false;
		s->outer_tx = false;
		return fail(s, "cannot commit an outer transaction");
	}
	s->outer_tx = false;
	return true;
}

void hc_store_tx_rollback(hc_store *s)
{
	assert(s != NULL);

	if(!s->outer_tx) {
		return;
	}
	(void)hc_db_rollback(s->db);
	s->info = s->tx_info;
	s->own_seq = s->tx_own_seq;
	s->clock = s->tx_clock;
	s->cached_clock_ok = false;
	s->outer_tx = false;
}

bool hc_store_emit(hc_store *s, uint64_t now_ms, const char *grp,
	const char *type, int version, const char *payload, size_t len)
{
	hc_event_head head;
	hc_buf env;
	hc_sync_event ev;
	size_t kept = 0;
	bool ok;

	assert(s != NULL);
	assert(grp != NULL);
	assert(type != NULL);
	assert(payload != NULL || len == 0);

	memset(&head, 0, sizeof(head));
	memset(&env, 0, sizeof(env));
	if(payload == NULL) {
		payload = "";
	}
	if(!copy_text(head.dev, sizeof(head.dev), s->own)
		|| !copy_text(head.grp, sizeof(head.grp), grp)
		|| !copy_text(head.type, sizeof(head.type), type)) {
		return refuse(s, "the event's group or type is too long");
	}
	if(!s->has_identity) {
		return refuse(s, "the store has no identity to sign with");
	}
	hc_hlc_now(&s->clock, now_ms, head.hlc);
	head.seq = s->own_seq + 1u;
	head.version = version;
	head.payload = payload;
	head.payload_len = len;
	ok = hc_event_sign(&head, &s->identity);
	ok = ok && hc_buf_init(&env, 512u) && hc_event_build(&env, &head);
	if(ok) {
		ev.json = env.data;
		ev.len = env.len;
		ok = transact(s, &ev, 1u, 0, &kept) && kept == 1u;
	}
	hc_buf_free(&env);
	return ok;
}

/* ─────────────────────────── what the log says ─────────────────────────── */

static bool hold_ranges(hc_store *s, const char *dev, hc_hold *hold);

static bool has_seq(hc_store *s, const char *dev, uint64_t seq)
{
	hc_stmt *st = s->st.has_seq;
	bool found = false;

	if(hc_stmt_bind_text(st, 1, dev) && hc_stmt_bind_int(st, 2, (int64_t)seq)
		&& hc_stmt_step(st)) {
		found = true;
	}
	if(!hc_stmt_reset(st)) {
		return false;
	}
	return found;
}

/* Update the cached clock for one newly inserted event. Sequential appends
 * cost no query; filling a hole advances the prefix through the known rows. */
static void clock_note(hc_store *s, const char *dev, uint64_t seq)
{
	dev_stat *d = NULL;

	if(!s->cached_clock_ok) {
		return;
	}
	for(size_t i = 0; i < s->n_devs; i++) {
		if(strcmp(s->devs[i].dev, dev) == 0) {
			d = &s->devs[i];
			break;
		}
	}
	if(d == NULL) {
		if(s->n_devs >= HC_VC_MAX || strlen(dev) >= HC_ID_TEXT) {
			s->cached_clock_ok = false;
			return;
		}
		d = &s->devs[s->n_devs++];
		memset(d, 0, sizeof(*d));
		memcpy(d->dev, dev, strlen(dev) + 1u);
		d->lo = seq;
		d->hi = seq;
	}
	if(seq > d->hi) d->hi = seq;
	if(seq < d->lo) d->lo = seq;
	d->count++;
	s->cached_hold_dirty = true;
	uint64_t p = d->prefix;
	if(seq == p + 1u) {
		do {
			p++;
			if(p >= d->hi) break;
		} while(has_seq(s, dev, p + 1u));
		d->prefix = p;
	}
	if(!hc_vc_raise(&s->cached_vc, dev, d->prefix)) {
		s->cached_clock_ok = false;
	}
}

/* Rebuild the cached clock (prefixes and the ranges above holes) from the
 * log once; after that clock_note keeps it current for new events. */
static void clock_read(hc_store *s)
{
	char dev[HC_ID_TEXT];
	hc_stmt *st;
	bool overflow = false;

	if(s->cached_clock_ok) {
		return;
	}
	hc_vc_init(&s->cached_vc);
	hc_hold_init(&s->cached_hold);
	s->n_devs = 0;
	st = s->st.gaps;
	while(hc_stmt_step(st)) {
		if(!copy_text(dev, sizeof(dev), hc_stmt_text(st, 0))) {
			overflow = true;
			continue;
		}
		if(s->n_devs >= HC_VC_MAX) {
			overflow = true;
			continue;
		}
		dev_stat *d = &s->devs[s->n_devs++];
		memset(d, 0, sizeof(*d));
		memcpy(d->dev, dev, strlen(dev) + 1u);
		d->lo = (uint64_t)hc_stmt_int(st, 1);
		d->hi = (uint64_t)hc_stmt_int(st, 2);
		d->count = (uint64_t)hc_stmt_int(st, 3);
	}
	(void)hc_stmt_reset(st);
	while(hc_stmt_step(s->st.vc)) {
		if(copy_text(dev, sizeof(dev), hc_stmt_text(s->st.vc, 0))) {
			const uint64_t prefix = (uint64_t)hc_stmt_int(s->st.vc, 1);
			if(!hc_vc_raise(&s->cached_vc, dev, prefix)) {
				overflow = true;
			}
			for(size_t i = 0; i < s->n_devs; i++) {
				if(strcmp(s->devs[i].dev, dev) == 0) {
					s->devs[i].prefix = prefix;
					break;
				}
			}
		}
	}
	(void)hc_stmt_reset(s->st.vc);
	for(size_t i = 0; i < s->n_devs; i++) {
		const dev_stat *d = &s->devs[i];
		if(d->lo != 1u || d->count != d->hi - d->lo + 1u) {
			(void)hold_ranges(s, d->dev, &s->cached_hold);
		}
	}
	s->cached_clock_ok = !overflow;
	s->cached_hold_dirty = false;
}

void hc_store_vc(hc_store *s, hc_vc *vc)
{
	assert(s != NULL);
	assert(vc != NULL);

	clock_read(s);
	*vc = s->cached_vc;
}

void hc_store_info(const hc_store *s, hc_store_stats * info)
{
	assert(s != NULL);
	assert(info != NULL);

	*info = s->info;
}

const char *hc_store_error(const hc_store *s)
{
	assert(s != NULL);

	return s->err;
}

/* Where the last event of a group sits. */
static bool group_end(hc_store *s, const char *grp, pos_t *end)
{
	hc_stmt *st = s->st.group_end;

	memset(end, 0, sizeof(*end));
	bool ok = hc_stmt_bind_text(st, 1, grp) && hc_stmt_step(st);
	if(ok) {
		ok = copy_text(end->hlc, sizeof(end->hlc), hc_stmt_text(st, 0))
			&& copy_text(end->dev, sizeof(end->dev), hc_stmt_text(st, 1));
		end->seq = (uint64_t)hc_stmt_int(st, 2);
	}
	/* a read inside a read: the statement goes back either way */
	if(!hc_stmt_reset(st)) {
		ok = false;
	}
	return ok;
}

/* The end of the group an event belongs to, asked once a group in a page:
 * the events of one group come one after another, and a lookup for each
 * made a page quadratic in the size of a group. */
static bool group_hold(hc_store *s, const char *grp, const pos_t *cur, pos_t *hold,
	bool *holding, char *known, size_t known_cap)
{
	if(grp == NULL) {
		return true;
	}
	if(strcmp(known, grp) == 0) {
		return true; /* asked already for this group */
	}
	if(!copy_text(known, known_cap, grp)) {
		return false;
	}
	pos_t end;
	if(!group_end(s, grp, &end)) {
		return false;
	}
	if(pos_cmp(&end, cur) > 0 && (!*holding || pos_cmp(&end, hold) > 0)) {
		*hold = end;
		*holding = true;
	}
	return true;
}

/* Whether a row the peer lacks is still ahead of the page statement (which
 * is mid-run; it goes back to its start here). */
static bool rows_wanted(hc_store *s, const hc_vc *peer, const hc_hold *held)
{
	bool found = false;

	while(!found && hc_stmt_step(s->st.page)) {
		const char *dev = hc_stmt_text(s->st.page, 0);
		if(dev != NULL && wanted(peer, held, dev, (uint64_t)hc_stmt_int(s->st.page, 1))) {
			found = true;
		}
	}
	(void)hc_stmt_reset(s->st.page);
	return found;
}

size_t hc_store_page(hc_store *s, const hc_vc *peer, const hc_hold *held,
	size_t max_events, size_t max_bytes, hc_sync_event *out, bool *more)
{
	hc_buf env;
	pos_t hold;
	pos_t cur;
	bool holding = false;
	size_t n = 0, bytes = 0;
	bool stop = false;
	bool broken = false;
	char known[HC_ID_TEXT] = ""; /* the group whose end was asked last */

	assert(s != NULL);
	assert(peer != NULL);
	assert(out != NULL || max_events == 0);
	assert(more != NULL);

	*more = false;
	clock_read(s);
	/* a peer that holds every prefix and this store has no holes holds all:
	 * an empty session need not scan the whole log */
	if(s->cached_clock_ok) {
		bool holes = false;
		for(size_t i = 0; i < s->n_devs; i++) {
			const dev_stat *d = &s->devs[i];
			if(d->lo != 1u || d->count != d->hi - d->lo + 1u) {
				holes = true;
				break;
			}
		}
		bool covered = !holes;
		for(size_t i = 0; covered && i < s->cached_vc.n; i++) {
			const hc_vc_pair *them = hc_vc_get(peer, s->cached_vc.v[i].dev);
			if(them == NULL || them->seq < s->cached_vc.v[i].seq) {
				covered = false;
			}
		}
		if(covered) {
			return 0;
		}
	}
	memset(&hold, 0, sizeof(hold));
	memset(&cur, 0, sizeof(cur));
	hc_arena_free(&s->page_arena);
	if(!hc_arena_init(&s->page_arena, HC_SYNC_MAX_BYTES + 4096u, HC_STORE_PAGE_ARENA)
		|| !hc_buf_init(&env, 1024u)) {
		return 0;
	}
	hc_stmt *st = s->st.page;
	if(!hc_stmt_bind_text(st, 1, "") || !hc_stmt_bind_text(st, 2, "")
		|| !hc_stmt_bind_int(st, 3, 0)) {
		(void)hc_stmt_reset(st);
		hc_buf_free(&env);
		return 0;
	}
	while(!stop && !broken) {
		if(n >= max_events) {
			stop = true; /* hard capacity bound: a group larger than this is cut */
			break;
		}
		if(!hc_stmt_step(st)) {
			break;
		}
		const char *dev = hc_stmt_text(st, 0);
		const uint64_t seq = (uint64_t)hc_stmt_int(st, 1);
		if(dev == NULL || !copy_text(cur.hlc, sizeof(cur.hlc), hc_stmt_text(st, 2))
			|| !copy_text(cur.dev, sizeof(cur.dev), dev)) {
			broken = true;
			break;
		}
		cur.seq = seq;
		if(!wanted(peer, held, dev, seq)) {
			continue;
		}
		hc_stmt *row = s->st.row;
		if(!hc_stmt_bind_text(row, 1, dev) || !hc_stmt_bind_int(row, 2, (int64_t)seq)
			|| !hc_stmt_step(row)) {
			broken = true;
			break;
		}
		char grp_buf[HC_ID_TEXT];
		grp_buf[0] = '\0';
		bool grp_ok = hc_stmt_null(row, COL_GRP)
			|| copy_text(grp_buf, sizeof(grp_buf), hc_stmt_text(row, COL_GRP));
		bool env_ok = grp_ok && row_envelope(row, &env);
		(void)hc_stmt_reset(row);
		if(!env_ok) {
			broken = true;
			break;
		}
		const char *grp = (grp_buf[0] != '\0') ? grp_buf : NULL;
		/* the hard bound of a message comes before the wholeness of a group:
		 * a group too large for one message travels in several */
		if(bytes > 0 && bytes + env.len + 1u > HC_SYNC_MAX_BYTES - HC_STORE_MSG_MARGIN) {
			*more = true;
			break;
		}
		char *copy = hc_arena_strdup(&s->page_arena, env.data, env.len);
		if(copy == NULL) {
			broken = true; /* the page outgrew its room */
			break;
		}
		out[n].json = copy;
		out[n].len = env.len;
		n++;
		bytes += env.len + 1u;
		/* a group holds a soft cut (max_bytes) until its last event; it never
		 * holds the hard event capacity */
		if(!group_hold(s, grp, &cur, &hold, &holding, known, sizeof(known))) {
			broken = true;
			break;
		}
		if(n >= max_events) {
			stop = true;
		}
		else if(bytes >= max_bytes) {
			stop = !(holding && pos_cmp(&hold, &cur) > 0);
		}
	}
	hc_buf_free(&env);
	if(stop) {
		*more = rows_wanted(s, peer, held);
	}
	else {
		(void)hc_stmt_reset(st);
	}
	return n;
}

/* The ranges of one device above its holes: its sequences in order, the
 * runs between holes recorded — the run from 1 is the prefix, already told
 * by the clock. */
static bool hold_ranges(hc_store *s, const char *dev, hc_hold *hold)
{
	hc_stmt *st = s->st.dev_seqs;
	uint64_t start = 0, prev = 0;
	bool ok = hc_stmt_bind_text(st, 1, dev);

	while(ok && hc_stmt_step(st)) {
		const uint64_t seq = (uint64_t)hc_stmt_int(st, 0);
		if(start == 0u) {
			start = seq;
		}
		else if(seq != prev + 1u) { /* a hole closes the run start..prev */
			if(start != 1u) {
				(void)hc_hold_add(hold, dev, start, prev); /* no room: sent again */
			}
			start = seq;
		}
		prev = seq;
	}
	if(!hc_stmt_reset(st)) {
		ok = false;
	}
	if(ok && start != 0u && start != 1u) {
		(void)hc_hold_add(hold, dev, start, prev);
	}
	return ok;
}

void hc_store_clock(hc_store *s, hc_vc *vc, hc_hold *hold)
{
	assert(s != NULL);
	assert(vc != NULL);
	assert(hold != NULL);

	clock_read(s);
	if(s->cached_clock_ok && s->cached_hold_dirty) {
		hc_hold_init(&s->cached_hold);
		for(size_t i = 0; i < s->n_devs; i++) {
			const dev_stat *d = &s->devs[i];
			if(d->lo != 1u || d->count != d->hi - d->lo + 1u) {
				(void)hold_ranges(s, d->dev, &s->cached_hold);
			}
		}
		s->cached_hold_dirty = false;
	}
	*vc = s->cached_vc;
	*hold = s->cached_hold;
}

bool hc_store_rebuild(hc_store *s)
{
	char dev[HC_ID_TEXT];
	char type[HC_SYNC_TYPE_MAX + 1u];
	bool ok;

	assert(s != NULL);

	if(!hc_db_begin(s->db)) {
		return fail(s, "cannot begin a rebuild");
	}
	if(!hc_fold_clear(s->fold)) {
		(void)snprintf(s->err, sizeof(s->err), "cannot empty the state tables: %s",
			hc_fold_error(s->fold));
		(void)hc_db_rollback(s->db);
		return false;
	}
	ok = true;
	while(ok && hc_stmt_step(s->st.all)) {
		if(!copy_text(dev, sizeof(dev), hc_stmt_text(s->st.all, 0))
			|| !copy_text(type, sizeof(type), hc_stmt_text(s->st.all, 2))) {
			ok = false;
			break;
		}
		const hc_fold_result r = hc_fold_apply(s->fold, type, dev,
			(uint64_t)hc_stmt_int(s->st.all, 1));
		/* refused: kept and counted, as in any fold */
		if(r == HC_FOLD_FAILED) {
			s->info.failed++;
			(void)snprintf(s->err, sizeof(s->err), "an event was not folded: %s",
				hc_fold_error(s->fold));
		}
	}
	ok = hc_stmt_reset(s->st.all) && ok;
	if(!ok) {
		(void)hc_db_rollback(s->db);
		return false;
	}
	return hc_db_commit(s->db) || fail(s, "cannot commit a rebuild");
}

typedef struct {
	uint64_t seq;
	int version;
	char grp[HC_ID_TEXT];
	char type[HC_SYNC_TYPE_MAX + 1u];
	char approved_by[HC_ID_TEXT];
	char *payload;
} future_row_t;

static bool future_boundary(uint64_t now_ms, char out[13])
{
	const uint64_t max_ms = 0xffffffffffffull;
	uint64_t allowed = now_ms;

	if(allowed > max_ms - HC_CLOCK_SKEW_MS) {
		allowed = max_ms;
	}
	else {
		allowed += HC_CLOCK_SKEW_MS;
	}
	const int n = snprintf(out, 13, "%012llx", (unsigned long long)allowed);
	return n == 12;
}

static bool future_count_bound(hc_store *s, const char *bound, size_t *count)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;
	bool ok;

	*count = 0;
	if(!hc_db_prepare(s->db,
		"SELECT count(*) FROM event WHERE dev = ?1 AND substr(hlc, 1, 12) > ?2",
		&tail, &st) || st == NULL) {
		return fail(s, "a query does not prepare");
	}
	ok = hc_stmt_bind_text(st, 1, s->own) && hc_stmt_bind_text(st, 2, bound)
		&& hc_stmt_step(st);
	if(ok) {
		*count = (size_t)hc_stmt_int(st, 0);
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	return ok || fail(s, "a query failed");
}

bool hc_store_future_events(hc_store *s, uint64_t now_ms, size_t *count)
{
	char bound[13];

	assert(s != NULL);
	assert(count != NULL);

	*count = 0;
	if(!future_boundary(now_ms, bound)) {
		return fail(s, "the wall clock is out of range");
	}
	return future_count_bound(s, bound, count);
}

static void future_rows_free(future_row_t *rows, size_t n)
{
	if(rows == NULL) {
		return;
	}
	for(size_t i = 0; i < n; i++) {
		free(rows[i].payload);
	}
	free(rows);
}

static bool future_rows_read(hc_store *s, const char *bound, future_row_t **out,
	size_t *n_out)
{
	const char *sql = "SELECT seq, grp, type, version, payload, approved_by"
		" FROM event WHERE dev = ?1 AND substr(hlc, 1, 12) > ?2"
		" ORDER BY hlc, dev, seq";
	hc_stmt *st = NULL;
	const char *tail = NULL;
	size_t count = 0, got = 0;
	bool ok;

	*out = NULL;
	*n_out = 0;
	if(!future_count_bound(s, bound, &count)) {
		return false;
	}
	if(count == 0) {
		return true;
	}
	if(count > SIZE_MAX / sizeof(future_row_t)) {
		return fail(s, "too many future events");
	}
	future_row_t *rows = calloc(count, sizeof(*rows));
	if(rows == NULL) {
		return fail(s, "out of memory");
	}
	if(!hc_db_prepare(s->db, sql, &tail, &st) || st == NULL) {
		free(rows);
		return fail(s, "a query does not prepare");
	}
	ok = hc_stmt_bind_text(st, 1, s->own) && hc_stmt_bind_text(st, 2, bound);
	while(ok && got < count && hc_stmt_step(st)) {
		future_row_t *r = &rows[got];
		const char *payload = hc_stmt_text(st, 4);
		r->seq = (uint64_t)hc_stmt_int(st, 0);
		r->grp[0] = '\0';
		r->approved_by[0] = '\0';
		ok = (hc_stmt_null(st, 1) || copy_text(r->grp, sizeof(r->grp), hc_stmt_text(st, 1)))
			&& copy_text(r->type, sizeof(r->type), hc_stmt_text(st, 2));
		r->version = (int)hc_stmt_int(st, 3);
		if(ok && payload != NULL) {
			size_t len = strlen(payload);
			r->payload = malloc(len + 1u);
			ok = (r->payload != NULL);
			if(ok) {
				memcpy(r->payload, payload, len + 1u);
			}
		}
		else {
			ok = false;
		}
		if(ok) {
			ok = hc_stmt_null(st, 5)
				|| copy_text(r->approved_by, sizeof(r->approved_by), hc_stmt_text(st, 5));
		}
		if(ok) {
			got++;
		}
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	if(!ok || got != count) {
		future_rows_free(rows, count);
		return fail(s, !ok ? "a query failed" : "the future events changed under the read");
	}
	*out = rows;
	*n_out = count;
	return true;
}

static bool future_seed_clock(hc_store *s, const char *bound, hc_hlc *clock)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;
	char stamp[HC_HLC_TEXT] = "";
	bool ok;

	memset(clock, 0, sizeof(*clock));
	if(!hc_db_prepare(s->db,
		"SELECT hlc FROM event WHERE substr(hlc, 1, 12) <= ?1"
		" ORDER BY hlc DESC, dev DESC, seq DESC LIMIT 1", &tail, &st) || st == NULL) {
		return fail(s, "a query does not prepare");
	}
	ok = hc_stmt_bind_text(st, 1, bound);
	if(ok && hc_stmt_step(st)) {
		ok = copy_text(stamp, sizeof(stamp), hc_stmt_text(st, 0));
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	if(ok && stamp[0] != '\0') {
		hc_hlc_see(clock, stamp);
	}
	return ok || fail(s, "a query failed");
}

bool hc_store_repair_future(hc_store *s, uint64_t now_ms, size_t *repaired)
{
	char bound[13];
	future_row_t *rows = NULL;
	size_t n = 0;
	hc_hlc clock;
	hc_stmt *up = NULL;
	const char *tail = NULL;
	bool ok;

	assert(s != NULL);
	assert(repaired != NULL);

	*repaired = 0;
	if(s->outer_tx) {
		return refuse(s, "cannot repair future events inside a transaction");
	}
	if(!s->has_identity) {
		return refuse(s, "the store has no identity to sign with");
	}
	if(!future_boundary(now_ms, bound)) {
		return fail(s, "the wall clock is out of range");
	}
	if(!future_count_bound(s, bound, &n)) {
		return false;
	}
	if(n == 0) {
		return true;
	}
	if(!hc_db_begin(s->db)) {
		return fail(s, "cannot begin the repair");
	}
	ok = future_rows_read(s, bound, &rows, &n)
		&& future_seed_clock(s, bound, &clock)
		&& hc_db_prepare(s->db,
			"UPDATE event SET hlc = ?1, sig = ?2 WHERE dev = ?3 AND seq = ?4",
			&tail, &up) && up != NULL;
	for(size_t i = 0; ok && i < n; i++) {
		hc_event_head head;
		memset(&head, 0, sizeof(head));
		ok = copy_text(head.dev, sizeof(head.dev), s->own)
			&& copy_text(head.grp, sizeof(head.grp), rows[i].grp)
			&& copy_text(head.type, sizeof(head.type), rows[i].type)
			&& copy_text(head.approved_by, sizeof(head.approved_by), rows[i].approved_by);
		head.seq = rows[i].seq;
		head.version = rows[i].version;
		head.payload = rows[i].payload;
		head.payload_len = (rows[i].payload != NULL) ? strlen(rows[i].payload) : 0u;
		hc_hlc_now(&clock, now_ms, head.hlc);
		ok = ok && hc_event_sign(&head, &s->identity);
		ok = ok && hc_stmt_bind_text(up, 1, head.hlc)
			&& hc_stmt_bind_text(up, 2, head.sig)
			&& hc_stmt_bind_text(up, 3, s->own)
			&& hc_stmt_bind_int(up, 4, (int64_t)rows[i].seq)
			&& hc_stmt_run(up);
		if(ok) {
			(*repaired)++;
		}
	}
	hc_stmt_free(up);
	future_rows_free(rows, n);
	if(!ok) {
		(void)hc_db_rollback(s->db);
		return fail(s, "cannot repair the future events");
	}
	if(!hc_db_commit(s->db)) {
		(void)hc_db_rollback(s->db);
		*repaired = 0;
		return fail(s, "cannot commit the repair");
	}
	if(!hc_store_rebuild(s)) {
		*repaired = 0;
		return false;
	}
	s->clock.last_ms = 0;
	s->clock.count = 0;
	if(!seed_clock(s)) {
		return false;
	}
	s->cached_clock_ok = false;
	return true;
}

bool hc_store_set_identity(hc_store *s, const hc_identity *id)
{
	assert(s != NULL);

	if(id == NULL || strcmp(id->dev, s->own) != 0) {
		return refuse(s, "the identity belongs to another device");
	}
	s->identity = *id;
	s->has_identity = true;
	return true;
}

bool hc_store_trust_device(hc_store *s, const char *dev, const char *public_key)
{
	unsigned char pk[HC_IDENTITY_PK];

	assert(s != NULL);
	if(dev == NULL || public_key == NULL || !hc_valid_uuid7(dev)
		|| !hc_identity_public_bytes(public_key, pk)) {
		return refuse(s, "a trusted device key is not a device id and a base64 key");
	}
	return add_key(s->trusted, &s->n_trusted, dev, pk);
}

uint64_t hc_store_own_seq(const hc_store *s)
{
	assert(s != NULL);

	return s->own_seq;
}

void hc_store_own_floor(hc_store *s, uint64_t seq)
{
	assert(s != NULL);

	if(seq > s->own_seq) {
		s->own_seq = seq;
	}
}

/* The envelope of the event statement's current row (the columns in their
 * order), written into env. */
static bool row_envelope(hc_stmt *st, hc_buf *env)
{
	hc_event_head head;
	const char *payload = hc_stmt_text(st, COL_PAYLOAD);
	bool ok;

	memset(&head, 0, sizeof(head));
	head.seq = (uint64_t)hc_stmt_int(st, COL_SEQ);
	head.version = (int)hc_stmt_int(st, COL_VERSION);
	head.payload = payload;
	head.payload_len = (payload != NULL) ? strlen(payload) : 0u;
	env->len = 0;
	ok = copy_text(head.dev, sizeof(head.dev), hc_stmt_text(st, COL_DEV))
		&& copy_text(head.hlc, sizeof(head.hlc), hc_stmt_text(st, COL_HLC))
		&& (hc_stmt_null(st, COL_GRP)
			|| copy_text(head.grp, sizeof(head.grp), hc_stmt_text(st, COL_GRP)))
		&& copy_text(head.type, sizeof(head.type), hc_stmt_text(st, COL_TYPE))
		&& copy_text(head.sig, sizeof(head.sig), hc_stmt_text(st, COL_SIG))
		&& (hc_stmt_null(st, COL_BY)
			|| copy_text(head.approved_by, sizeof(head.approved_by), hc_stmt_text(st, COL_BY)));
	return ok && hc_event_build(env, &head);
}

bool hc_store_walk_start(hc_store *s)
{
	assert(s != NULL);

	s->walking = false;
	(void)hc_stmt_reset(s->st.walk);
	if(s->walk_env.data == NULL && !hc_buf_init(&s->walk_env, 4096u)) {
		(void)refuse(s, "out of memory");
		return false;
	}
	s->walking = true;
	return true;
}

int hc_store_walk_next(hc_store *s, hc_sync_event *out)
{
	assert(s != NULL);
	assert(out != NULL);

	if(!s->walking) {
		return 0;
	}
	if(!hc_stmt_step(s->st.walk)) {
		s->walking = false;
		if(!hc_stmt_reset(s->st.walk)) {
			(void)fail(s, "the log cannot be walked");
			return -1;
		}
		return 0;
	}
	if(!row_envelope(s->st.walk, &s->walk_env)) {
		s->walking = false;
		(void)hc_stmt_reset(s->st.walk);
		(void)refuse(s, "an event of the log does not build its envelope");
		return -1;
	}
	out->json = s->walk_env.data;
	out->len = s->walk_env.len;
	return 1;
}

void hc_store_walk_end(hc_store *s)
{
	assert(s != NULL);

	s->walking = false;
	(void)hc_stmt_reset(s->st.walk);
}

bool hc_store_dump(hc_store *s, const char *sql, hc_buf *out)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;

	assert(s != NULL);
	assert(sql != NULL);
	assert(out != NULL);

	if(!hc_db_prepare(s->db, sql, &tail, &st)) {
		return fail(s, "the query does not prepare");
	}
	if(st == NULL) {
		return refuse(s, "the query is empty");
	}
	const int cols = hc_stmt_columns(st);
	bool ok = true;
	while(ok && hc_stmt_step(st)) {
		for(int c = 0; ok && c < cols; c++) {
			const char *text = hc_stmt_text(st, c);
			ok = (c == 0 || hc_buf_putc(out, '\t'))
				&& hc_buf_puts(out, (hc_stmt_null(st, c) || text == NULL) ? "\\N" : text);
		}
		ok = ok && hc_buf_putc(out, '\n');
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	return ok || fail(s, "the query failed");
}

bool hc_store_read(hc_store *s, const char *sql, const char *const *args,
	size_t n_args, bool (*row)(void *ctx, hc_stmt *st), void *ctx)
{
	hc_stmt *st = NULL;
	const char *tail = NULL;

	assert(s != NULL);
	assert(sql != NULL);
	assert(args != NULL || n_args == 0);
	assert(row != NULL);

	if(!hc_db_prepare(s->db, sql, &tail, &st)) {
		return fail(s, "the read does not prepare");
	}
	if(st == NULL || *tail != '\0') {
		hc_stmt_free(st);
		return refuse(s, "a read statement is not one whole statement");
	}
	bool ok = true;
	for(size_t i = 0; ok && i < n_args; i++) {
		ok = (args[i] != NULL)
			? hc_stmt_bind_text(st, (int)i + 1, args[i])
			: hc_stmt_bind_null(st, (int)i + 1);
	}
	while(ok && hc_stmt_step(st)) {
		if(!row(ctx, st)) {
			hc_stmt_reset(st);
			hc_stmt_free(st);
			return refuse(s, "the read's callback stopped the query");
		}
	}
	ok = hc_stmt_reset(st) && ok;
	hc_stmt_free(st);
	return ok || fail(s, "the read failed");
}
