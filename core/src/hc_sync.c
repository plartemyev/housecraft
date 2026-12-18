/* hc_sync.c — see hc_sync.h. */

#include "hc_sync.h"

#include <assert.h>
#include <limits.h>
#include <sodium.h>
#include <stdio.h>
#include <string.h>

#include "hc_events.h"
#include "hc_json.h"
#include "hc_valid.h"

#define EVENT_DOMAIN "housecraft-event-v1"

static bool put_num(hc_buf * out, uint64_t v)
{
	char tmp[24];
	int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
	if(n < 0 || (size_t)n >= sizeof(tmp)) {
		return false;
	}
	return hc_buf_puts(out, tmp);
}

static bool copy_fixed(char * dst, size_t cap, const char *s, size_t n)
{
	if(n + 1u > cap) {
		return false;
	}
	memcpy(dst, s, n);
	dst[n] = '\0';
	return true;
}

static bool envelope_fields(const hc_jnode * root, const hc_jnode **field)
{
	static const char *const keys[] = { "dev", "seq", "hlc", "grp", "t", "v", "p",
		"sig", "approved_by" };
	const size_t nkeys = sizeof(keys) / sizeof(keys[0]);

	for(size_t i = 0; i < nkeys; i++) {
		field[i] = hc_jobj_get(root, keys[i]);
	}
	for(const hc_jnode *k = root->child; k != NULL; k = k->next) {
		bool known = false;
		for(size_t i = 0; i < nkeys && !known; i++) {
			known = (k->key_len == strlen(keys[i])
				&& memcmp(k->key, keys[i], k->key_len) == 0);
		}
		if(!known) {
			return false; /* a key outside the envelope: not ours */
		}
	}
	return true;
}

static bool envelope_valid(const hc_jnode *const *f, const hc_jnode **payload)
{
	if(f[0] == NULL || f[0]->type != HC_J_STR || !hc_valid_uuid7(f[0]->str)) return false;
	if(f[1] == NULL || f[1]->type != HC_J_NUM || f[1]->num < 1) return false;
	if(f[2] == NULL || f[2]->type != HC_J_STR || !hc_valid_hlc(f[2]->str)) return false;
	if(f[3] != NULL && !(f[3]->type == HC_J_NULL
		|| (f[3]->type == HC_J_STR && hc_valid_uuid7(f[3]->str)))) return false;
	if(f[4] == NULL || f[4]->type != HC_J_STR || f[4]->str_len == 0u
		|| f[4]->str_len > HC_SYNC_TYPE_MAX) return false;
	if(f[5] == NULL || f[5]->type != HC_J_NUM || f[5]->num < 1
		|| f[5]->num > INT_MAX) return false;
	if(f[6] == NULL || f[6]->type != HC_J_OBJ) return false;
	if(f[7] == NULL || f[7]->type != HC_J_STR
		|| f[7]->str_len != HC_SYNC_SIG_TEXT - 1u) return false;
	if(f[8] != NULL && !(f[8]->type == HC_J_NULL
		|| (f[8]->type == HC_J_STR && hc_valid_uuid7(f[8]->str)))) return false;
	*payload = f[6];
	return true;
}

static bool put_u32(hc_buf *out, uint32_t v)
{
	unsigned char b[4] = {
		(unsigned char)(v >> 24), (unsigned char)(v >> 16),
		(unsigned char)(v >> 8), (unsigned char)v
	};
	return hc_buf_putb(out, (const char *)b, sizeof(b));
}

static bool put_u64(hc_buf *out, uint64_t v)
{
	unsigned char b[8];
	for(size_t i = 0; i < 8u; i++) {
		b[i] = (unsigned char)(v >> (8u * (7u - i)));
	}
	return hc_buf_putb(out, (const char *)b, sizeof(b));
}

static bool put_field(hc_buf *out, const char *s, size_t n)
{
	return n <= UINT32_MAX && put_u32(out, (uint32_t)n)
		&& (n == 0 || hc_buf_putb(out, s, n));
}

static bool event_transcript(hc_buf *out, const hc_event_head *head)
{
	out->len = 0;
	const char *grp = (head->grp[0] != '\0') ? head->grp : "";
	const char *by = (head->approved_by[0] != '\0') ? head->approved_by : "";

	return hc_buf_puts(out, EVENT_DOMAIN)
		&& put_field(out, head->dev, strlen(head->dev))
		&& put_u64(out, head->seq)
		&& put_field(out, head->hlc, strlen(head->hlc))
		&& put_field(out, grp, strlen(grp))
		&& put_field(out, head->type, strlen(head->type))
		&& put_u32(out, (uint32_t)head->version)
		&& put_field(out, head->payload, head->payload_len)
		&& put_field(out, by, strlen(by));
}

bool hc_event_sign(hc_event_head *head, const hc_identity *id)
{
	unsigned char sig[HC_SYNC_SIG_BYTES];
	hc_buf t;

	assert(head != NULL);

	if(id == NULL || strcmp(head->dev, id->dev) != 0) {
		return false;
	}
	(void)hc_buf_init(&t, 512u);
	if(t.data == NULL) {
		return false;
	}
	bool ok = event_transcript(&t, head)
		&& crypto_sign_detached(sig, NULL, (const unsigned char *)t.data, t.len, id->sk) == 0;
	hc_buf_free(&t);
	if(!ok) {
		return false;
	}
	if(sodium_bin2base64(head->sig, sizeof(head->sig), sig, sizeof(sig),
			sodium_base64_VARIANT_ORIGINAL) == NULL) {
		return false;
	}
	sodium_memzero(sig, sizeof(sig));
	return true;
}

bool hc_event_verify(const hc_event_head *head, const unsigned char pk[HC_IDENTITY_PK])
{
	unsigned char sig[HC_SYNC_SIG_BYTES];
	size_t len = 0;
	hc_buf t;

	assert(head != NULL);
	assert(pk != NULL);

	if(strlen(head->sig) != HC_SYNC_SIG_TEXT - 1u
		|| sodium_base642bin(sig, sizeof(sig), head->sig, strlen(head->sig), NULL,
			&len, NULL, sodium_base64_VARIANT_ORIGINAL) != 0
		|| len != sizeof(sig)) {
		return false;
	}
	(void)hc_buf_init(&t, 512u);
	if(t.data == NULL) {
		return false;
	}
	bool ok = event_transcript(&t, head)
		&& crypto_sign_verify_detached(sig, (const unsigned char *)t.data, t.len, pk) == 0;
	hc_buf_free(&t);
	return ok;
}

bool hc_event_check(const char * json, size_t len, hc_arena * a,
	hc_event_head * head)
{
	assert(json != NULL);
	assert(a != NULL);
	assert(head != NULL);

	char err[128];
	const hc_jnode *root = hc_json_parse(a, json, len, err, sizeof(err));
	if(root == NULL || root->type != HC_J_OBJ) {
		return false;
	}
	const hc_jnode *f[9];
	const hc_jnode *payload = NULL;
	if(!envelope_fields(root, f) || !envelope_valid(f, &payload)) {
		return false;
	}
	if(!copy_fixed(head->dev, sizeof(head->dev), f[0]->str, f[0]->str_len)
		|| !copy_fixed(head->hlc, sizeof(head->hlc), f[2]->str, f[2]->str_len)
		|| !copy_fixed(head->type, sizeof(head->type), f[4]->str, f[4]->str_len)) {
		return false;
	}
	unsigned char sig_bin[HC_SYNC_SIG_BYTES];
	size_t sig_len = 0;
	if(sodium_base642bin(sig_bin, sizeof(sig_bin), f[7]->str, f[7]->str_len, NULL,
			&sig_len, NULL, sodium_base64_VARIANT_ORIGINAL) != 0
		|| sig_len != sizeof(sig_bin)) {
		return false;
	}
	head->sig[0] = '\0';
	if(sodium_bin2base64(head->sig, sizeof(head->sig), sig_bin, sizeof(sig_bin),
			sodium_base64_VARIANT_ORIGINAL) == NULL) {
		return false;
	}
	head->grp[0] = '\0';
	if(f[3] != NULL && f[3]->type == HC_J_STR) {
		if(!copy_fixed(head->grp, sizeof(head->grp), f[3]->str, f[3]->str_len)) {
			return false;
		}
	}
	head->seq = (uint64_t)f[1]->num;
	head->version = (int)f[5]->num;
	head->approved_by[0] = '\0';
	if(f[8] != NULL && f[8]->type == HC_J_STR
		&& !copy_fixed(head->approved_by, sizeof(head->approved_by), f[8]->str, f[8]->str_len)) {
		return false;
	}
	head->payload = hc_arena_strdup(a, json + payload->raw_off, payload->raw_len);
	if(head->payload == NULL) {
		return false;
	}
	head->payload_len = payload->raw_len;
	head->known = false;
	const hc_codec_t *codec = hc_ev_find(head->type, head->version);
	if(codec != NULL) {
		void *decoded = NULL;
		if(!hc_ev_decode(codec, a, head->payload, head->payload_len, &decoded)) {
			return false;
		}
		head->known = true;
	}
	return true;
}

bool hc_event_build(hc_buf * out, const hc_event_head * head)
{
	assert(out != NULL);
	assert(head != NULL);
	assert(head->payload != NULL);

	if(head->sig[0] == '\0') {
		return false;
	}
	bool ok = hc_buf_puts(out, "{\"dev\":") && hc_buf_put_json_str(out, head->dev, strlen(head->dev))
		&& hc_buf_puts(out, ",\"seq\":") && put_num(out, head->seq)
		&& hc_buf_puts(out, ",\"hlc\":") && hc_buf_put_json_str(out, head->hlc, strlen(head->hlc))
		&& hc_buf_puts(out, ",\"grp\":");
	if(head->grp[0] != '\0') {
		ok = ok && hc_buf_put_json_str(out, head->grp, strlen(head->grp));
	}
	else {
		ok = ok && hc_buf_puts(out, "null");
	}
	ok = ok && hc_buf_puts(out, ",\"t\":")
		&& hc_buf_put_json_str(out, head->type, strlen(head->type))
		&& hc_buf_puts(out, ",\"v\":") && put_num(out, (uint64_t)head->version)
		&& hc_buf_puts(out, ",\"p\":") && hc_buf_putb(out, head->payload, head->payload_len)
		&& hc_buf_puts(out, ",\"sig\":")
		&& hc_buf_put_json_str(out, head->sig, strlen(head->sig));
	if(ok && head->approved_by[0] != '\0') {
		ok = hc_buf_puts(out, ",\"approved_by\":")
			&& hc_buf_put_json_str(out, head->approved_by, strlen(head->approved_by));
	}
	return ok && hc_buf_putc(out, '}');
}

bool hc_sync_encode(hc_buf * out, const hc_vc * vc, const hc_hold * hold,
	const hc_sync_event * ev, size_t n, bool more)
{
	assert(out != NULL);
	assert(vc != NULL);
	assert(ev != NULL || n == 0);

	if(n > HC_SYNC_MAX_EVENTS) {
		return false;
	}
	bool ok = hc_buf_puts(out, "{\"vc\":{");
	for(size_t i = 0; ok && i < vc->n; i++) {
		ok = (i == 0 || hc_buf_putc(out, ','))
			&& hc_buf_put_json_str(out, vc->v[i].dev, strlen(vc->v[i].dev))
			&& hc_buf_putc(out, ':') && put_num(out, vc->v[i].seq);
	}
	/* what is held above the holes: only when something is */
	bool any = false;
	for(size_t i = 0; hold != NULL && i < hold->n; i++) {
		any = any || (hold->d[i].n > 0);
	}
	if(any) {
		ok = ok && hc_buf_puts(out, "},\"x\":{");
		bool first = true;
		for(size_t i = 0; ok && i < hold->n; i++) {
			const hc_hold_dev *d = &hold->d[i];
			if(d->n == 0) {
				continue;
			}
			ok = (first || hc_buf_putc(out, ','))
				&& hc_buf_put_json_str(out, d->dev, strlen(d->dev)) && hc_buf_puts(out, ":[");
			first = false;
			for(size_t r = 0; ok && r < d->n; r++) {
				ok = (r == 0 || hc_buf_putc(out, ',')) && hc_buf_putc(out, '[')
					&& put_num(out, d->r[r].from) && hc_buf_putc(out, ',')
					&& put_num(out, d->r[r].to) && hc_buf_putc(out, ']');
			}
			ok = ok && hc_buf_putc(out, ']');
		}
	}
	ok = ok && hc_buf_puts(out, "},\"events\":[");
	for(size_t i = 0; ok && i < n; i++) {
		ok = (i == 0 || hc_buf_putc(out, ','))
			&& hc_buf_putb(out, ev[i].json, ev[i].len);
	}
	ok = ok && hc_buf_puts(out, "],\"more\":") && hc_buf_puts(out, more ? "true" : "false")
		&& hc_buf_putc(out, '}');
	return ok && out->len <= HC_SYNC_MAX_BYTES;
}

static bool decode_vc(const hc_jnode * vc, hc_vc * out)
{
	for(const hc_jnode *e = vc->child; e != NULL; e = e->next) {
		char dev[HC_ID_TEXT];
		if(e->type != HC_J_NUM || e->num < 0
			|| !copy_fixed(dev, sizeof(dev), e->key, e->key_len)
			|| !hc_valid_uuid7(dev)) {
			return false;
		}
		if(!hc_vc_raise(out, dev, (uint64_t)e->num)) {
			return false;
		}
	}
	return true;
}

static bool decode_events(const hc_jnode * events, const char * text,
	hc_arena * a, hc_sync_msg * msg)
{
	size_t n = hc_jarr_len(events);
	if(n > HC_SYNC_MAX_EVENTS) {
		return false;
	}
	msg->events = hc_arena_alloc(a, (n == 0 ? 1u : n) * sizeof(hc_sync_event));
	if(msg->events == NULL) {
		return false;
	}
	size_t i = 0;
	for(const hc_jnode *ev = events->child; ev != NULL; ev = ev->next) {
		if(ev->type != HC_J_OBJ || i >= n) {
			return false;
		}
		const char *raw = text + ev->raw_off;
		hc_event_head head;
		char *copy = NULL;
		/* Each event is checked in an arena of its own, dropped at once:
		 * what stays in the message's arena is the message's own tree and
		 * the verbatim copies, never one tree per event (510 events did not
		 * fit a shared arena on a 64-bit device). */
		hc_arena ea;
		(void)hc_arena_init(&ea, 16u * 1024u, 8u * 1024u * 1024u);
		bool ok = hc_event_check(raw, ev->raw_len, &ea, &head);
		hc_arena_free(&ea);
		if(!ok || (copy = hc_arena_strdup(a, raw, ev->raw_len)) == NULL) {
			return false;
		}
		msg->events[i].json = copy;
		msg->events[i].len = ev->raw_len;
		i++;
	}
	msg->n = i;
	return true;
}

/* "x": what the sender holds above its holes — a device's ranges, each
 * a pair from..to. Anything else refuses the message whole. */
static bool decode_hold(const hc_jnode * hold, hc_hold * out)
{
	if(hold == NULL) {
		return true;
	}
	for(const hc_jnode *d = hold->child; d != NULL; d = d->next) {
		char dev[HC_ID_TEXT];
		if(d->type != HC_J_ARR || d->key_len + 1u > sizeof(dev)) {
			return false;
		}
		memcpy(dev, d->key, d->key_len);
		dev[d->key_len] = '\0';
		if(!hc_valid_uuid7(dev)) {
			return false;
		}
		for(const hc_jnode *r = d->child; r != NULL; r = r->next) {
			const hc_jnode *from = (r->type == HC_J_ARR) ? r->child : NULL;
			const hc_jnode *to = (from != NULL) ? from->next : NULL;
			if(from == NULL || to == NULL || to->next != NULL
				|| from->type != HC_J_NUM || to->type != HC_J_NUM
				|| from->num < 1 || to->num < from->num
				|| !hc_hold_add(out, dev, (uint64_t)from->num, (uint64_t)to->num)) {
				return false;
			}
		}
	}
	return true;
}

bool hc_sync_decode(const char * text, size_t len, hc_arena * a,
	hc_sync_msg * msg)
{
	assert(text != NULL);
	assert(a != NULL);
	assert(msg != NULL);

	char err[128];
	const hc_jnode *root = hc_json_parse(a, text, len, err, sizeof(err));
	if(root == NULL || root->type != HC_J_OBJ) {
		return false;
	}
	const hc_jnode *vc = hc_jobj_get(root, "vc");
	const hc_jnode *events = hc_jobj_get(root, "events");
	const hc_jnode *more = hc_jobj_get(root, "more");
	const hc_jnode *hold = hc_jobj_get(root, "x");
	size_t nkeys = 0;
	for(const hc_jnode *k = root->child; k != NULL; k = k->next) {
		nkeys++;
	}
	if((nkeys != 3 && nkeys != 4) || vc == NULL || vc->type != HC_J_OBJ
		|| events == NULL || events->type != HC_J_ARR
		|| more == NULL || (more->type != HC_J_TRUE && more->type != HC_J_FALSE)
		|| (nkeys == 4 && (hold == NULL || hold->type != HC_J_OBJ))) {
		return false;
	}
	hc_vc_init(&msg->vc);
	hc_hold_init(&msg->hold);
	msg->n = 0;
	msg->events = NULL;
	if(!decode_vc(vc, &msg->vc) || !decode_hold(hold, &msg->hold)
		|| !decode_events(events, text, a, msg)) {
		return false;
	}
	msg->more = (more->type == HC_J_TRUE);
	return true;
}
