/* bench.c — the host measurement harness of 10 §7: fold a mockgen file
 * into a store (memory or a file), build a snapshot, adopt one, or time
 * kind search over the `search` profile's 18,000 kinds and five languages.
 * It is the feedstock measurement, not part of the phone (14 §1).
 *
 *   hcbench fold FILE [--db PATH] [--snapshot PATH]
 *   hcbench adopt SNAP
 *   hcbench search FILE [--iterations N]
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>

#include "hc_arena.h"
#include "hc_json.h"
#include "hc_store.h"
#include "hc_sync.h"
#include "hc_view.h"

#define DEV_X "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1da0"
#define BATCH_EVENTS 2048u
#define BATCH_BYTES (512u * 1024u)

static double ms_now(void)
{
	struct timespec ts;

	if(clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static long long rss_kb(void)
{
	struct rusage ru;

	if(getrusage(RUSAGE_SELF, &ru) != 0) return 0;
	return (long long)ru.ru_maxrss;
}

static long long file_bytes(const char *path)
{
	struct stat st;

	return (stat(path, &st) == 0) ? (long long)st.st_size : -1;
}

static bool flush_batch(hc_store *s, hc_sync_event *batch, size_t *n,
	const char *why)
{
	if(*n == 0) return true;
	if(hc_store_apply(s, batch, *n) == SIZE_MAX) {
		(void)fprintf(stderr, "hcbench: %s: %s\n", why, hc_store_error(s));
		return false;
	}
	*n = 0;
	return true;
}

/* A mockgen stream writes each device's own device.upsert record after some
 * of that device's plain events; trust the keys first, as a paired store
 * would hold them in its directory (test_mock does the same). */
static bool trust_stream_keys(hc_store *s, const char *path)
{
	char *line = NULL;
	size_t cap = 0;
	ssize_t got;
	FILE *f = fopen(path, "rb");
	bool ok = f != NULL;

	while(ok && (got = getline(&line, &cap, f)) >= 0) {
		hc_arena a;
		hc_event_head head;
		hc_arena_init(&a, (size_t)got + 4096u, (size_t)got * 4u + 65536u);
		if(hc_event_check(line, (size_t)got, &a, &head)
			&& strcmp(head.type, "device.upsert") == 0) {
			hc_arena pa;
			hc_arena_init(&pa, head.payload_len + 256u,
				head.payload_len * 4u + 4096u);
			char jerr[64];
			const hc_jnode *root = hc_json_parse(&pa, head.payload,
				head.payload_len, jerr, sizeof(jerr));
			if(root != NULL && root->type == HC_J_OBJ) {
				const hc_jnode *id = hc_jobj_get(root, "id");
				const hc_jnode *pk = hc_jobj_get(root, "public_key");
				if(id != NULL && id->type == HC_J_STR && pk != NULL
					&& pk->type == HC_J_STR) {
					(void)hc_store_trust_device(s, id->str, pk->str);
				}
			}
			hc_arena_free(&pa);
		}
		hc_arena_free(&a);
	}
	free(line);
	if(f != NULL) (void)fclose(f);
	return ok;
}

/* Stream a mockgen JSONL file into the store in wire-sized batches. */
static bool fold_file(hc_store *s, const char *path, size_t *events)
{
	static char batchbuf[BATCH_BYTES];
	hc_sync_event batch[BATCH_EVENTS];
	char *line = NULL;
	size_t cap = 0, n = 0, used = 0;

	FILE *f = fopen(path, "rb");
	if(f == NULL) {
		(void)fprintf(stderr, "hcbench: cannot read %s\n", path);
		return false;
	}
	bool ok = true;
	ssize_t got;
	while(ok && (got = getline(&line, &cap, f)) >= 0) {
		while(got > 0 && (line[got - 1] == '\n' || line[got - 1] == '\r')) got--;
		if(got == 0) continue;
		if(n >= BATCH_EVENTS || used + (size_t)got + 1u > sizeof(batchbuf)) {
			ok = flush_batch(s, batch, &n, "a batch was refused");
			used = 0;
			if(!ok) break;
		}
		memcpy(batchbuf + used, line, (size_t)got);
		batch[n].json = batchbuf + used;
		batch[n].len = (size_t)got;
		used += (size_t)got + 1u;
		n++;
		(*events)++;
	}
	free(line);
	(void)fclose(f);
	return ok && flush_batch(s, batch, &n, "a batch was refused");
}

static char *parse_path(int argc, char *argv[], const char *flag)
{
	for(int i = 1; i + 1 < argc; i++) {
		if(strcmp(argv[i], flag) == 0) return argv[i + 1];
	}
	return NULL;
}

static int cmd_fold(int argc, char *argv[])
{
	const char *file = argv[2];
	const char *db = parse_path(argc, argv, "--db");
	const char *snap = parse_path(argc, argv, "--snapshot");
	char err[256], side[1024];
	hc_store *s = NULL;
	hc_store_stats st;
	size_t events = 0;
	double t0, t1;

	if(db != NULL) {
		(void)remove(db);
		if(snprintf(side, sizeof(side), "%s-wal", db) > 0) (void)remove(side);
		if(snprintf(side, sizeof(side), "%s-shm", db) > 0) (void)remove(side);
	}
	if(!hc_store_open(&s, db, DEV_X, err, sizeof(err))) {
		(void)fprintf(stderr, "hcbench: open: %s\n", err);
		return 1;
	}
	bool ok = trust_stream_keys(s, file);
	t0 = ms_now();
	ok = ok && fold_file(s, file, &events);
	t1 = ms_now();
	memset(&st, 0, sizeof(st));
	hc_store_info(s, &st);
	if(ok) {
		(void)printf("fold: %zu events in %.0f ms (%.3f ms an event),"
			" kept %zu, refused %zu, failed %zu\n", events, t1 - t0,
			events ? (t1 - t0) / (double)events : 0.0, st.events,
			st.refused, st.failed);
		if(st.refused > 0) {
			(void)printf("first refusal: %s\n", hc_store_error(s));
		}
	}
	char snap_err[256] = "";
	if(ok && snap != NULL) {
		t0 = ms_now();
		ok = hc_store_snapshot_write(s, snap, snap_err, sizeof(snap_err));
		t1 = ms_now();
		if(ok) {
			(void)printf("snapshot: %s, %lld bytes, written in %.0f ms\n",
				snap, file_bytes(snap), t1 - t0);
		}
		else {
			(void)fprintf(stderr, "hcbench: snapshot: %s\n", snap_err);
		}
	}
	hc_store_close(s);
	if(ok && db != NULL) {
		(void)printf("database: %s, %lld bytes (%.0f bytes an event)\n",
			db, file_bytes(db),
			events ? (double)file_bytes(db) / (double)events : 0.0);
	}
	if(ok) {
		(void)printf("peak rss: %lld kB\n", rss_kb());
	}
	return ok ? 0 : 1;
}

static int cmd_adopt(int argc, char *argv[])
{
	char err[256];
	hc_store *s = NULL;
	hc_store_stats st;
	double t0, t1;

	(void)argc;
	if(!hc_store_open(&s, NULL, DEV_X, err, sizeof(err))) {
		(void)fprintf(stderr, "hcbench: open: %s\n", err);
		return 1;
	}
	t0 = ms_now();
	bool ok = hc_store_snapshot_adopt(s, argv[2], 0, err, sizeof(err));
	t1 = ms_now();
	if(!ok) {
		(void)fprintf(stderr, "hcbench: adopt: %s\n", err);
	}
	else {
		memset(&st, 0, sizeof(st));
		hc_store_info(s, &st);
		(void)printf("adopt: %s in %.0f ms, %zu events in the baseline,"
			" peak rss %lld kB\n", argv[2], t1 - t0, st.events, rss_kb());
	}
	hc_store_close(s);
	return ok ? 0 : 1;
}

static void run_search(hc_store *s, unsigned iterations)
{
	static const char *const queries[] = {
		"Flour 42", "Мука 42", "Mehl 42", "Farine 42", "Harina 42",
		"AZÚCAR 10", "flour 4", "мука 4", "Flour 4x", "Шуруп 10"
	};
	const size_t nq = sizeof(queries) / sizeof(queries[0]);
	hc_view_query q;

	memset(&q, 0, sizeof(q));
	q.langs[0] = "en";
	q.langs[1] = "ru";
	q.n_langs = 2u;
	q.limit = 10u;
	for(size_t i = 0; i < nq; i++) {
		double best_find = 1e18, sum_find = 0.0;
		double best_sugg = 1e18, sum_sugg = 0.0;
		size_t found_sugg = 0;
		char id[HC_ID_TEXT];
		for(unsigned r = 0; r < iterations; r++) {
			double t0 = ms_now();
			(void)hc_view_find_kind(s, &q, queries[i], id, sizeof(id));
			double t1 = ms_now();
			hc_arena a;
			const hc_view_kind_suggestion *rows = NULL;
			size_t n = 0, total = 0;
			(void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
			double t2 = ms_now();
			(void)hc_view_suggest_kinds(s, &q, &a, queries[i], &rows, &n,
				&total);
			double t3 = ms_now();
			found_sugg = n;
			hc_arena_free(&a);
			if(t1 - t0 < best_find) best_find = t1 - t0;
			if(t3 - t2 < best_sugg) best_sugg = t3 - t2;
			sum_find += t1 - t0;
			sum_sugg += t3 - t2;
		}
		(void)printf("%-14.14s find %.2f ms (avg %.2f)  suggest %.2f ms"
			" (avg %.2f), %zu rows\n", queries[i], best_find,
			sum_find / iterations, best_sugg, sum_sugg / iterations,
			found_sugg);
	}
}

static int cmd_search(int argc, char *argv[])
{
	const char *file = argv[2];
	const char *it = parse_path(argc, argv, "--iterations");
	unsigned iterations = (it != NULL) ? (unsigned)strtoul(it, NULL, 10) : 3u;
	char err[256];
	hc_store *s = NULL;
	size_t events = 0;
	double t0, t1;

	if(iterations == 0u) iterations = 1u;
	if(!hc_store_open(&s, NULL, DEV_X, err, sizeof(err))) {
		(void)fprintf(stderr, "hcbench: open: %s\n", err);
		return 1;
	}
	bool ok = trust_stream_keys(s, file);
	t0 = ms_now();
	ok = ok && fold_file(s, file, &events);
	t1 = ms_now();
	if(!ok) {
		hc_store_close(s);
		return 1;
	}
	(void)printf("search fold: %zu events in %.0f ms\n", events, t1 - t0);
	run_search(s, iterations);
	hc_store_close(s);
	return 0;
}

int main(int argc, char *argv[])
{
	if(argc >= 3 && strcmp(argv[1], "fold") == 0) return cmd_fold(argc, argv);
	if(argc >= 3 && strcmp(argv[1], "adopt") == 0) return cmd_adopt(argc, argv);
	if(argc >= 3 && strcmp(argv[1], "search") == 0) return cmd_search(argc, argv);
	(void)fprintf(stderr,
		"usage: hcbench fold FILE [--db PATH] [--snapshot PATH]\n"
		"       hcbench adopt SNAP\n"
		"       hcbench search FILE [--iterations N]\n");
	return 2;
}
