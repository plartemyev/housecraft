/* hc_bundle.c — see hc_bundle.h. */

#define _POSIX_C_SOURCE 200809L

#include "hc_bundle.h"

#include <assert.h>
#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hc_buf.h"
#include "hc_id.h"
#include "hc_json.h"
#include "hc_sync.h"
#include "hc_valid.h"

#define BUNDLE_MAGIC "HCBUNDLE"
#define BUNDLE_MAGIC_LEN 8u
#define BUNDLE_VERSION 2u
#define BUNDLE_SALT crypto_pwhash_SALTBYTES
#define BUNDLE_KEY crypto_secretstream_xchacha20poly1305_KEYBYTES
#define BUNDLE_HEADER crypto_secretstream_xchacha20poly1305_HEADERBYTES
#define BUNDLE_ABYTES crypto_secretstream_xchacha20poly1305_ABYTES
#define BUNDLE_PATH_MAX 480u
#define BUNDLE_BLOCK HC_BUNDLE_BLOCK
#define BUNDLE_BATCH_ARENA (4u * HC_SYNC_MAX_BYTES)

static_assert(BUNDLE_MAGIC_LEN + 1u + BUNDLE_SALT + BUNDLE_HEADER == HC_BUNDLE_HEAD_BYTES,
	"the head of a bundle is 49 bytes");

static bool fail(char *err, size_t errsz, const char *msg)
{
	if(err != NULL) {
		(void)snprintf(err, errsz, "%s", msg);
	}
	return false;
}

static bool fail_io(char *err, size_t errsz, const char *what, const char *path)
{
	if(err != NULL) {
		(void)snprintf(err, errsz, "%s %s", what, path);
	}
	return false;
}

/* Argon2id over the passphrase and the salt: slow on purpose, and the same
 * on every device. */
static bool derive(unsigned char key[BUNDLE_KEY],
	const unsigned char salt[BUNDLE_SALT], const char *passphrase, size_t len)
{
	const int rc = crypto_pwhash(key, BUNDLE_KEY, passphrase,
		(unsigned long long)len, salt, crypto_pwhash_OPSLIMIT_INTERACTIVE,
		crypto_pwhash_MEMLIMIT_INTERACTIVE, crypto_pwhash_ALG_ARGON2ID13);

	return rc == 0;
}

static bool put_num(hc_buf *b, uint64_t v)
{
	char tmp[24];
	const int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);

	return n > 0 && (size_t)n < sizeof(tmp) && hc_buf_puts(b, tmp);
}

/* A message's worth of the bundle's events: kept when new, folded. */
static bool apply_batch(hc_store *s, const hc_sync_event *batch, size_t n,
	uint64_t now_ms, char *err, size_t errsz)
{
	hc_store_stats before, after;

	hc_store_info(s, &before);
	const size_t kept = hc_store_apply_at(s, batch, n, now_ms);
	hc_store_info(s, &after);
	if(kept == SIZE_MAX) {
		return fail(err, errsz, hc_store_error(s));
	}
	if(after.refused != before.refused || after.failed != before.failed) {
		(void)snprintf(err, errsz, "an event of the bundle was not kept or not folded: %s",
			hc_store_error(s));
		return false;
	}
	return true;
}

/* ─────────────────────────── writing ─────────────────────────── */

typedef struct {
	FILE *f;
	crypto_secretstream_xchacha20poly1305_state st;
	unsigned char *clear;
	unsigned char *cipher;
	size_t used;
	bool broken;
} writer_t;

/* One block of the stream to the file. */
static bool writer_push(writer_t *w, unsigned char tag)
{
	unsigned long long cipher_len = 0;

	if(crypto_secretstream_xchacha20poly1305_push(&w->st, w->cipher, &cipher_len,
		w->clear, (unsigned long long)w->used, NULL, 0, tag) != 0) {
		return false;
	}
	w->used = 0;
	return fwrite(w->cipher, 1, (size_t)cipher_len, w->f) == (size_t)cipher_len;
}

/* Clear text into the stream, a block at a time. */
static bool writer_put(writer_t *w, const char *data, size_t n)
{
	while(n > 0 && !w->broken) {
		const size_t room = BUNDLE_BLOCK - w->used;
		const size_t take = (n < room) ? n : room;
		memcpy(w->clear + w->used, data, take);
		w->used += take;
		data += take;
		n -= take;
		if(w->used == BUNDLE_BLOCK) {
			w->broken = !writer_push(w, 0);
		}
	}
	return !w->broken;
}

static void writer_free(writer_t *w)
{
	free(w->clear);
	free(w->cipher);
	w->clear = NULL;
	w->cipher = NULL;
}

/* The head line: the version, the count and the clock of what is held. */
static bool head_line(hc_buf *b, size_t events, const hc_vc *vc)
{
	bool ok = hc_buf_puts(b, "{\"v\":") && put_num(b, BUNDLE_VERSION)
		&& hc_buf_puts(b, ",\"events\":") && put_num(b, events) && hc_buf_puts(b, ",\"vc\":{");

	for(size_t i = 0; ok && i < vc->n; i++) {
		ok = (i == 0 || hc_buf_putc(b, ','))
			&& hc_buf_put_json_str(b, vc->v[i].dev, strlen(vc->v[i].dev))
			&& hc_buf_putc(b, ':') && put_num(b, vc->v[i].seq);
	}
	return ok && hc_buf_puts(b, "}}\n");
}

bool hc_bundle_export(hc_store *s, const char *path, const char *passphrase,
	size_t len, hc_bundle_info *info, char *err, size_t errsz)
{
	unsigned char salt[BUNDLE_SALT], header[BUNDLE_HEADER], key[BUNDLE_KEY];
	char tmp[BUNDLE_PATH_MAX + 4u];
	hc_buf head;
	hc_vc vc;
	hc_store_stats st;
	hc_sync_event ev;
	writer_t w;
	bool ok;
	int r;

	assert(s != NULL);
	assert(path != NULL);
	assert(passphrase != NULL || len == 0);
	assert(errsz > 0);

	memset(info, 0, sizeof(*info));
	memset(&w, 0, sizeof(w));
	if(err != NULL) {
		err[0] = '\0';
	}
	if(len == 0) {
		return fail(err, errsz, "a bundle needs a passphrase");
	}
	if(strlen(path) + 1u > BUNDLE_PATH_MAX) {
		return fail(err, errsz, "the path is too long for a bundle");
	}
	(void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	w.clear = malloc(BUNDLE_BLOCK);
	w.cipher = malloc(BUNDLE_BLOCK + BUNDLE_ABYTES);
	if(w.clear == NULL || w.cipher == NULL) {
		writer_free(&w);
		return fail(err, errsz, "out of memory");
	}
	w.f = fopen(tmp, "wb");
	if(w.f == NULL) {
		writer_free(&w);
		return fail_io(err, errsz, "cannot write", tmp);
	}
	randombytes_buf(salt, sizeof(salt));
	ok = derive(key, salt, passphrase, len);
	if(ok) {
		ok = crypto_secretstream_xchacha20poly1305_init_push(&w.st, header, key) == 0;
	}
	sodium_memzero(key, sizeof(key));
	if(ok) {
		ok = fwrite(BUNDLE_MAGIC, 1, BUNDLE_MAGIC_LEN, w.f) == BUNDLE_MAGIC_LEN
			&& fputc((int)BUNDLE_VERSION, w.f) != EOF
			&& fwrite(salt, 1, sizeof(salt), w.f) == sizeof(salt)
			&& fwrite(header, 1, sizeof(header), w.f) == sizeof(header);
	}
	if(ok) {
		hc_store_info(s, &st);
		hc_store_vc(s, &vc);
		info->events = st.events;
		info->vc = vc;
		ok = hc_buf_init(&head, 1024u);
		if(ok) {
			ok = head_line(&head, st.events, &vc) && writer_put(&w, head.data, head.len);
			hc_buf_free(&head);
		}
	}
	if(ok) {
		ok = hc_store_walk_start(s);
	}
	r = 1;
	while(ok && (r = hc_store_walk_next(s, &ev)) == 1) {
		ok = writer_put(&w, ev.json, ev.len) && writer_put(&w, "\n", 1u);
	}
	hc_store_walk_end(s);
	if(ok && r != 0) {
		ok = fail(err, errsz, hc_store_error(s));
	}
	/* the last block carries the final tag, when it holds nothing else */
	if(ok) {
		ok = writer_push(&w, crypto_secretstream_xchacha20poly1305_tag_final());
	}
	if(ok && fflush(w.f) != 0) {
		ok = fail(err, errsz, "cannot flush the bundle");
	}
	if(ok && fchmod(fileno(w.f), 0600) != 0) {
		ok = fail(err, errsz, "cannot protect the bundle");
	}
	if(ok && fsync(fileno(w.f)) != 0) {
		ok = fail(err, errsz, "cannot sync the bundle");
	}
	if(fclose(w.f) != 0) {
		ok = fail(err, errsz, "cannot close the bundle");
	}
	w.f = NULL;
	writer_free(&w);
	if(!ok) {
		(void)remove(tmp);
		return false;
	}
	if(rename(tmp, path) != 0) {
		(void)remove(tmp);
		return fail_io(err, errsz, "cannot put the bundle at", path);
	}
	return true;
}

/* ─────────────────────────── reading ─────────────────────────── */

typedef struct {
	FILE *f;
	crypto_secretstream_xchacha20poly1305_state st;
	unsigned char salt[BUNDLE_SALT], header[BUNDLE_HEADER], key[BUNDLE_KEY];
	unsigned char *clear;
	unsigned char *cipher;
	bool final;    /* the block with the final tag came */
	bool trailing; /* something followed it */
	bool broken;   /* a block did not open, or the file ended early */
} reader_t;

static void reader_close(reader_t *r)
{
	sodium_memzero(r->key, sizeof(r->key));
	if(r->f != NULL) {
		(void)fclose(r->f);
		r->f = NULL;
	}
	free(r->clear);
	free(r->cipher);
	r->clear = NULL;
	r->cipher = NULL;
}

static bool reader_open(reader_t *r, const char *path, const char *passphrase,
	size_t len, char *err, size_t errsz)
{
	unsigned char head[HC_BUNDLE_HEAD_BYTES];
	bool ok;

	memset(r, 0, sizeof(*r));
	if(len == 0) {
		return fail(err, errsz, "a bundle needs a passphrase");
	}
	r->clear = malloc(BUNDLE_BLOCK);
	r->cipher = malloc(BUNDLE_BLOCK + BUNDLE_ABYTES);
	r->f = fopen(path, "rb");
	if(r->clear == NULL || r->cipher == NULL) {
		ok = fail(err, errsz, "out of memory");
	}
	else if(r->f == NULL) {
		ok = fail_io(err, errsz, "cannot read", path);
	}
	else if(fread(head, 1, sizeof(head), r->f) != sizeof(head)) {
		ok = fail(err, errsz, "the file is not a bundle: too short");
	}
	else if(memcmp(head, BUNDLE_MAGIC, BUNDLE_MAGIC_LEN) != 0 || head[8] != BUNDLE_VERSION) {
		ok = fail(err, errsz, "the file is not a bundle of this version");
	}
	else {
		memcpy(r->salt, head + BUNDLE_MAGIC_LEN + 1u, BUNDLE_SALT);
		memcpy(r->header, head + BUNDLE_MAGIC_LEN + 1u + BUNDLE_SALT, BUNDLE_HEADER);
		ok = derive(r->key, r->salt, passphrase, len);
	}
	if(!ok) {
		reader_close(r);
		return false;
	}
	return true;
}

/* The stream from its first block: once for the check, once to apply. */
static bool reader_start(reader_t *r)
{
	r->final = false;
	r->trailing = false;
	r->broken = false;
	if(fseek(r->f, (long)HC_BUNDLE_HEAD_BYTES, SEEK_SET) != 0) {
		return false;
	}
	return crypto_secretstream_xchacha20poly1305_init_pull(&r->st, r->header, r->key) == 0;
}

/* The next block of clear text; false after the last one, and when the
 * stream cannot be read on (the flags say which). */
static bool reader_next(reader_t *r, const unsigned char **clear, size_t *len)
{
	const size_t want = BUNDLE_BLOCK + BUNDLE_ABYTES;
	unsigned long long clear_len = 0;
	unsigned char tag = 0;
	const size_t got = fread(r->cipher, 1, want, r->f);

	if(got == 0) {
		if(!r->final) {
			r->broken = true; /* the end without the final tag: a truncated file */
		}
		return false;
	}
	if(crypto_secretstream_xchacha20poly1305_pull(&r->st, r->clear, &clear_len, &tag,
		r->cipher, (unsigned long long)got, NULL, 0) != 0) {
		r->broken = true; /* another key, or a byte changed */
		return false;
	}
	if(tag == crypto_secretstream_xchacha20poly1305_tag_final()) {
		r->final = true;
		if(fgetc(r->f) != EOF) {
			r->trailing = true; /* something after the final block */
		}
	}
	*clear = r->clear;
	*len = (size_t)clear_len;
	return true;
}

static bool reader_whole(const reader_t *r)
{
	return r->final && !r->trailing && !r->broken;
}

static const char *reader_why(const reader_t *r)
{
	if(r->trailing) {
		return "the bundle carries something after its end";
	}
	if(r->broken) {
		return "the passphrase is wrong, or the bundle was changed or truncated";
	}
	return "the bundle is not whole";
}

/* The head line: the version, the count and the clock. */
static bool head_read(const char *line, size_t len, hc_arena *a, size_t *events,
	hc_vc *vc)
{
	char err[128];
	char dev[HC_ID_TEXT];
	const hc_jnode *root = hc_json_parse(a, line, len, err, sizeof(err));
	const hc_jnode *v, *n, *c;

	if(root == NULL || root->type != HC_J_OBJ) {
		return false;
	}
	v = hc_jobj_get(root, "v");
	n = hc_jobj_get(root, "events");
	c = hc_jobj_get(root, "vc");
	if(v == NULL || v->type != HC_J_NUM || v->num != (long long)BUNDLE_VERSION
		|| n == NULL || n->type != HC_J_NUM || n->num < 0
		|| c == NULL || c->type != HC_J_OBJ) {
		return false;
	}
	*events = (size_t)n->num;
	hc_vc_init(vc);
	for(const hc_jnode *e = c->child; e != NULL; e = e->next) {
		if(e->type != HC_J_NUM || e->num < 0 || e->key_len + 1u > sizeof(dev)) {
			return false;
		}
		memcpy(dev, e->key, e->key_len);
		dev[e->key_len] = '\0';
		if(!hc_valid_uuid7(dev) || !hc_vc_raise(vc, dev, (uint64_t)e->num)) {
			return false;
		}
	}
	return true;
}

/* First pass: the whole stream to its final tag, the lines counted, the head
 * read. Nothing is applied before the bundle has proved intact. */
static bool bundle_check(reader_t *r, hc_bundle_info *info, char *err, size_t errsz)
{
	const unsigned char *clear;
	size_t len, lines = 0;
	bool ok = reader_start(r);
	bool last_is_newline = true;
	hc_buf first;
	hc_arena a;

	(void)hc_buf_init(&first, 1024u);
	if(ok && first.data == NULL) {
		ok = fail(err, errsz, "out of memory");
	}
	while(ok && reader_next(r, &clear, &len)) {
		for(size_t i = 0; ok && i < len; i++) {
			if(clear[i] == '\n') {
				lines++;
			}
			else if(lines == 0 && !hc_buf_putc(&first, (char)clear[i])) {
				ok = fail(err, errsz, "out of memory");
			}
			last_is_newline = (clear[i] == '\n');
		}
	}
	if(ok && !reader_whole(r)) {
		ok = fail(err, errsz, reader_why(r));
	}
	if(ok && lines == 0) {
		ok = fail(err, errsz, "the bundle has no head");
	}
	if(ok && !last_is_newline) {
		ok = fail(err, errsz, "the bundle ends in the middle of a line");
	}
	if(ok && !hc_arena_init(&a, 16u * 1024u, 1024u * 1024u)) {
		ok = fail(err, errsz, "out of memory");
	}
	if(ok) {
		ok = head_read(first.data, first.len, &a, &info->events, &info->vc);
		hc_arena_free(&a);
		if(!ok) {
			(void)fail(err, errsz, "the bundle's head is not one of ours");
		}
		else if(lines - 1u != info->events) {
			ok = fail(err, errsz, "the bundle does not hold the events its head says");
		}
	}
	hc_buf_free(&first);
	return ok;
}

/* Second pass: the events into the store, a message's worth at a time. */
static bool bundle_apply(reader_t *r, hc_store *s, uint64_t now_ms,
	char *err, size_t errsz)
{
	const unsigned char *clear;
	size_t len, applied = 0;
	hc_buf line;
	hc_arena a;
	hc_sync_event *batch;
	bool ok = reader_start(r);
	bool in_head = true;

	(void)hc_buf_init(&line, 4096u);
	(void)hc_arena_init(&a, HC_SYNC_MAX_BYTES + 4096u, BUNDLE_BATCH_ARENA);
	batch = malloc(HC_SYNC_MAX_EVENTS * sizeof(*batch));
	if(ok && (batch == NULL || line.data == NULL)) {
		ok = fail(err, errsz, "out of memory");
	}
	if(ok && !hc_store_tx_begin(s)) {
		ok = fail(err, errsz, hc_store_error(s));
	}
	while(ok && reader_next(r, &clear, &len)) {
		for(size_t i = 0; ok && i < len; i++) {
			if(clear[i] != '\n') {
				ok = hc_buf_putc(&line, (char)clear[i]);
				continue;
			}
			if(!in_head) {
				char *copy = hc_arena_strdup(&a, line.data, line.len);
				ok = (copy != NULL);
				if(ok) {
					batch[applied].json = copy;
					batch[applied].len = line.len;
					applied++;
					if(applied == HC_SYNC_MAX_EVENTS || a.spent > HC_SYNC_MAX_BYTES) {
						ok = apply_batch(s, batch, applied, now_ms, err, errsz);
						applied = 0;
						hc_arena_free(&a);
						(void)hc_arena_init(&a, HC_SYNC_MAX_BYTES + 4096u, BUNDLE_BATCH_ARENA);
					}
				}
			}
			in_head = false;
			line.len = 0;
		}
	}
	if(ok && !reader_whole(r)) {
		ok = fail(err, errsz, reader_why(r));
	}
	if(ok && line.len > 0u) {
		ok = fail(err, errsz, "the bundle ends in the middle of a line");
	}
	if(ok && applied > 0u) {
		ok = apply_batch(s, batch, applied, now_ms, err, errsz);
	}
	if(!ok) {
		hc_store_tx_rollback(s);
	}
	else if(!hc_store_tx_commit(s)) {
		ok = fail(err, errsz, hc_store_error(s));
	}
	free(batch);
	hc_arena_free(&a);
	hc_buf_free(&line);
	return ok;
}

bool hc_bundle_import(hc_store *s, const char *path, const char *passphrase,
	size_t len, uint64_t now_ms, hc_bundle_info *info, char *err, size_t errsz)
{
	reader_t r;
	bool ok;

	assert(s != NULL);
	assert(path != NULL);
	assert(passphrase != NULL || len == 0);
	assert(info != NULL);
	assert(err != NULL);
	assert(errsz > 0);

	memset(info, 0, sizeof(*info));
	err[0] = '\0';
	ok = reader_open(&r, path, passphrase, len, err, errsz);
	if(ok) {
		ok = bundle_check(&r, info, err, errsz);
	}
	if(ok) {
		ok = bundle_apply(&r, s, now_ms, err, errsz);
	}
	reader_close(&r);
	return ok;
}
